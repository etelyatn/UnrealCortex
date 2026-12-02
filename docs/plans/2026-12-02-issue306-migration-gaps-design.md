# Issue 306 design: migration gaps (cleanup_migration, apply_patch event nodes, widget rename dependents)

**Request:** [UnrealCortex#306](https://github.com/etelyatn/UnrealCortex/issues/306), three gaps hit during a Widget Blueprint to C++ migration (reported on 0.4.37, verified on `origin/main` `62459e14`, 0.4.45):

1. `blueprint.cleanup_migration`: when a Blueprint variable adopted by the new native parent (same name and type) is listed in `remove_variables`, passing its `variable:<name>` acknowledgment fails with `acknowledgment_unexpected` (`POTENTIAL_DATA_LOSS`) while the same refusal response still lists `required_acknowledgment: ["variable:<name>"]`, and `dry_run`'s `reparent_plan.required_acknowledgment` also still lists it.
2. `graph.apply_patch`: adding an override event node (such as a native `BlueprintImplementableEvent`) in the EventGraph (`Event` / `K2Node_Event`) without an explicit owner class is refused as `"Node class 'Event' is incompatible with the selected graph"`, while `graph.add_node` accepts it.
3. `umg.rename_widget`: asset-scope widget rename blocks when another Blueprint references the Widget Blueprint's class (e.g. creates/holds an instance) and happens to have a node touching its own variable with the same name as the renamed widget.

## Root causes and decisions

### 1. `cleanup_migration` acknowledgment consistency

Issue #282 removed `variable:<name>` from `Outcome.RequiredAcknowledgment` whenever `<name>` is explicitly listed in `remove_variables` (reporting it as `adopted_by_engine` needing no removal and no acknowledgment). Two leftovers caused the contradiction:

- On all four `Apply` refusal paths (`scs_collision`, `blocking`, `referenced_variable`, `acknowledgment_mismatch`), `CleanupMigration` called `Outcome.AppendTo(Details)` followed by `Plan.AppendTo(Details)`. `FReparentPlan::AppendTo` writes `required_acknowledgment`, `save_game_findings`, `blocking`, and optional `warnings`, overwriting `Outcome`'s authoritative fields with the unfiltered `Plan` values.
- In `DescribeInto` (`dry_run`), `PlanJson` inside `reparent_plan` filtered `blocking` with `Blocking` but left `Plan.RequiredAcknowledgment` unfiltered.

**Fix:**
- Introduce `BuildRefusalDetails` so `Plan.AppendTo(Details)` (when `bReparent`) runs **before** `Outcome.AppendTo(Details)`, merges any `Plan` type-changing call-site warnings with `Outcome.Warnings`, and preserves `Blocking` and `reparented: false`.
- In `DescribeInto`, set `PlanJson->SetArrayField(TEXT("required_acknowledgment"), CleanupJsonStrings(RequiredCollisions))` alongside `blocking`.

### 2. `graph.apply_patch` override `Event` nodes in ubergraphs

When `function_name` omits an owner prefix (`owner_class` / `Class.Event`), `FCortexGraphSymbolResolver::ResolveFunction` defaults `Symbol.ContextClass` to `Blueprint->SkeletonGeneratedClass`. `FCortexGraphNodeContract::ApplyNodeConstructionParams` passed `Symbol.ContextClass` to `EventNode->EventReference.SetExternalMember(...)`.

`graph.apply_patch` calls `PlannedNode->CanPasteHere(CompatibilityGraph)` (`UK2Node_Event::CanPasteHere`), which checks `Blueprint->ParentClass->IsChildOf(EventReference.GetMemberParentClass(...))`. Because `ParentClass` is not a child of `SkeletonGeneratedClass`, `CanPasteHere` returned `false`, and `apply_patch` emitted `"Node class 'Event' is incompatible with the selected graph"`. `graph.add_node` did not call `CanPasteHere`, so it accepted the node.

**Fix:**
- In `FCortexGraphNodeContract::ApplyNodeConstructionParams`, when setting `UK2Node_Event::EventReference`, use `Symbol.ContextClass` only when a non-empty owner was explicitly declared (`owner_class`, `variable_class`, `delegate_class`, or `.` in `function_name`), and otherwise use `Symbol.DeclaringClass` (via `GetAuthoritativeClass()` so inherited Blueprint or native/interface classes resolve cleanly).
- In `FCortexGraphPatchOps`, move the deterministic node-GUID lookup (`FindGraphsOwningNodeGuid`) before `CanPasteHere` so exact replays on existing nodes reconcile via `ComparePlannedNodeAgainstNative` (`unchanged`) instead of failing `CanPasteHere` on the already-placed override event. Keep `IsCompatibleWithGraph` unconditional, and when `CanPasteHere` fails for a newly created `UK2Node_Event` (non-custom event with a member name), emit an event-specific `INVALID_OPERATION` message naming the event instead of blaming the `Event` node family.

### 3. `umg.rename_widget` asset-scope dependent scan

In `scope="asset"`, `FCortexUMGWidgetTreeOps::RenameWidget` scanned `FBlueprintEditorUtils::FindDependentBlueprints(WBP, Dependents)` using `K2Node->ReferencesVariable(Member.OldName, nullptr)`. Passing `nullptr` for `InScope` matches any `UK2Node_Variable` with the same name, including the dependent Blueprint's own self/local variables or unrelated classes.

Furthermore, UE's `FWidgetBlueprintOperationUtils::RenameWidget` calls `FBlueprintEditorUtils::ReplaceVariableReferences`, whose `RenameVariableReferencesInGraph` also marks a dependent Blueprint modified (`Status = BS_Dirty` and package dirty flag) when `ReferencesVariable(OldName, nullptr)` matches—even though `HandleVariableRenamed` scopes to `WBP->GeneratedClass` and mutates no node.

**Fix:**
- Reuse `CortexUMGRenameDependents::ScanReferences(Dependent, ERole::Referencer, WBP, Members, References)` in `scope="asset"` so only genuine references to `WBP`'s renamed widget/component members block target-only rename.
- Capture `FAssetPlan` snapshots for reference-free dependents in `scope="asset"` into `Unmodified`, share `RestoreUnmodifiedIfUnchanged` with `scope="dependents"` to restore `Status` and package dirty flag when `ComputeVariableNodeSignature` is unchanged, and enter the same undo-and-verify rollback path if any unplanned dependent actually changes.

## Non-goals

- No changes to MCP schemas, parameters, or `cortex-toolkit`.
- No change to `scope="dependents"`'s `plan.assets` listing of zero-reference referencers (covered by `Cortex.UMG.RenameWidgetDependents`).

## Acceptance

| Criterion | Proof |
|---|---|
| `cleanup_migration` dry run and refusal details consistently omit `variable:<name>` for listed adopted variables | `Cortex.Blueprint.Cleanup.Reporting.AdoptedRemovalAckConsistency` |
| `graph.apply_patch` accepts bare and qualified native override events in `EventGraph`, and duplicate refusals name the event | `Cortex.Graph.Authoring.Apply.OverrideEventInUbergraph` |
| `umg.rename_widget` (`scope="asset"`) succeeds when a class-referencing Blueprint has its own same-named variable, leaving it clean | `Cortex.UMG.RenameWidgetReferencerSameName` |
