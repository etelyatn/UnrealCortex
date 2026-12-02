# Issue 306 implementation notes

Design: [2026-12-02-issue306-migration-gaps-design.md](2026-12-02-issue306-migration-gaps-design.md).

## Files modified

- `Source/CortexBlueprint/Private/Operations/CortexBPCleanupOps.cpp`
  - `DescribeInto`: set `reparent_plan.required_acknowledgment` to `RequiredCollisions` alongside `blocking`.
  - Extracted `BuildRefusalDetails` so `Plan.AppendTo(Details)` precedes `Outcome.AppendTo(Details)`, merges `Plan` and `Outcome` warnings, and preserves `Blocking` on all four `Apply` refusal paths.
- `Source/CortexBlueprint/Private/Tests/CortexBPCleanupReportingTest.cpp`
  - Added `FCortexBPCleanupAdoptedRemovalAckConsistencyTest` (`Cortex.Blueprint.Cleanup.Reporting.AdoptedRemovalAckConsistency`).
- `Source/CortexGraph/Private/Operations/CortexGraphNodeContract.cpp`
  - `ApplyNodeConstructionParams` (`UK2Node_Event`): use `Symbol.DeclaringClass` when no non-empty owner was declared; preserve `Symbol.ContextClass` when a non-empty owner was declared, resolving via `GetAuthoritativeClass()`.
- `Source/CortexGraph/Private/Operations/CortexGraphPatchOps.cpp`
  - `Preflight`: run `FindGraphsOwningNodeGuid` before `CanPasteHere` so replayed existing nodes reach identity reconciliation (`unchanged`), and when `CanPasteHere` fails on a new non-custom `UK2Node_Event` in a compatible graph, return an event-specific `INVALID_OPERATION` message naming the event.
- `Source/CortexGraph/Private/Tests/CortexGraphPatchApplyTest.cpp`
  - Added `FCortexGraphPatchApplyOverrideEventTest` (`Cortex.Graph.Authoring.Apply.OverrideEventInUbergraph`), including exact-replay (`unchanged`) and empty `owner_class` coverage.
- `Source/CortexUMG/Private/Operations/CortexUMGWidgetTreeOps.cpp`
  - `RenameWidget` (`scope="asset"`): check `CortexUMGRenameDependents::ScanReferences(Dependent, ERole::Referencer, WBP, Members, References)` instead of `ReferencesVariable(Member.OldName, nullptr)`, register `AssetScopeUnmodified` into `Unmodified`, share `RestoreUnmodifiedIfUnchanged`, and share the fail-closed undo-and-verify rollback path when any unmodified dependent changes unexpectedly.
- `Source/CortexUMG/Private/Tests/CortexUMGWidgetVariableTest.cpp`
  - Added `FCortexUMGRenameWidgetReferencerSameNameTest` (`Cortex.UMG.RenameWidgetReferencerSameName`).
