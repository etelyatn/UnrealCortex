# Issue 291: transient readback and compile-independent remove_interface hash

Request: https://github.com/etelyatn/UnrealCortex/issues/291, reported by @etelyatn (UnrealCortex 0.4.33, UE 5.8, macOS).

## Outcome and boundary

1. A Blueprint object variable that a native `UPROPERTY(Transient)` member replaces no longer fails the `blueprint.reparent` readback. The persisted-default snapshot records no transient CDO property, so the replaced member cannot appear as `added`/`changed`; a reparent whose only CDO difference was the transient member now succeeds and reports the variable removed.
2. `blueprint.remove_interface` returns the same `validation_hash` for the same asset state and plan regardless of the execution-only `compile` flag. A dry run that left `compile` at its default authorizes an apply with `compile:false`; asset drift still invalidates the hash.

Out of scope: the generic recovery behavior when a rollback cannot be verified (the asset stays `blocked` by the existing mutation guard). Issue 291 points that clause at #284, which remains open. The local reproduction of this report restored cleanly and did not block; removing the false readback removes the path that led to the reported block.

## Source basis

At base `df64f7e5` (0.4.36):

- `FCortexBPSnapshotOps::BuildCdo` (`CortexBPSnapshotOps.cpp`) recorded every property passing `IsSnapshotProperty` (`CPF_Edit` or `CPF_BlueprintVisible`, not deprecated, not a delegate). `CPF_Transient` was not excluded, although `BuildOverrides` already excludes transient component properties because they are runtime state.
- `blueprint.reparent` takes its readback from `MemberDeltaSections()` = `variables` + `cdo` and requires every variable the native parent replaces to be `removed` from `variables` and its CDO record to be `moved` (`CortexBPReparentOps.cpp`, `Spec.Verify`). A Blueprint runtime variable without `CPF_Edit`/`CPF_BlueprintVisible` is absent from the before-CDO snapshot; after the move the exposed native transient property is present, so the diff reports kind `added` and the readback fails with `READBACK_MISMATCH`. The effective values on both sides are null, which is the reported false positive.
- `RemovalValidationHash` (`CortexBPClassSettingsOps.cpp`) serialized `asset_path`, `interface`, `preserve_implementations`, `compile`, the function/island plan and the live fingerprint into the hash. A dry run with the default `compile:true` therefore produced a hash that an apply with `compile:false` rejected as `STALE_PRECONDITION`, even though the asset, the plan and the fingerprint were unchanged.

## Contract

`FCortexBPSnapshotOps::BuildCdo` excludes properties carrying `CPF_Transient`. They are not serialized class defaults, so they do not belong to the persisted-default snapshot, the migration fingerprint, the reparent CDO delta, the rollback snapshot comparison or the `export_snapshot`/`compare_snapshots` sections. The `variables` section still records a Blueprint variable's own `transient` flag; this change is limited to CDO property records.

The reparent and `adopt_native_member` readbacks skip the CDO "moved" requirement for a member that is transient in the resulting generated class. Without this, an exposed Blueprint variable would diff as `removed` (it was recorded before the move and is excluded after) and fail the same readback the issue reports. A transient replacement therefore has no persisted default to move; the `variables` section still proves the Blueprint variable was removed. The delta still reports the snapshot transition for an exposed variable (`removed`); the unexposed variable's former `added` row disappears entirely because the transient member is no longer recorded.

`RemovalValidationHash` keeps the asset path, interface path, `preserve_implementations`, the function/island plan and the fingerprint. It no longer serializes `compile`. `compile` still controls the guarded run; the apply response continues to report `compiled: bCompile`.

## Rejected alternatives

- Special-case only the reparent readback (ignore `added` transients). Leaves the same noise in `export_snapshot`/`compare_snapshots`, the migration fingerprint and the guarded-run rollback comparison, and keeps inconsistent rules between CDO and component snapshots.
- Exclude transient properties from the snapshot without adjusting the readbacks. An exposed Blueprint variable that the transient native member replaces would diff as `removed` and fail with the same `READBACK_MISMATCH`.
- Compare "effective values" instead of excluding transient records. A transient CDO value is not a serialized default, so equality is not meaningful and a runtime-filled value would still read as a change.
- Refuse a `compile` flag mismatch with a clearer error. It rejects a legitimate apply (the preview already commits to the asset state) instead of fixing the flag-dependent hash.

## Verification

See [../verification/2026-12-01-issue291.md](../verification/2026-12-01-issue291.md).
