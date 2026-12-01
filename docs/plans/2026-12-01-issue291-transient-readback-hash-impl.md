# Issue 291 implementation: transient readback and compile-independent hash

Design: [2026-12-01-issue291-transient-readback-hash-design.md](2026-12-01-issue291-transient-readback-hash-design.md).

## Changes

- `Source/CortexBlueprint/Private/Operations/CortexBPSnapshotOps.cpp`: `BuildCdo` skips `CPF_Transient` properties. The rest of the snapshot (variable records, components, widgets, fingerprint inputs, rollback diffs) is unchanged.
- `Source/CortexBlueprint/Private/Operations/CortexBPReparentOps.cpp` and `CortexBPAdoptMemberOps.cpp`: the CDO "moved" requirement is skipped when the resulting native member is transient, because it has no persisted default to move; the `variables` check still proves the Blueprint variable was removed.
- `Source/CortexBlueprint/Private/Operations/CortexBPClassSettingsOps.{h,cpp}`: `RemovalValidationHash` loses its `bCompile` parameter and no longer serializes `compile`; the comment states the hash covers the asset state and plan. The call site in `RemoveInterface` passes the same intent minus the flag.
- `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp`: the `remove_interface` description states that the validation hash does not commit to execution flags such as `compile`.
- `Source/CortexBlueprint/Private/Tests/CortexBPAdoptTestTypes.h`: `ACortexBPTransientParent`, an Actor parent with two `UPROPERTY(Transient, BlueprintReadWrite) TObjectPtr<UObject>` members: `RuntimeRef` and `ExposedRuntimeRef`.
- `Source/CortexBlueprint/Private/Tests/CortexBPReparentApplyTest.cpp`: `Cortex.Blueprint.Reparent.TransientMemberReadback`. The fixture creates an unexposed (`PropertyFlags = CPF_None`) and an exposed Blueprint object variable, compiles them, dry-runs to get the acknowledgment, then reparents to `ACortexBPTransientParent`. Asserts success, `readback_status=matched`, both variables reported `removed`, no `cdo` row for the unexposed member (the former false `added`), a `removed` row for the exposed member that the readback ignores, the target parent and the variables gone.
- `Source/CortexBlueprint/Private/Tests/CortexBPAdoptMemberApplyTest.cpp`: `Cortex.Blueprint.AdoptMember.TransientMemberReadback`. A compiled Blueprint on `AActor` with an exposed `RuntimeRef` variable is handed `ACortexBPTransientParent` directly; `adopt_native_member` maps `RuntimeRef` to the transient native property. Asserts success, `readback_status=matched`, the variable `removed`, a `removed` `cdo/RuntimeRef` row that the readback ignores, and the variable gone.
- `Source/CortexBlueprint/Private/Tests/CortexBPRemoveInterfaceSafetyTest.cpp`: `Cortex.Blueprint.ClassSettings.RemoveInterface.CompileFlagIndependentHash`. Previews the same implementer with `compile:true` and `compile:false`, asserts equal `validation_hash`, applies the `compile:true` preview's hash with `compile:false` and asserts the interface is gone.

## Tests

| Test | RED before the fix | GREEN after |
|---|---|---|
| `Cortex.Blueprint.Reparent.TransientMemberReadback` | `READBACK_MISMATCH`: `The CDO value of 'RuntimeRef' did not survive the move (added)` | passed |
| `Cortex.Blueprint.ClassSettings.RemoveInterface.CompileFlagIndependentHash` | hashes `056e9e44…` vs `2e8fbb9a…`; apply `STALE_PRECONDITION` | passed |
| Exposed-variable readback (reparent and adopt) | `The CDO value of 'ExposedRuntimeRef'/'RuntimeRef' did not survive the move (removed)` with the snapshot exclusion but no readback skip (`Saved/Issue291/RED_*_transient_removed.log`) | passed (`GREEN_*_transient.log`) |

Final RED/GREEN logs: `Saved/Issue291/RED_reparent_transient_removed.log`, `RED_adopt_transient_removed.log`, `GREEN_reparent_transient.log`, `GREEN_adopt_transient.log`, `GREEN_remove_interface_hash.log`; the first-cycle `added` RED and hash RED are the under `Saved/Issue291/TestLogs/`.

## Behavior visible to callers

- `blueprint.reparent` with a native transient member: succeeds even though the snapshot has no persisted default for it. An unexposed Blueprint variable produces no `cdo/<member>` row (the former false `added`); an exposed one produces a `removed` row that the readback ignores. The `variables/<name>` rows are `removed`.
- `blueprint.export_snapshot`: the `cdo` section no longer lists transient properties (including on existing assets); `compare_snapshots` cannot report a transient CDO row.
- `blueprint.remove_interface`: the dry run's `validation_hash` is accepted by an apply with a different `compile` flag; changing the asset still changes the fingerprint and the hash, so drift stays refused.

## Verification

See [../verification/2026-12-01-issue291.md](../verification/2026-12-01-issue291.md).
