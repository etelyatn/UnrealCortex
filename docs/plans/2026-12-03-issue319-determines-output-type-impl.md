# Issue 319 implementation guide

Design: [2026-12-03-issue319-determines-output-type-design.md](2026-12-03-issue319-determines-output-type-design.md).

## Steps

1. **Red:** `Source/CortexGraph/Private/Tests/CortexGraphPatchDeterminesOutputTypeTest.cpp`
   - `DefaultsAndConnect`: `graph.apply_patch` adds `UGameplayStatics::GetActorOfClass` with `defaults.ActorClass` set to a Blueprint `AActor` subclass and connects `ReturnValue` to a `VariableGet` on that subclass (`compile=false` immediate retype, `compile=true` full compile + readback, and idempotent replay).
   - `PinUpdatesAndConnect`: `pin_updates` on an existing `GetActorOfClass` node + same-patch connection (`PIN_TYPE_MISMATCH` negative check on unrelated subclass, positive preview/apply/compile, and `null` reset reverting `ReturnValue` to `AActor`).
   - `PinUpdatesRollback`: induced readback failure after `pin_updates` restores `ActorClass` default, `ReturnValue` pin type (`AActor`), authoring fingerprint, generated digest, and compile status.
2. **Green:**
   - `Source/CortexGraph/Private/Operations/CortexGraphPinDefaults.cpp`:
     - Add `NotifyPinDefaultChanged` and invoke `Node->PinDefaultValueChanged(Pin)` across `ApplyDefault` (preserving `UK2Node_GenericCreateObject` `ReconstructNode` + `bDisableOrphanPinSaving` handling).
   - `Source/CortexGraph/Private/Operations/CortexGraphPatchOps.cpp`:
     - Set `PlanningBlueprint->Status = BS_BeingCreated` and keep cloned planning nodes `RF_Transient` without `RF_Transactional`.
     - Replace `ValidateTaggedDefaults` with `ApplyPlannedTaggedDefaults` on `PlanningGraph` before `AddPlannedPinSignature` and reuse reconciliation.
     - Apply `pin_updates` via `FCortexGraphPinDefaults::ApplyDefault` during `Preflight` before connection checks, re-resolving the updated pin fail-closed.
3. **Verify & review:**
   - Run `Cortex.Graph+` and `Cortex.Blueprint+` via `cli/Testing/RunTests.ps1`, Python MCP unit tests + `sync_fallback.py --from-fixture --check`, `clang-cl` syntax verification, and final read-only Opus review via `agy`.
   - Record results in `docs/verification/2026-12-03-issue319.md`.
