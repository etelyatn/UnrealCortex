# Issue 291 implementation: transient readback and compile-independent hash

Design: [2026-12-01-issue291-transient-readback-hash-design.md](2026-12-01-issue291-transient-readback-hash-design.md).

## Changes

- `Source/CortexBlueprint/Private/Operations/CortexBPReparentOps.cpp`: the CDO "moved" requirement is skipped when the resulting native member carries `CPF_Transient`; the `variables`-removed check stays first and unchanged, and non-transient members still require `moved`.
- `Source/CortexBlueprint/Private/Operations/CortexBPAdoptMemberOps.cpp`: the same transient-target skip in the shared `adopt_native_member` readback. The direct `ValueEquals(Native, Cdo, ExpectedValue)` transfer check is unchanged.
- `Source/CortexBlueprint/Private/Operations/CortexBPClassSettingsOps.{h,cpp}`: `RemovalValidationHash` loses its `bCompile` parameter and no longer serializes `compile`; the comment states the hash covers the asset state and plan. The call site in `RemoveInterface` passes the same intent minus the flag.
- `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp`: the `remove_interface` description states that the validation hash does not commit to execution flags such as `compile`.
- `Source/CortexBlueprint/Private/Tests/CortexBPAdoptTestTypes.h`: `ACortexBPTransientParent`, an Actor parent with `RuntimeRef`/`ExposedRuntimeRef` (`UPROPERTY(Transient, BlueprintReadWrite)`) and `PersistentRuntimeRef` (`UPROPERTY(BlueprintReadWrite)`).
- `Source/CortexBlueprint/Private/Tests/CortexBPReparentApplyTest.cpp`: `Cortex.Blueprint.Reparent.TransientMemberReadback`. Three object variables are compiled into a Blueprint on `AActor`: `RuntimeRef` (unexposed, `CPF_None`), `ExposedRuntimeRef` (default flags) and `PersistentRuntimeRef` (default flags plus `CPF_Transient`). After the acknowledged reparent to `ACortexBPTransientParent`: success, `readback_status=matched`, all three `variables` rows `removed`, `cdo/RuntimeRef` `added` (unrecorded source, transient target, ignored by the readback), `cdo/ExposedRuntimeRef` `moved`, and `cdo/PersistentRuntimeRef` `moved` (the transient Blueprint variable's persisted default reaches a non-transient native member).
- `Source/CortexBlueprint/Private/Tests/CortexBPAdoptMemberApplyTest.cpp`: `Cortex.Blueprint.AdoptMember.TransientMemberReadback`. A compiled Blueprint on `AActor` with an exposed `RuntimeRef` variable is handed `ACortexBPTransientParent` directly; `adopt_native_member` maps `RuntimeRef` to the transient native property. Asserts success, `readback_status=matched`, the variable `removed`, `cdo/RuntimeRef` `moved`, and the variable gone.
- `Source/CortexBlueprint/Private/Tests/CortexBPRemoveInterfaceSafetyTest.cpp`: `Cortex.Blueprint.ClassSettings.RemoveInterface.CompileFlagIndependentHash`. Previews the same implementer with `compile:true` and `compile:false`, asserts equal `validation_hash`, applies the `compile:true` preview's hash with `compile:false` and asserts the interface is gone.

`CortexBPSnapshotOps::BuildCdo` is deliberately unchanged: transient CDO properties are serialized for class default objects (`FProperty::ShouldSerializeValue` with `Ar.IsSerializingDefaults()`), so they stay in the snapshot, migration fingerprint, rollback comparison and export.

## Tests

| Test | RED | GREEN |
|---|---|---|
| `Cortex.Blueprint.Reparent.TransientMemberReadback` | `[READBACK_MISMATCH] ... The CDO value of 'RuntimeRef' did not survive the move (added)` (`Saved/Issue291/TestLogs/AutomationTest_2026-12-01_114923.log`). The transient-Blueprint-variable regression is separately RED with a transient-excluding snapshot probe: `The CDO value of 'PersistentRuntimeRef' did not survive the move (added)` (`Saved/Issue291/RED_persistent_transient_variable.log`). | passed (`Saved/Issue291/GREEN_reparent_transient_final.log`). |
| `Cortex.Blueprint.AdoptMember.TransientMemberReadback` | No base failure for the exposed case (the added case is covered by the reparent test); the test locks the shared readback and snapshot behavior. | passed (`Saved/Issue291/GREEN_adopt_transient_final.log`). |
| `Cortex.Blueprint.ClassSettings.RemoveInterface.CompileFlagIndependentHash` | hashes `056e9e44…` vs `2e8fbb9a…`; apply `STALE_PRECONDITION` (`Saved/Issue291/TestLogs/AutomationTest_2026-12-01_115005.log`). | passed (`Saved/Issue291/GREEN_remove_interface_hash.log`). |

## Behavior visible to callers

- `blueprint.reparent` / `blueprint.adopt_native_member` with a transient native target: succeeds even when the source Blueprint variable was not recorded in the snapshot; the `variables` section still reports it `removed`, and a non-transient target still fails closed on a lost default.
- `blueprint.export_snapshot` / `compare_snapshots` / `migration_state_hash`: unchanged for transient CDO properties.
- `blueprint.remove_interface`: the dry run's `validation_hash` is accepted by an apply with a different `compile` flag; changing the asset still changes the fingerprint and the hash, so drift stays refused.

## Verification

See [../verification/2026-12-01-issue291.md](../verification/2026-12-01-issue291.md).
