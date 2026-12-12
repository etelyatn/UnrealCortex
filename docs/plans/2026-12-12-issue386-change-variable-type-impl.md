# blueprint.change_variable_type — implementation guide (issue 386)

Design: `2026-12-12-issue386-change-variable-type-design.md`.

## Files

| File | Change |
|---|---|
| `Source/CortexBlueprint/Private/Operations/CortexBPChangeVariableTypeOps.h` | new: `FCortexBPChangeVariableTypeOps::Execute` |
| `Source/CortexBlueprint/Private/Operations/CortexBPChangeVariableTypeOps.cpp` | new: plan/refusals, guarded apply, link prediction, readback |
| `Source/CortexBlueprint/Private/Operations/CortexBPSaveGameGuard.h/.cpp` | new `EvaluateTypeChange` finding (`save_game_type_changed`) |
| `Source/CortexBlueprint/Private/Operations/CortexBPVariableDefaults.h/.cpp` | new shared CDO default read/write helpers (also used by `remove_variable`) |
| `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp` | dispatch + `GetSupportedCommands` entry |
| `Source/CortexBlueprint/Private/Tests/CortexBPChangeVariableTypeTest.cpp` | new automation tests |
| `MCP/src/cortex_mcp/_fallback_generated.py`, `MCP/tests/fixtures/capabilities_cache_full.json` | regenerated surface |

## Plan

`Execute` parses the params, validates the writable asset path, loads the Blueprint and finds
the variable in `NewVariables`. It refuses inherited/native properties, SCS component variables,
dispatchers/delegates, an unresolved type and the current type. It resolves the new
`FEdGraphPinType` with `CortexBPTypeUtils::ResolveVariableType` (same vocabulary as
`add_variable`), then builds the plan:

- `FCortexGraphMemberReferences::FindVariableReferences` lists the reference nodes (dry run and
  apply); the node guids are the reconstruction set.
- `FCortexBPDependentScan::Find(..., EMemberKind::Variable, EScanScope::All)` finds other
  Blueprints that reference the variable; any reference or uninspectable dependent is a refusal
  with the dependent rows.
- Link prediction walks each variable node's value pins (getter output, setter input and
  setter output), follows `UK2Node_Knot` chains in both directions and calls
  `UEdGraphSchema_K2::ArePinTypesCompatible(newType, linkedType)` (or the reverse for a setter
  input). Struct sub-pin links are reported when the struct changes. Incompatible links are a
  refusal (`INVALID_OPERATION` with `invalid_links`), not a silent disconnect.
- `FCortexBPSaveGameGuard::EvaluateTypeChange` raises `save_game_type_changed` for a
  `CPF_SaveGame` variable; `required_acknowledgment` is `save_game:<variable>`.
- `FCortexBPEmbeddedTemplates::Capture` reports intentional overrides of the variable in loaded
  embedded Widget Blueprint templates.

Dry run calls `FCortexBPGuardedRun::Execute` with `bDryRun` only (fingerprint outcome fields),
then appends the plan.

Apply captures the CDO default text (exported with
`FBlueprintEditorUtils::PropertyValueToString`), the node guids and every link key of the
variable pins in `Spec.Capture`, into a shared `FApplyState` the verification and recovery
callbacks read by value. `Spec.Apply` assigns the type, sets/clears `CPF_DisableEditOnTemplate`
for Actor object references, refreshes `FriendlyName` for bool transitions, clears
`DefaultValue`, calls `FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified`, then
`UEdGraphSchema_K2::ReconstructNode(node, true)` for every planned node and
`FBlueprintEditorUtils::MarkBlueprintAsModified`.

`Spec.VerifyBeforeCompile` proves the skeleton property now carries the new type.
`Spec.Verify` proves the declared `VarType`, every reconstructed variable pin type, the
compiled generated-class property type and every captured link. `Spec.PostRecovery` writes the
captured CDO default back after a recovery compile. `Spec.bCompile/bSave` follow the params;
`save=true` requires `compile=true`.

## Error path

All pre-mutation refusals return the plan as `ErrorDetails` where the plan is useful
(dependents, invalid links, SaveGame findings). A compile error or readback mismatch is handled
by `FCortexBPGuardedRun`: journal restore, one recovery compile, verified restoration else the
asset is blocked; the details carry the standard guarded-run vocabulary.

## Tests

`CortexBPChangeVariableTypeTest.cpp`, `Cortex.Blueprint.ChangeVariableType.*`:

- `Apply`: Actor → Character variable with a self get/set and a getter feeding an `Actor`
  variable's setter. Dry run mutates nothing; apply updates the declared type, both nodes'
  value pins and keeps the compatible link; compile is up to date; `save=false` leaves the
  package dirty.
- `Refusals`: unknown variable, inherited/native property, dispatcher, unknown type, same type,
  invalid link (retype to `float` while an `Actor` consumer is linked).
- `SaveGame`: dry run returns `save_game:<variable>`; apply refuses `POTENTIAL_DATA_LOSS`
  without the acknowledgment and applies with it.
- `Dependents`: a child Blueprint holding a getter of the parent variable refuses
  `INVALID_OPERATION` with the child in `dependents`.
- `SplitStructPin`: a split `FVector` member link makes a retype to `float` report the
  `split_struct_member` invalid link and refuse without mutating.
- `Rollback`: the post-apply test hook changes the declared type behind the apply step; the run
  fails `READBACK_MISMATCH`, restores the declared type, pins, links and package state
  (`rollback_status: restored`, verified by the pre-call fingerprint) and recompiles.

Run: `.\RunTests.ps1 'Cortex.Blueprint.ChangeVariableType+'`, then `Cortex.Blueprint+`
(`-Timeout 1800`).

## Verification evidence

- UBT `CortexSandboxEditor Win64 Development` (UE 5.8): Succeeded.
- `Cortex.Blueprint.ChangeVariableType+`: 6/6 (`Saved/TestLogs/AutomationTest_2026-12-12_010127.log`), including the rollback fault injection.
- `Cortex.Blueprint+`: 491/491, zero automation warnings/errors (`Saved/TestLogs/AutomationTest_2026-12-12_010620.log`). Earlier runs on the same tree aborted in the pre-existing `UE::GC::TBatchDispatcher<...FlushQueuedReferences>` intermittent at `DependentScan.Basic`, `Component.AddSCSComponent.Basic` and `MountedPaths.CacheRoots`; reruns were green.
- Clang syntax gate (changed units): 6 passed, 0 errors, 0 warnings; a whole-CortexBlueprint run passed 152/152 units during this change.
- MCP: `tests/test_capabilities.py tests/test_routers.py` 196 passed; `scripts/sync_fallback.py --from-fixture --check` OK. The fallback/fixture were regenerated from the 0.4.78 capabilities cache with the `anim` domain filtered out (live-only until promoted).
- cortex-toolkit: `tests/test_cortex_tool_names.py` 9 passed, 1 skipped; `tests/test-skill-taxonomy.sh` passed; the surface fixture is re-pinned after the plugin merge.
