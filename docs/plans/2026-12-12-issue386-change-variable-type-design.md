# blueprint.change_variable_type — design (issue 386)

## Problem

`blueprint_cmd` can add, remove and rename members, but nothing changes the type of an
existing Blueprint variable. During a Blueprint-to-C++ migration a Widget Blueprint variable
(`Actor` object reference) had to become a specific native class so its getters could call the
native functions directly; the only route was `editor_cmd run_python` with
`unreal.BlueprintEditorLibrary.change_member_variable_type`.

That workaround leaves every existing `VariableGet` node with its old pin type, and the next
compile fails with "… of type Actor Object Reference doesn't match the property … of type
<New> Object Reference" until each getter is deleted and recreated.

## Root cause

`UBlueprintEditorLibrary::ChangeMemberVariableType`
(`Engine/Source/Editor/BlueprintEditorLibrary/Private/BlueprintEditorLibrary.cpp:1304`) only
assigns `FBPVariableDescription::VarType` (plus the Actor default-edit flag and the bool
friendly name) and calls `FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified`, which
regenerates the skeleton class. It never reconstructs the variable nodes, so their pins keep
the type that was allocated when the node was created: `UK2Node_Variable::CreatePinForVariable`
converts the property type into the pin type at allocation time
(`K2Node_Variable.cpp:95`).

The editor's own details-panel path,
`FBlueprintEditorUtils::ChangeMemberVariableType`
(`BlueprintEditorUtils.cpp:5208`), does the missing step — it collects
`FBlueprintEditorUtils::GetNodesForVariable` and calls
`UEdGraphSchema_K2::ReconstructNode(node, /*bIsBatchRequest=*/true)` after the type assignment
and `MarkBlueprintAsStructurallyModified` — but it also calls the modal
`VerifyUserWantsVariableTypeChanged` suppression dialog, which an MCP command cannot and must
not show.

## Contract

New routed command `blueprint.change_variable_type`, `StrictParams`, guarded by the shared
`FCortexBPGuardedRun` skeleton (dry run, `expected_fingerprint`, one transaction, at most one
compile, fail-closed readback, journaled recovery, explicit save).

| Parameter | Type | Required | Notes |
|---|---|---|---|
| `asset_path` | string | yes | writable Blueprint asset |
| `variable` | string | yes | a member variable this Blueprint declares (`NewVariables`) |
| `type` | string | yes | user-facing type; same vocabulary as `add_variable` (`bool`, `int`, `float`, `double`, `string`, `name`, `text`, `vector`, `rotator`, `FLinearColor`, a struct name, or a native/Blueprint class name or full object path for an object reference) |
| `dry_run` | bool | no | default false; mutates and dirties nothing |
| `expected_fingerprint` | object | no | the migration fingerprint a dry run returns |
| `compile` | bool | no | default true; required for `save` |
| `save` | bool | no | default false |
| `acknowledged_losses` | array | no | exactly the `save_game:<variable>` keys of the dry run |

Dry run and every refusal detail return one plan object: `asset_path`, `variable`,
`old_type`/`new_type` (friendly names), `reference_count`, `referencing_nodes`
(`FCortexMemberReference` rows: graph, node guid/class/kind), `reconstructed_node_count`,
`default_value_before`, `save_game_findings`, `required_acknowledgment`, `dependents`
(`FCortexBPDependentHit` rows), `embedded_instance_overrides` (Widget Blueprints),
`invalid_links`, `can_apply`, plus the shared guarded-run outcome fields (`apply_status`,
`compile_status`, `readback_status`, `rollback_status`, `save_status`, `dirty_before/after`,
`fingerprint_before/after`, `error_count`, `warning_count`, `diagnostics`, `blocked`).
A successful apply adds `type_changed: true`, `variable_type_after`, `reconstructed_nodes`,
`default_value_reset: true`.

### Apply sequence (one transaction, one compile)

1. Assign `Variable.VarType = NewType`.
2. Mirror the engine's non-modal side effects: an object reference whose class derives from
   `AActor` sets `CPF_DisableEditOnTemplate` (cleared otherwise); a change into or out of
   `bool` refreshes `FriendlyName`; `Variable.DefaultValue` is cleared — the new property takes
   the new type's default and a stale text would only produce a compile warning.
3. `FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified` (synchronous
   `RegenerateSkeletonOnly`), so `GetPropertyForVariable` resolves the new type from the
   skeleton while the generated class still carries the old one.
