# Issue 352 design: `core.shutdown` re-checks unsaved packages at the exit tick

**Request:** [UnrealCortex#352](https://github.com/etelyatn/UnrealCortex/issues/352). `core.shutdown` with `force: false` checks dirty packages once when the request arrives and then calls `FPlatformMisc::RequestExit(false)` from a ticker 0.1 s later without checking again. `RequestExit` bypasses the main frame's close path, so a package that becomes dirty between the two moments is discarded without a save prompt.

## Root cause

`CortexCoreCommandHandler.cpp` decides `UNSAVED_CHANGES` from `FCortexDirtyPackageOps::CollectDirtyPackages()` inside the command, sets a static guard, schedules a ticker, and returns success. The ticker lambda only clears flags for `force: true` and calls `RequestExit`. Nothing re-evaluates the non-forced case, and because the success response was already sent the caller cannot learn about a refusal either.

## Decision

The accepted shutdown's answer becomes deferred until the exit tick, and the tick re-checks before it requests the exit.

1. **Request-time refusal is unchanged.** Packages dirty when the request arrives are refused synchronously with `UNSAVED_CHANGES` (`details.count`, `details.dirty_packages`), no exit is armed, no flag is touched, and a repeated call is refused the same way.
2. **Accepted requests answer from the tick.** The handler arms the exit guard (`FCortexShutdownOps::TryArmExit`) and schedules one core-ticker entry 0.1 s later, returning `bIsDeferred`. The transport sends its usual `status: deferred` ack.
3. **The tick body is `FCortexShutdownOps::RunExitTick(bForce, Callback)`:**
   - collects dirty packages again;
   - `force: false` and any dirty: builds the same `UNSAVED_CHANGES` error shape and leaves every dirty flag untouched;
   - `force: true`: clears dirty flags (unchanged behavior), then returns success carrying the packages actually discarded at the tick;
   - `force: false` and clean: returns success;
   - delivers the result through the deferred callback, disarms the guard on a refusal, and returns whether the caller must request the exit.
   This puts the re-check, the answer and the guard transition in one testable operation; the ticker lambda only calls it and, on `true`, calls `FPlatformMisc::RequestExit(false)`.
4. **The ticker answers before it exits.** `RequestExit(false)` only requests the engine exit and posts the quit message; it does not terminate the process, so the synchronous socket send inside the callback completes first. A refusal also disarms the guard so a later request can retry after saving. A send that would block is queued by the transport and can be discarded when the server stops; the Python callers already treat a closed connection during shutdown as "Shutdown initiated", and delaying the exit to retry the flush would widen the window this fix closes.
5. **The 0.1 s delay stays to preserve current behavior.** Packages dirtied during the delay are caught by the re-check. The remaining unguarded window is the tail of the exit frame after the core ticker (remaining core tickers, deferred commands, end-of-frame work); the exit frame processes no Slate input, so new editor-side edits cannot land there.
6. **`shutdown` requires the deferred response callback.** The check sits after the request-time dirty refusal and before arming. TCP always supplies a callback; a direct router call or a batch step (neither passes one) is refused with `INVALID_OPERATION` and arms nothing, instead of exiting an editor on a path that cannot report the re-check. A batch step with dirty packages still gets the request-time `UNSAVED_CHANGES` (that refusal needs no callback).

**Rejected:** routing the exit through the editor's main-frame close path to reuse its save prompt. It requires MainFrame/editor-UI dependencies in CortexCore and opens a modal dialog that can block forever with nobody at the machine; the MCP caller would time out with the editor in an unknown modal state. The issue's expected outcome explicitly allows the re-check alternative.

## Response contract

- Complete success: `{message: "Shutdown initiated", force}` plus, for `force: true`, `discarded_count` and `discarded_packages` — now the packages cleared at the tick rather than the request-time snapshot.
- Complete refusal: the same `UNSAVED_CHANGES` payload as a request-time refusal.
- Batch: `core.batch`/`core.batch_query` execute sub-commands without a deferred callback, so a clean shutdown step is now refused with `INVALID_OPERATION` and does not exit the editor (a dirty one keeps the request-time `UNSAVED_CHANGES`). A batch that reported success while exiting the editor, and could not report a refusal, is not a supported use case.

## Verification

- Automation `Cortex.Core.Shutdown.ExitRecheck`: arm the guard, dirty a `/Game` fixture package, call `RunExitTick(false, capture)`, and assert the captured result is `UNSAVED_CHANGES` naming the fixture, the return value is `false`, the flag is untouched, and `IsExitArmed()` is false. The success branch and `force: true` clear are not exercised in automation: a clean success and clearing every dirty flag are both impossible in a shared editor with a real unsaved level; the live clean shutdown and the live batch refusal are their evidence.
- Live race proof over raw TCP: with `core.list_dirty_packages` at `count == 0`, write `core.shutdown {"force":false}` and a dirtying command in one send. The shutdown is dispatched first (its ticker is armed at +0.1 s), the dirtying command runs synchronously in the same server loop, and the exit tick must answer `UNSAVED_CHANGES` naming the package. The first response line must be `status: deferred`, the complete line must be the refusal, and `get_status` must still answer.
- Live clean path and gate: a clean `core.shutdown {"force":false}` must answer deferred then complete success and exit the process; a `core.batch` step `core.shutdown` on a clean editor must answer `INVALID_OPERATION` and leave the editor running.
- Python MCP suites are unaffected (the client already completes deferred commands); run them as the transport gate.

## Excluded

- No new parameters, no new command, no change to `force: true` semantics or to the exit mechanism itself.
- The main-frame close/save-prompt route above.

## Addendum 2026-12-27: running play session

`RequestExit` with a Play In Editor session running crashed: the engine ends the session during editor teardown, where `UEditorEngine::EndPlayMap` uses subsystems that are already gone. The exit tick now ends the session itself:

- `RunExitTick` calls `FCortexShutdownOps::EndPlaySession()` before the re-check, but only when that check would not refuse anyway (`force: true`, or nothing dirty). A shutdown refused for packages that were already unsaved therefore leaves the session running.
- The re-check, the answer and the exit follow as before. A package that the end of the session dirties refuses a non-forced shutdown; the session has ended then.
- `EndPlaySession()` flushes rendering before `EndPlayMap`, because the tick runs after Slate has queued this frame's window draw, which may hold the play viewport. It checks for the session again after the flush, which can run game-thread tasks.
- `core.open_asset` uses the same function before it loads a map.
- Without a play world in the editor process there is nothing to end, so a game that runs only as a separate process keeps running.
