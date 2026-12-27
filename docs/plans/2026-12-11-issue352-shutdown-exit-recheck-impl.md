# Issue 352 implementation guide

Design: [2026-12-11-issue352-shutdown-exit-recheck-design.md](2026-12-11-issue352-shutdown-exit-recheck-design.md).

## Steps

1. **Red:** `Source/CortexCore/Private/Tests/CortexShutdownCommandTest.cpp`
   - `Cortex.Core.Shutdown.ExitRecheck`: create a `/Game/__CortexShutdownRecheckTest_*` package, set its dirty flag, `FCortexShutdownOps::TryArmExit()`, then `RunExitTick(false, Capture)` with a lambda that stores the result. Expect `false` (no exit), the captured `UNSAVED_CHANGES`, `details.count >= 1`, the fixture in `details.dirty_packages`, the flag still set, and `IsExitArmed() == false`. Clear the flag and mark the package garbage.
   - `Cortex.Core.Shutdown.RefusesDirty` also asserts `IsExitArmed() == false` after each request-time refusal; the dirty check runs before the guard, so a repeated call cannot distinguish the guard and is not used as evidence.
2. **Green:**
   - New `Source/CortexCore/Private/Operations/CortexShutdownOps.{h,cpp}`: `TryArmExit`, `DisarmExit`, `IsExitArmed`, and `RunExitTick(bool bForce, const FDeferredResponseCallback&)` with the internal re-check/force-clear/response builder as described in the design.
   - `CortexCoreCommandHandler.cpp`: keep the request-time dirty refusal, replace the function-local static guard with `FCortexShutdownOps`, refuse a callback-less invocation with `INVALID_OPERATION` before arming, and replace the inline exit ticker with a deferred ticker that calls `RunExitTick` and requests the exit on `true`.
   - Remove the request-time force snapshot and `(void)DeferredCallback;`; `force: true` reads the discarded packages from the tick.
3. **Schema:** update the `shutdown` description in `GetSupportedCommands()` to state that the check runs again at the exit tick. The command's name and params are unchanged and the fallback stores names/params only, so `scripts/sync_fallback.py --from-fixture --check` must pass unchanged (it does). `capabilities_cache_full.json` is already stale at plugin 0.3.0 (missing the `anim` domain and later params): refreshing it wholesale is a separate concern, not part of this fix; the live cache written by the rebuilt editor carries the new description.
4. **Docs:** this design/impl pair, `docs/verification/2026-12-11-issue352.md`, README editor-management paragraph, sandbox `docs/systems/cortex-core.md` entry.
5. **Verify & ship:** build, `Cortex.Core+`, live race smoke, live clean shutdown and live batch refusal, Python MCP suites, independent review, PR, merge, close issue 352.

## Addendum 2026-12-27: running play session

- `CortexShutdownOps.{h,cpp}`: `EndPlaySession()`, called by `RunExitTick`; `CortexAssetOps.cpp` calls it before it loads a map. `CortexCore.Build.cs` adds `RenderCore`.
- `Cortex.Core.Shutdown.EndsPlaySession` starts a session and runs the exit tick: `Clean` expects the exit after the session ended, `DirtiedByTheEnd` expects `UNSAVED_CHANGES` for a package that the end of the session dirties. Where other tests left unsaved packages, both expect the session to keep running instead, so run `Cortex.Core.Shutdown` on its own as well.
- The engine exit itself is covered by live runs only: shutdown while playing in a new window and in the level viewport must end with exit code 0.