4. Reconstruct every node that `FCortexGraphMemberReferences::FindVariableReferences` reports
   (`UEdGraphSchema_K2::ReconstructNode(node, /*bIsBatchRequest=*/true)`) — the details-panel
   reconstruction set minus the nodes of another class that share the name (the reference query
   filters them out; reconstructing those would be a no-op). `UK2Node::ReconstructNode`
   reallocates pins from `CreatePinForVariable` and rewires the old links, so getters and setters
   follow the new type.
5. Compile once; read back the declared type, the skeleton/generated property type and every
   reconstructed get/set value pin; verify every pre-existing link of those pins survived.

Failure restores through `FCortexBPGuardedRun` (journal + undo + one recovery compile). The
compiled default of the variable is captured before the run and written back after a recovery
compile (`Spec.PostRecovery`), because a full compile moves `DefaultValue` into the CDO and
clears the text.

### Refusals (before mutation)

| Condition | Code |
|---|---|
| variable not declared here, and not found on the parent chain | `VARIABLE_NOT_FOUND` |
| inherited/native property, or an SCS component variable | `INVALID_OPERATION` (name the owner; components point at `swap_scs_component_class`) |
| event dispatcher or single-cast delegate (old or new type) | `INVALID_OPERATION` |
| `type` does not resolve (wildcard) | `INVALID_VALUE` |
| `type` equals the current type | `INVALID_VALUE` |
| another Blueprint references the variable (child get/set nodes, loaded or Asset Registry referencers) or a dependent cannot be inspected | `INVALID_OPERATION` with `dependents` |
| an existing link of a variable pin would stop being connectable under the new type | `INVALID_OPERATION` with `invalid_links` |
| `SaveGame` variable without the exact acknowledgment | `POTENTIAL_DATA_LOSS` |
| stale `expected_fingerprint` | `STALE_PRECONDITION` (guarded run) |

Links are checked with `UEdGraphSchema_K2::ArePinTypesCompatible` in the correct
output→input direction with the node's class as `CallingContext`, traversing reroute
(`UK2Node_Knot`) chains. A linked pin that belongs to another reconstructed node of the same
variable (a getter feeding a setter) is compared as the new type, because it is reconstructed
in the same run. Every link on a split struct member sub-pin (`Pin->SubPins`, which does not
appear in `Node->Pins`) is refused: any type change re-creates those pins and orphans the
links. The command refuses instead of silently dropping a connection: the caller fixes or
replaces the connection first and re-runs.

Prediction covers existing links. Inline defaults on unlinked pins (a setter's value default, a
struct member default) and ExposeOnSpawn spawn-node pins, which the engine does not rebuild
with `ReferencesVariable`, are not predicted; the compile and readback still fail closed on a
graph they break.

### Widget Blueprints

A loaded Widget Blueprint variable is tracked by `FCortexBPEmbeddedTemplates` like other
`CPF_Edit` properties below `UUserWidget`. The plan reports `embedded_instance_overrides` for
loaded embedded templates that held an intentional override of the variable, with an
instruction to re-set those values in the new type and recompile the outer Blueprints before
saving them. The outer packages are never mutated or saved here; the property still exists
after the retype, so there is no post-apply stale-bucket report to add.

## Excluded slices (explicit)

- Retyping inherited/native members, SCS component variables, dispatchers and delegates.
- Class-reference (`TSubclassOf`), soft-reference and container type strings: the existing
  `ResolveVariableType` vocabulary is unchanged; use `add_variable`/`remove_variable` for those.
- Retargeting references living in other Blueprints (children included): refused, matching
  `rename_member`; those references need their own guarded edit.
- Carrying the old default value into the new type: the type change resets it (reported as
  `default_value_before`, `default_value_reset: true`), because an old-typed object or struct
  default may not be expressible in the new type.
- AnimGraph pin bindings and property-access nodes are reconstructed with the rest of the
  reference set (engine behavior); the command does not prove their bindings, but the compile
  and readback fail closed on a broken graph.

## Verification

- `Cortex.Blueprint.ChangeVariableType.*` automation tests: positive retype with get/set nodes
  and a link that stays compatible (pins, links, compile, save flag), dry-run immutability,
  `expected_fingerprint`, invalid-link refusal, inherited/native/dispatcher/unknown-type/
  same-type refusals, SaveGame acknowledgment, cross-Blueprint reference refusal.
- `Cortex.Blueprint+` suite: zero failures, zero warnings.
- MCP fallback regenerated from the editor capabilities cache and pinned fixture updated;
  `cortex-toolkit` command reference and surface fixture re-pinned.
