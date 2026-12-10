# Issue 340: PIE click, split handling results and viewport readback — implementation

**Design:** [2026-12-09-issue340-pie-click-readback-design.md](2026-12-09-issue340-pie-click-readback-design.md)
**Issue:** [etelyatn/UnrealCortex#340](https://github.com/etelyatn/UnrealCortex/issues/340)

## Shared contracts

| Surface | Change |
|---|---|
| `editor.inject_mouse` `click` | `target=auto`: Slate move, press, release on a core-ticker tick after `hold_ms`; `target=pie_window`: direct press, release on the same tick. With a client deferred callback the reply waits for the release and carries `press_handled` and `release_handled`; without one (a sequence step) it answers after the press with `press_handled`. |
| `editor.inject_mouse` params | New `space` (`screen` default, `viewport`) and `hold_ms` (click only, 0–2000, default 50, strict number, refused for move/scroll). |
| `editor.inject_mouse` results | `dispatched` removed: `handled` for move/scroll, `press_handled`/`release_handled` for click. `space` always echoed; `viewport_x`/`viewport_y` when `space=viewport`; `x`/`y` are the resolved screen point. |
| `editor.inject_key` results | `dispatched` -> `press_handled` (press, tap) / `release_handled` (release). |
| `editor.inject_input_action` results | `delivery=mapped_keys` replies `press_handled` instead of `dispatched`. |
| `editor.get_viewport_info` | New `target` (`auto` default, `editor`, `pie`; `pie` refuses without a running session with `PIE_NOT_ACTIVE`); always reports `source`, `pie_active`, `camera_available`, `camera_provenance`; the PIE branch reports the PIE viewport resolution, `viewport_origin`, the player camera and `view_mode: game`. |

## Source map

| Area | Files / symbols |
|---|---|
| Click release tick | `CortexEditorInputOps.cpp`: `ScheduleMouseRelease` (core ticker, cancel token, direct vs Slate route, completes the pending input callback), `InjectMouse` click branch (callback-less public click refused, 1 ms hold floor), `TryLocatePIECaptorPath` (release fallback when the point left the viewport), forward declaration of `DispatchDirectMouseButton`. |
| Viewport-space input | `CortexEditorCursorOps.cpp`: `TryViewportPixelToScreenPosition` (pixel -> viewport-local -> absolute, bounds check, optional viewport size). |
| Result fields | `CortexEditorInputOps.cpp`: `InjectKey` (press/tap/release), `InjectInputAction` (`mapped_keys`); `InjectMouse` move/scroll `handled`. |
| Viewport readback | `CortexEditorViewportOps.cpp` / `.h`: `GetViewportInfo(Params)` with target validation, PIE branch, `viewport_origin`, camera provenance. |
| Dispatch and capabilities | `CortexEditorCommandHandler.cpp`: `inject_mouse` passes the deferred callback; `get_viewport_info` passes params; capability text and `space`/`hold_ms`/`target` params. |
| Edge-case validation | `InjectMouse`: strict `space` string, strict finite `hold_ms` number in range, `hold_ms` refused for move/scroll, viewport pixel bounds. |
| MCP | `MCP/tests/fixtures/capabilities_cache_full.json` (four editor commands refreshed from the live cache), `MCP/src/cortex_mcp/_fallback_generated.py` regenerated with `scripts/sync_fallback.py --from-fixture`, `MCP/src/tools/editor/composites.py` `press_key` result docs. |

## Tests

| File | Tests | What failed before the change |
|---|---|---|
| `CortexEditor/Private/Tests/CortexEditorIssue340Test.cpp` | `Cortex.Editor.PIEInput.ClickListRow` | The click answered synchronously with `dispatched`; a topmost `SListView` row did not select on the release and no `press_handled`/`release_handled` existed. |
| same | `Cortex.Editor.PIEInput.ViewportReadback` | `source`/`pie_active`/`viewport_origin`/`camera_*` absent, PIE resolution reported the editor viewport, `space=viewport` unknown. |
| same | `Cortex.Editor.ViewportInfo.PIETargetWithoutPIE` | `target` was an unknown param and the editor source was unnamed. |
| same | `Cortex.Editor.PIEInput.InjectMouseFieldValidation` | `hold_ms`/`space` were unknown params answered with `PIE_NOT_ACTIVE` instead of `INVALID_FIELD`. |
| `CortexEditorIssue335Test.cpp` (updated) | `Cortex.Editor.PIEInput.CoveredViewportClick` | The covered-window click now answers on its release tick; asserts the echo, `press_handled` and the separately reported `release_handled`, and that the routed click leaves the OS cursor alone. |
| `CortexEditorInputPIETest.cpp` (updated) | `Cortex.Editor.Input.PIE.InjectMouse.Click` / `.MoveHoverPersists` | The click now needs its deferred reply (new `FCortexRunDeferredCommandAndExpectSuccess`); the move result field is `handled`. |
| `CortexEditorHoverDiagnosticsTest.cpp` (updated) | `Cortex.Editor.PIE.HoverDiagnostics.*` | The click reply is asserted after its release tick (issue-340 diagnostics are captured at press time and carried into the deferred reply). |

Fixture notes: the click test builds a one-row `SListView` in a topmost `SWindow` anchored over the PIE viewport, records whether the selection happened inside the command call, and holds the command handler (and so its PIE state, which owns the pending reply) for the whole test. The readback test starts new-window PIE through the command and compares the reply with the PIE viewport's own geometry, the player camera manager and `capture_screenshot`.

## Verification

See [docs/verification/2026-12-09-issue340.md](../verification/2026-12-09-issue340.md).

## Limitations

- The click regression uses a synthetic `SListView` row, not a UMG `TileView` (the sandbox has no TileView fixture); both select through `STableRow` capture and release.
- A deferred click cannot run inside `core.batch_query` (deferred commands are refused there, as for `inject_input_sequence`).
- `inject_input_sequence` mouse `click` steps answer after the press; the release still lands on the next tick.
- A public callback-less click (`core.batch_query`) is refused with `INVALID_OPERATION`; only sequence click steps answer early.
- A click cancelled between the press and the release reports the established `OperationCancelled` input result and sends no release, so a disconnected client can leave the pressed widget holding the capture until the next release or PIE end.
