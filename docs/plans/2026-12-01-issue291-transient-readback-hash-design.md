# Issue 291: transient readback and compile-independent remove_interface hash

Request: https://github.com/etelyatn/UnrealCortex/issues/291, reported by @etelyatn (UnrealCortex 0.4.33, UE 5.8, macOS).

## Outcome and boundary

1. A Blueprint object variable that a native `UPROPERTY(Transient)` member replaces no longer fails the `blueprint.reparent` or `blueprint.adopt_native_member` readback. The readback does not require a persisted CDO default to move into a transient member; the `variables` section still proves the Blueprint variable was removed.
2. `blueprint.remove_interface` returns the same `validation_hash` for the same asset state and plan regardless of the execution-only `compile` flag. A dry run that left `compile` at its default authorizes an apply with `compile:false`; asset drift still invalidates the hash.

Out of scope: the generic recovery behavior when a rollback cannot be verified (the asset stays `blocked` by the existing mutation guard). Issue 291 points that clause at #284, which remains open. The local reproduction of this report restored cleanly and did not block; removing the false readback removes the path that led to the reported block.

## Source basis

At base `df64f7e5` (0.4.36):

- `blueprint.reparent` takes its readback from `MemberDeltaSections()` = `variables` + `cdo` and requires every variable the native parent replaces to be `removed` from `variables` and its CDO record to be `moved` (`CortexBPReparentOps.cpp`, `Spec.Verify`). A Blueprint runtime variable without `CPF_Edit`/`CPF_BlueprintVisible` is absent from the before-CDO snapshot; after the move the exposed native transient property is present, so the diff reports kind `added` and the readback fails with `READBACK_MISMATCH`. The effective values on both sides are null, which is the reported false positive.
- `FCortexBPSnapshotOps::BuildCdo` applies `IsSnapshotProperty` (`CPF_Edit`/`CPF_BlueprintVisible`, not deprecated, not a delegate). Excluding `CPF_Transient` there is wrong: `FProperty::ShouldSerializeValue` skips transient properties for persistent archives only when `!Ar.IsSerializingDefaults()`, and `UObject::SerializeScriptProperties` calls `StartSerializingDefaults()` for every `RF_ClassDefaultObject`. A class default object therefore persists its transient values (a full compile also clears `FBPVariableDescription::DefaultValue`, leaving the CDO as the store), and transient CDO records belong in the persisted-default snapshot, migration fingerprint, rollback comparison and `export_snapshot`/`compare_snapshots`.
- `adopt_native_member` has the same CDO "moved" requirement (`CortexBPAdoptMemberOps.cpp`) and its own direct value check for `transfer_default`. A transient target with an unexposed source variable can produce the same `added` diff.
- `RemovalValidationHash` (`CortexBPClassSettingsOps.cpp`) serialized `asset_path`, `interface`, `preserve_implementations`, `compile`, the function/island plan and the live fingerprint into the hash. A dry run with the default `compile:true` therefore produced a hash that an apply with `compile:false` rejected as `STALE_PRECONDITION`, even though the asset, the plan and the fingerprint were unchanged.

## Contract

`FCortexBPSnapshotOps::BuildCdo` is unchanged: transient properties remain in the `cdo` section because they are part of the saved class defaults.

The reparent and `adopt_native_member` readbacks skip the CDO "moved" requirement when the resulting native member carries `CPF_Transient`. Its value is runtime state for the migration decision, so an unrecorded source variable (`added`), a removed record, or a runtime-filled value must not fail the readback. The `variables` section still must show the Blueprint variable `removed`; a non-transient native member keeps the strict `moved` requirement, so a genuine persisted-default loss still fails closed. `adopt_native_member` additionally keeps its direct `ValueEquals` CDO check for `transfer_default`.

`RemovalValidationHash` keeps the asset path, interface path, `preserve_implementations`, the function/island plan and the fingerprint. It no longer serializes `compile`. `compile` still controls the guarded run; the apply response continues to report `compiled: bCompile`.

## Rejected alternatives

- Exclude `CPF_Transient` from `BuildCdo`. It misreads engine CDO serialization, changes `migration_state_hash` and exported snapshots for every Blueprint with transient class defaults, and makes a transient Blueprint variable moved to a non-transient native member fail as `added` (`PersistentRuntimeRef` regression test).
- Special-case only the `added` kind. A runtime-filled transient CDO value (`changed`) would still fail, and adopt has the same requirement.
- Compare only effective values. A transient target's value is not the persisted default the readback is proving; `adopt_native_member` already performs the direct value comparison it needs.
- Refuse a `compile` flag mismatch with a clearer error. It rejects a legitimate apply (the preview already commits to the asset state) instead of fixing the flag-dependent hash.

## Verification

See [../verification/2026-12-01-issue291.md](../verification/2026-12-01-issue291.md).
