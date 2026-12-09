# Issue 338 design: Blueprint-to-native migration feedback gaps

**Request:** [UnrealCortex#338](https://github.com/etelyatn/UnrealCortex/issues/338). Feedback from moving an Actor Blueprint to a native parent: inspection tools miss interface/context titles, same-named variables and property-access paths; discovery hides instance-only actor references; the call-output preview hash is rejected by its own apply; adoption and dependent recompiles leave level/dependent packages dirty without saying which; `level.open_level` rejects the `asset_path` name the other commands use.

## 1. `blueprint.search`: match the full node title

The node-title branch matched only the displayed first line (`LeftInline` at the first `\n`), so an interface message's `Target is <Interface>` context line was unsearchable. Match the full `GetNodeTitle(ENodeTitleType::FullTitle)` string and publish that full string as the match `value`. One node still emits at most one node match; the member-name match still wins when it already matched. No new parameter.

## 2. `reflect.find_usages`: member owner and property-access paths

- **Variable nodes (deep scan).** A variable node was a usage whenever `VariableReference.GetMemberName()` matched. Resolve the member through `FMemberReference::GetMemberParentClass` (the self scope for self-context nodes) and compare that owner with the queried class (`IsChildOf` either direction), exactly as call nodes already do with `GetCallMemberOwner`. Local-scope references are not class members. A same-named variable declared by an unrelated Blueprint is therefore not a read/write of the queried symbol; an inherited native variable on a Blueprint child still is.
- **Property access.** `K2Node_PropertyAccess` lives in an engine plugin whose private header a dependent module cannot include. Recognise it by class name, read its reflected `Path` array, and resolve the path through the `PropertyAccessEditor` modular feature against the owning Blueprint's skeleton class. Every resolved function segment is compared by name and authoritative owner. A matching path is reported as reference type `property_access` with node class `UK2Node_PropertyAccess`. If the feature is unavailable the path is skipped, never guessed.

## 3. `blueprint.get_class_defaults`: admit instance-only actor references

Discovery (`properties` absent) dropped every property with `CPF_DisableEditOnTemplate`. Blueprint actor-reference variables get that flag from the engine, so a migration inventory hid exactly the variables that must be adopted while still claiming a complete population. Both no-properties views of `get_class_defaults` (metadata/effective discovery and `changed_only` inherited delta) now exclude only `CPF_Deprecated`; an admitted property carrying `CPF_DisableEditOnTemplate` reports `editable_on_template: false`. `total_properties`, the page window and `is_complete` describe the widened admitted population. Setting such a property on the CDO is still refused; `list_settable_defaults` / `list_inherited_properties` keep their settable-only admission.

## 4. `graph.apply_patch`: call-output validation hash

`FCortexGraphMigrationCallOutputPlan::ToJson` carried `awaiting_approval`, a property of the request (whether the caller echoed `migration.edges`), into the canonical intent. A first preview without edges therefore hashed `true` and the apply with the published edges hashed `false`. The hash now covers the plan without `awaiting_approval`; the field is re-attached after hashing (the same pattern `retarget_calls` already uses), so one preview token is valid for an apply that echoes exactly the published edge set. The stored request still carries the field for the response and for `FromJson`.

## 5. `blueprint.adopt_native_member`: report dirtied packages

The guarded run already tracks every package it marks dirty. On success a report-enabled run now carries `dirty_packages`: other loaded packages that were clean before the first mark and are dirty now (`package`, `file`), sorted by package name, transient/script/PIE packages and the target's own package excluded (the target is covered by `dirty_before` / `dirty_after`). `file` is resolved extension-aware, so a level package reports its `.umap` (the same lookup as `core.list_dirty_packages`). `dirty_instruction` explains that the caller can save or discard them deliberately. A post-mutation save failure carries the same array in its error details. The command opts into the report; it never clears a dirty flag automatically, because a compile may have changed authored data. Adopting an already-engine-adopted variable whose values were equal still compiles and reinstances, so its level packages are reported instead of silently left dirty.

## 6. `blueprint.recompile_dependents`: report dirtied packages

The tracker moves to a shared header. `recompile_dependents` starts it before the dependent compiles and adds the same `dirty_packages` / `dirty_instruction` to the success data and to the `CompileFailed` details. No automatic clearing.

## 7. `level.open_level`: `asset_path` alias

`level.open_level` requires `path`; most asset commands use `asset_path`. Read `path` first: when it is present (even empty) it wins and an empty one is refused; `asset_path` is read only when `path` is absent. Validation, report and refusal codes are unchanged. The declared capability keeps `path` as the canonical name (now optional, with `asset_path` declared as the alias), so the router accepts both and the MCP fallback signature lists both.

## Non-goals

- No new search/filter parameter for owning class or interface (the full-title match covers the reported case).
- No property-access handling for property usages (the report is a function usage), and no resolution when the editor's property-access feature is absent.
- No automatic `SetDirtyFlag(false)`; the caller decides.
- No change to the dependent-compile options or to save behavior.

## Acceptance

| Criterion | Proof |
|---|---|
| A context-line fragment matches a node title; the match carries the full title | `Cortex.Blueprint.Search.CallNodes` |
| A same-named own variable is not a usage; an inherited variable still is | `Cortex.Reflect.Usages.MemberOwner` |
| A property-access path that calls the queried function is reported | `Cortex.Reflect.Usages.PropertyAccess` |
| Discovery lists an instance-only actor reference with `editable_on_template: false` and an honest population | `Cortex.Blueprint.Discovery.Defaults.InstanceOnlyReference` |
| The first preview's hash is accepted by an apply that echoes the published edges | `Cortex.Graph.Authoring.Migration.Rewire.FirstPreviewHash` |
| `adopt_native_member` reports other packages it dirtied | `Cortex.Blueprint.AdoptMember.Apply.ReportsDirtiedPackages` |
| `recompile_dependents` reports packages it dirtied (success and failure details) | `Cortex.Blueprint.RecompileDependents.ReportsDirtiedPackages` |
| `level.open_level` accepts `asset_path` and still refuses a missing path | `Cortex.Level.Lifecycle.OpenLevel.AssetPathAlias` |
| No regression in the touched suites | `Cortex.Blueprint+`, `Cortex.Reflect+`, `Cortex.Graph+`, `Cortex.Level+` |
