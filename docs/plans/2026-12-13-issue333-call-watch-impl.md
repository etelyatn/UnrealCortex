# Issue 333 implementation plan

**Goal:** deliver [UnrealCortex#333](https://github.com/etelyatn/UnrealCortex/issues/333) per
`2026-12-13-issue333-call-watch-design.md`.

## Steps

1. RED: `Tests/CortexQACallWatchTest.cpp` with `Tests/CortexQACallWatchTestTypes.h` fixtures: ProcessEvent calls,
   script-VM native call from hand-built bytecode (arguments evaluated once, bytecode advanced once), object and class
   filters including subclass instances, restore of the entry point on stop, refusals that hook nothing, event cap.
2. CortexQA: `Calls/CortexQACallWatcher.{h,cpp}` (patch/restore, thunk, recording),
   `Operations/CortexQACallWatchOps.{h,cpp}` (parsing, resolution, JSON); register `start_call_watch` /
   `stop_call_watch` in `FCortexQACommandHandler`; restore everything in `FCortexQAModule::ShutdownModule`.
3. Verify: build, `Cortex.QA+`; live smoke in the editor: a Blueprint whose BeginPlay calls `SetActorHiddenInGame(true)`,
   watched during PIE through a class watch on `Actor`.
4. Sync: capabilities fallback (`sync_fallback.py`) and fixture, Python tests, `docs/systems/cortex-qa.md`, toolkit
   skill/resources and the pinned MCP surface fixture, plugin patch bump.

## Constraints

- Test helpers use the `CallWatch` prefix: unity builds merge anonymous namespaces across the module's files.
- Zero warnings: native class lookups never call `LoadObject` (a missing `/Script/` class would log a warning).
