# Issue 318 design: PIE cursor hoverability and window diagnostics

**Request:** [UnrealCortex#318](https://github.com/etelyatn/UnrealCortex/issues/318). On a locked macOS screen (`CGSSessionScreenIsLocked = true`), `editor.set_pie_cursor` moves the OS cursor and returns success (`player_mouse_position` updated), yet Slate never routes hover to the PIE window, leaving scripted hover harnesses failing with no diagnostic clue. The same silent hover failure happens whenever the PIE window is hidden, minimized, in a background editor tab, blocked by a modal dialog, or occluded / not under the cursor.

Decision: keep `set_pie_cursor` and `inject_mouse` succeeding as before (preserving backward behavior for non-hover callers) while reporting an explicit `hover_possible` boolean and `reason` string on every success response, and expose `screen_locked`, `pie_window_visible`, and `pie_window_frontmost` on `get_pie_state` and `get_viewport_info` so harnesses can fail fast before a run.

## Shared diagnostics (`FCortexEditorCursorOps`)

One shared helper in `CortexEditorCursorOps` evaluates PIE window and hover state on the Game Thread:

| Field | Semantics |
|---|---|
| `screen_locked` | OS session screen lock check. macOS: `CGSessionCopyCurrentDictionary()` (`CGSSessionScreenIsLocked` boolean/numeric or `kCGSessionOnConsoleKey == false`; absent lock key means unlocked). Windows: `WTSQuerySessionInformationW` (`WTS_SESSIONSTATE_LOCK`) plus `OpenInputDesktop(0, 0, DESKTOP_READOBJECTS)` failing with `ERROR_ACCESS_DENIED` or returning a non-`Default` desktop name (such as `Winlogon` / `Screen-saver`). Other platforms: `false`. Test override available under `WITH_DEV_AUTOMATION_TESTS`. |
| `pie_window_visible` | `true` when PIE (not Simulate-In-Editor) has a live `SWindow` containing the PIE `SViewport`, `PIEWindow->IsVisible() && !PIEWindow->IsWindowMinimized()`, and `FSlateApplication::GeneratePathToWidgetUnchecked` reaches the viewport widget (catching hidden background tabs). `false` when PIE is stopped or SIE. |
| `pie_window_frontmost` | `true` when `pie_window_visible` is `true`, no other Slate modal window is active above it, and `PIEWindow->GetNativeWindow()->IsForegroundWindow()` is `true`. `false` otherwise. (Background AI clients can still hover an uncovered PIE window, so non-frontmost alone does not set `hover_possible: false`.) |

## Hoverability evaluation at target screen coordinate

`EvaluatePIEHoverAtScreenPosition(ScreenPos)` checks in priority order:

| Condition | `hover_possible` | `reason` |
|---|---|---|
| `screen_locked == true` | `false` | `screen_locked` |
| No PIE window / no PIE `SViewport` | `false` | `no_pie_window` |
| PIE window hidden, minimized, or viewport not in a visible widget path | `false` | `pie_window_not_visible` |
| Active Slate modal window differs from `PIEWindow` | `false` | `modal_dialog_open` |
| Cursor user holds Slate mouse capture on a widget outside the PIE viewport (`!CaptorPath.ContainsWidget(ViewportWidget)`) | `false` | `mouse_captured` |
| `LocateWindowUnderMouse(ScreenPos)` misses `PIEWindow` or `ViewportWidget` (off-viewport or occluded by another Slate window), or on Windows `WindowFromPoint(ScreenPos)` resolves to an external/non-PIE OS window | `false` | `pie_window_not_under_cursor` |
| Otherwise | `true` | omitted |

## Command contract additions

- `editor.set_pie_cursor`: adds `hover_possible` (`boolean`) and `reason` (`string`, present only when `hover_possible` is `false`) evaluated at the placed cursor screen position.
- `editor.inject_mouse`: adds `hover_possible` (`boolean`) and `reason` (`string`, present only when `hover_possible` is `false`) evaluated at the target screen position for `move`, `click`, and `scroll`.
- `editor.get_pie_state`: adds `screen_locked`, `pie_window_visible`, `pie_window_frontmost`.
- `editor.get_viewport_info`: adds `screen_locked`, `pie_window_visible`, `pie_window_frontmost`.

## Non-goals

- Do not turn `set_pie_cursor` or `inject_mouse` into errors when `hover_possible` is `false`; callers that only need `GetMousePosition` or Slate-only click/scroll retain existing success semantics.
- Do not add a new standalone command; extend the four existing commands requested in #318.
- Do not add speculative macOS `CGWindowListCopyWindowInfo` heuristics without a Mac runtime to verify macOS 15 system overlay layers; `CGSessionCopyCurrentDictionary` + Slate hit-testing cover the macOS locked-screen and window-visibility paths cleanly.

## Acceptance

| Criterion | Proof |
|---|---|
| `get_pie_state` and `get_viewport_info` report `screen_locked`, `pie_window_visible`, `pie_window_frontmost` when stopped and in PIE | `Cortex.Editor.PIE.WindowDiagnosticsState` + updated stopped tests |
| `set_pie_cursor` and `inject_mouse` report `hover_possible: false, reason: "screen_locked"` when session screen is locked | `Cortex.Editor.PIE.HoverDiagnostics.ScreenLocked` |
| `set_pie_cursor` and `inject_mouse` report `hover_possible: false` with accurate `reason` when PIE window is hidden/minimized, blocked by a modal window, off-viewport, or occluded by another window | `Cortex.Editor.PIE.HoverDiagnostics.WindowVisibilityAndOcclusion` |
| Unoccluded unlocked PIE reports `hover_possible: true` with no `reason` | `Cortex.Editor.PIE.HoverDiagnostics.HoverPossibleWhenClear` |
| Existing Editor tests, Python non-e2e suite, Clang syntax gate, and live MCP/editor smoke pass | `Cortex.Editor+`, `pytest`, `clang-syntax-check.py`, live editor run |
