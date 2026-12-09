# Issue 340: PIE click, split handling results and viewport readback — design

**Issue:** [etelyatn/UnrealCortex#340](https://github.com/etelyatn/UnrealCortex/issues/340)
**Date:** 2026-12-09
**Status:** Implemented

## Problem

Four gaps were collected while driving a new-window PIE session and reading the result back:

1. `inject_mouse` `click` dispatched the button-down and button-up back to back in one call, so a table/list entry
   that selects on the release of a press it captured never selected.
2. The click reply reported one `dispatched` flag (`down && up`); a `false` did not say which half failed, and the
   name reads as "sent" while the value means "handled by Slate".
3. `get_viewport_info` always read the level editor viewport, so during new-window PIE it reported the editor
   resolution and camera while `capture_screenshot` reported `source: "pie"`.
4. Nothing mapped screenshot client-area pixels to the screen coordinates `inject_mouse` takes.

## Decisions per item

| # | Gap | Decision |
|---|---|---|
| 1 | Same-call press and release | `click` becomes a real sequence: for `target=auto` a `move` to the point (Slate-only, no OS cursor move) then the press; for `target=pie_window` the press alone, because that route supplies its own widget path and must not move the cursor. Either way the release lands on a later core-ticker tick after `hold_ms` (optional, 0–2000, default 50 ms; a 0 hold is floored to 1 ms because `FTSTicker` executes tickers that become due inside the tick that added them) and re-locates its own Slate path, so a widget that moves between the press and the release still receives it — and if the point left the PIE viewport while the press was held, a release for the direct route falls back to the pointer captor inside the PIE window. `STableRow::OnMouseButtonDown` captures the mouse and `OnMouseButtonUp` runs selection and `Private_OnItemClicked` only while `HasMouseCapture()`, which is what the same-call pair defeated. |
| 2 | One conflated flag | The click reply is deferred until the release tick and reports `press_handled` and `release_handled` separately. `inject_key` reports `press_handled` (press, tap) or `release_handled` (release); `inject_input_action` `delivery=mapped_keys` reports `press_handled`; `inject_mouse` `move` and `scroll` report `handled`. `dispatched` is removed — a name that means "handled by Slate" is not preserved as an alias. |
| 3 | Editor viewport reported during PIE | `get_viewport_info` accepts `target` (`auto` default, `editor`, `pie`) and always reports `source` (`editor`/`pie`) and `pie_active`. `auto` follows the running session exactly like `capture_screenshot` `source=auto`; `pie` without a running session (or during Simulate-In-Editor) is refused with `PIE_NOT_ACTIVE`. The PIE branch reports the PIE viewport's pixel resolution, the window's client-area origin in screen space (`viewport_origin`), the player camera location/rotation (`camera_provenance: player_camera_manager`), and `view_mode: game`. |
| 4 | Pixels versus screen coordinates | `inject_mouse` accepts `space`: `screen` (default) or `viewport`. `viewport` reads `x`/`y` as PIE viewport pixels — the same pixels a PIE screenshot returns — and converts them with the inverse of the conversion `set_pie_cursor` uses (`FSceneViewport::SetMouse`): pixel → viewport-local → Slate absolute. DPI scaling is therefore handled by the geometry, not by a constant offset. The reply echoes the requested pixel as `viewport_x`/`viewport_y` and reports the resolved screen point as `x`/`y`. A pixel outside the viewport is refused rather than clamped. |

## Response contract

`editor.inject_mouse`:

| Field | When | Meaning |
|---|---|---|
| `space` | always | `screen` or `viewport` |
| `x`, `y` | always | the screen-space point the event was dispatched at |
| `viewport_x`, `viewport_y` | `space=viewport` | the requested viewport pixel |
| `press_handled`, `release_handled` | `click` | Slate handling of each half (reply is deferred until the release tick) |
| `handled` | `move`, `scroll` | Slate handling of the event |
| `cursor_moved` | `move` | unchanged (#305) |
| `hover_possible`, `reason` | click/move/scroll | unchanged (#318) |

`editor.inject_key`: `press_handled` for `press` and `tap`, `release_handled` for `release`.
`editor.inject_input_action` (`delivery=mapped_keys`): `press_handled`.

`editor.get_viewport_info`:

| Field | When | Meaning |
|---|---|---|
| `source` | always | `editor` or `pie` |
| `pie_active` | always | a PIE session is running |
| `target` | — | input only (`auto`, `editor`, `pie`) |
| `resolution` | always | editor active viewport size, or PIE viewport pixel size |
| `viewport_origin` | `source=pie` | client-area origin in screen space (`{x, y}`) |
| `camera_location`, `camera_rotation`, `view_mode` | always | editor client camera, or the PIE player camera (`view_mode: game`) |
| `camera_available`, `camera_provenance` | always | `editor_client`, or `player_camera_manager` |
| `screen_locked`, `pie_window_visible`, `pie_window_frontmost` | always | unchanged (#318) |

## Compatibility

- Items 1 and 2 change `editor.inject_mouse` click semantics: the reply arrives after `hold_ms` and the reply no
  longer carries `dispatched`. `dispatched` is also removed from `inject_key` and `inject_input_action`; the split
  fields carry the same values. No alias is kept, per the repository's no-shim rule.
- A `click` cannot run inside `core.batch_query`: subcommands run without a deferred reply, so a public
  callback-less click is refused with `INVALID_OPERATION` before the press instead of half-running. Only
  `inject_input_sequence` mouse `click` steps (an explicit sequence flag) answer after the press and schedule
  the release.
- A click cancelled between the press and the release (TCP disconnect, PIE end) reports `OperationCancelled`;
  no release is sent, so a disconnected client can leave the pressed widget holding the capture until the next
  click's release or PIE end. Key and sequence injections share that cancellation semantics.
- Item 3 is additive (`target`, `source`, `pie_active`, `camera_available`, `camera_provenance`,
  `viewport_origin`); the editor branch keeps its previous fields and values.
- Item 4 is additive (`space`, `viewport_x`, `viewport_y`); the default is the previous screen-space behavior.

## Non-goals

- No OS cursor move for `click` (only `move` places the cursor, unchanged from #305).
- No streamed per-half event feed: the reply is the two flags.
- No change to `capture_screenshot`; `space: viewport` closes the pixel mapping the issue asked for without a
  second origin call.
- No UMG-specific handling: the fix is at the Slate dispatch level and applies to any Slate table/list row.

## Remaining scope

- The click regression uses a synthetic `SListView` row in a topmost test window rather than a UMG `TileView`
  screen (the sandbox has no TileView fixture). Both go through `STableRow` capture and release selection.
- Live proof covers the plugin build of this branch; no separate release-byte verification.

**Implementation:** [2026-12-09-issue340-pie-click-readback-impl.md](2026-12-09-issue340-pie-click-readback-impl.md)
