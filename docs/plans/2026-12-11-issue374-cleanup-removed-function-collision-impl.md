# Issue 374 implementation: cleanup_migration removed-function preflight

Date: 2026-12-11
Design: `docs/plans/2026-12-11-issue374-cleanup-removed-function-collision-design.md`

## Changes

`Source/CortexBlueprint/Private/Operations/CortexBPCleanupOps.cpp`

- After `GraphsRemovedByCall` is computed, `IsListedFunctionKey` resolves a `function:<name>` plan key
  to its function graph and returns true only when that graph is scheduled for removal by this call.
- `RequiredCollisions` and `Blocking` now apply that predicate alongside the existing
  `IsListedVariableKey` filter. No change to `FCortexBPReparentOps` (the `reparent` command keeps its
  full preflight), to the response shape, or to the apply sequence.

`Source/CortexBlueprint/Private/Tests/CortexBPCleanupReportingTest.cpp`

- `Cortex.Blueprint.Cleanup.Reporting.RemovedFunctionCollision`:
  - an unlisted `NativeCall` function (same name as `ACortexBPAdoptParent::NativeCall`) still yields
    `can_apply=false` and a `function:NativeCall` `blocking_collision` blocker with `NAME_COLLISION`;
  - the same dry run with `remove_functions: ["NativeCall"]` reports zero blockers, `can_apply=true`,
    and `reparent_plan.blocking` without the key;
  - one guarded apply removes the graph, changes the parent, compiles to `BS_UpToDate`, and reports
    `removed_functions: ["NativeCall"]`.

## Verification

- Red: the new test failed on the pre-fix build with `can_apply=false`, one blocker, and the apply
  refused (`AutomationTest_2026-12-11_211118.log`).
- Green: `.\RunTests.ps1 'Cortex.Blueprint.Cleanup+' -Timeout 600` after the fix: 45/45 passed,
  including the new test, with no unexpected warning/error lines (`AutomationTest_2026-12-11_211318.log`).
- Build: `CortexSandboxEditor Win64 Development` succeeded.

## Limits

- Verified on UE 5.8 / Windows only. The filter is engine-agnostic reflection over
  `Blueprint->FunctionGraphs`; no new engine API is used.
