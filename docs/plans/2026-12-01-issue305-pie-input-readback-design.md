# Issue 305 design: PIE hover, Blueprint search scopes, live widget geometry, wait_ready parameter

Issue: https://github.com/etelyatn/UnrealCortex/issues/305 (reported on 0.4.37, UE 5.8, macOS Apple Silicon; baseline for this work is `origin/main` 0.4.40, `81c35b65`).

## Report

Four independent readback/input gaps found while writing parity readbacks for a UMG widget migration:

1. `editor.inject_mouse` with `action: move` replies `dispatched: true` but UMG/Slate hover does not persist: the engine re-samples the real OS cursor, which never moved. `set_pie_cursor` works because it moves the OS cursor and the viewport's cached cursor position.
2. `blueprint.search` returns 0 matches for a function graph name that another graph calls, and for call-node title fragments. A 0 cannot be distinguished from "not found in the searched scopes".
3. `UWidget::GetCachedGeometry()` is not reflected to Python, so a live widget reads as 0×0 at the window origin. Hover harnesses cannot aim the cursor at a widget.
4. `editor.wait_ready` has two names for one idea: the MCP wrapper's `timeout_s` call window and the command's `timeout` readiness budget. Passing `timeout_s` inside `params` fails with `INVALID_FIELD`.

Linked items: #274 item 20 (gameplay deprojection; `set_pie_cursor` already covers it) and #277 item 4 (variable get/set nodes match in the pins area). Both issues are closed; this design keeps their behavior for default searches.

## Current behavior (source)

- `FCortexEditorInputOps::InjectMouse` / `DispatchMouseMove` (`Source/CortexEditor/Private/Operations/CortexEditorInputOps.cpp`) dispatch an `FPointerEvent` through `FSlateApplication::ProcessMouseMoveEvent` at the requested screen position. The OS cursor is untouched, so `FSlateApplication::OnMouseMove` (platform cursor re-sample) moves hover back to the real cursor.
- `FCortexEditorCursorOps::SetPIECursor` maps viewport pixels through `FSceneViewport::SetMouse`, which sets `CachedCursorPos` and the OS cursor, and records the original cursor for restore after PIE.
- `FCortexBPSearchOps::Search` supports `search_in` = pins, cdo, widgets. The graph scan matches pin defaults and, since #277, variable get/set member names. Call/macro/composite node names, node titles and function graph names are never inspected; the response does not state the searched scopes.
- `FCortexUMGLiveWidgetOps::BuildInstanceJson` / `BuildWidgetJson` emit state, properties, text, style and bindings, but no geometry. `SnapshotFormatVersion` is 1.
- `FCortexEditorTurnaroundOps::ParseWaitReadyParams` accepts only `timeout`; the MCP router's `_dispatch_timeout` widens the socket window from `params["timeout"]`.

## Decisions

### 1. `inject_mouse move` places the real OS cursor

`action: move` now places the real OS cursor (and the PIE viewport's cached cursor position) at the requested screen position through the same `FSceneViewport::SetMouse` path as `set_pie_cursor`, then dispatches the Slate move event at the resulting cursor position. A platform re-sample is therefore a no-op and hover persists.

- Only if the requested screen point maps inside the active PIE scene viewport; otherwise the command keeps the old Slate-only dispatch and reports `cursor_moved: false`.
- No PIE player viewport, no platform cursor, or hidden-cursor mouse capture (the engine would warp the cursor back): same fallback, `cursor_moved: false`.
- The move shares `set_pie_cursor`'s per-PIE restore session: the first placement records the OS cursor and one tick after `EndPIE` restores it if the human has not moved it since, with the existing `CortexEditorSelfCursorMove` expectation.
- `click` and `scroll` keep Slate-only behavior (they deliver synchronously and do not depend on persistent hover). The command description states the new move contract and the fallback.

### 2. `blueprint.search` gets a `nodes` scope and reports the scopes searched

- New `search_in` value `nodes`, default on with pins, cdo and widgets.
- `nodes` matches, per node: variable get/set member name (`variable_get`/`variable_set`, moved from the pins area), call function member name (`call_function`, `UK2Node_CallFunction` and subclasses), macro graph name (`macro_instance`), composite bound-graph name (`composite`), and the displayed node title (`node_title`, the first line of `ENodeTitleType::FullTitle`; later context lines such as "Target is Actor" are not matched). A node emits at most one node match: the specific member match wins over the title match.
- `pins` matches only pin defaults; the #277 variable matches move to `nodes`. Default searches keep returning exactly those matches; an explicit `search_in: ["pins"]` no longer returns variable nodes, and the #277 test is updated to request `nodes`.
- Every response carries `searched`: the enabled areas in the fixed order pins, nodes, cdo, widgets. A 0 therefore names what was inspected.
- Function graph declarations are reached through their entry node title (`node_title`); no separate graph-definition match is added, so a definition cannot masquerade as a call site.

### 3. Live widget geometry

Each `get_live_widgets` instance and each named child widget carries a `geometry` object:

| Field | Meaning |
|---|---|
| `slate_built` | the widget has a Slate widget; false means the other fields are the null-widget defaults |
| `absolute_position` | `FGeometry::GetAbsolutePosition()` in Slate screen coordinates (same space as `inject_mouse` x/y) |
| `absolute_size` | `FGeometry::GetAbsoluteSize()` in screen pixels |
| `local_size` | `FGeometry::GetLocalSize()` in Slate units |
| `viewport_position` | top-left in PIE viewport pixels (the space `set_pie_cursor` accepts), mapped through `FSceneViewport::GetCachedGeometry()` and `GetSizeXY()`; null without a PIE scene viewport or before the widget is built |

`snapshot_live_widgets` stores the same readback; `diff_live_widgets` compares it with the same flattening. `SnapshotFormatVersion` becomes 2 because the instance shape changed; a version-1 snapshot is refused with the existing unsupported-format message. `geometry` is a required instance field for format 2.

### 4. `editor.wait_ready` accepts `timeout_s` as an alias

- Native `wait_ready` accepts `timeout_s` when `timeout` is absent, with the same >0..3600 validation. Supplying both is `INVALID_FIELD` (ambiguous).
- The MCP router's `_dispatch_timeout` widens the receive window from `timeout`, else `timeout_s`.
- The wrapper's envelope `timeout_s` is unchanged; the alias only rescues callers who put it inside `params`.

## Response contract (delta)

| Command | Field | Type | Condition |
|---|---|---|---|
| `editor.inject_mouse` (move) | `cursor_moved` | boolean | always on move; false on the Slate-only fallback |
| `blueprint.search` | `searched` | array of strings | always |
| `blueprint.search` | match `type` | string | adds `call_function`, `macro_instance`, `composite`, `node_title`; `variable_get`/`variable_set` move to `nodes` |
| `umg.get_live_widgets` / snapshot | `instances[].geometry`, `instances[].widgets.<name>.geometry` | object | always |
| `umg.snapshot_live_widgets` | `format_version` | number | 2 |
| `editor.wait_ready` | params `timeout_s` | number | alias of `timeout` |

## Non-goals

- No OS-cursor move for `inject_mouse click`/`scroll` or any change to their semantics.
- No gameplay deprojection change beyond what `set_pie_cursor` already does (#274 item 20).
- No geometry of runtime-generated widget children that are not in the instance's `WidgetTree`; the instance readback covers those widgets, and their own named children are read from their tree.
- No change to `diff_live_widgets` pairing/limits, label validation, or the `include_properties` selector.
- No `timeout` rename (the envelope `timeout_s` remains the transport window).

## Acceptance

| Criterion | Proof |
|---|---|
| Hover persists after `inject_mouse move`; cursor position is the requested point; a re-sample keeps hover | `Cortex.Editor.Input.PIE.InjectMouse.MoveHoverPersists`: after the move, `Slate.GetCursorPos()` equals the target, `cursor_moved=true`, a synthetic platform re-sample leaves the PIE viewport widget hovered (the embedded PIE overlay is outside the editor window's Slate hit-test path, so the viewport widget is the observable Slate target) |
| Outside-viewport/absent-cursor fallback is reported, not faked | `Cortex.Editor.Input.PIE.InjectMouse.MoveHoverPersists`: a second move at the editor-window corner (outside the viewport) returns `cursor_moved=false`, keeps `x`/`y`, carries `dispatched`, and leaves the OS cursor at the injected point |
| Call nodes and function graphs match; title fragments match; a 0 names the scopes | `Cortex.Blueprint.Search.CallNodes`: a self function call matches `call_function`; the function entry title matches `node_title`; `searched` lists the enabled scopes and `search_in:["nodes"]` narrows it |
| Variable nodes still match by member name under default and `nodes`; `pins` no longer matches them | updated `Cortex.Blueprint.Search.VariableNodes` |
| Live/widget geometry is present, nonzero for a viewport widget, mapped to viewport pixels, and flags unbuilt widgets | `Cortex.UMG.LiveWidgets.Geometry`: `slate_built`, sizes > 0, viewport position inside the viewport, unbuilt instance `slate_built=false` |
| Snapshots store geometry and `diff` stays identical for an unchanged readback; format 2 is enforced | updated `Cortex.UMG.LiveWidgets.SnapshotThenDiffIdentical` + malformed-format fixtures |
| `wait_ready` accepts `timeout_s`, rejects both names, router widens the window | `Cortex.Editor.Turnaround.WaitReady.TimeoutAlias` + `test_editor_router_widens_receive_window...` cases |
| Existing behavior unaffected | `Cortex.Editor.Input+`, `Cortex.Blueprint+`, `Cortex.UMG+` suites; live MCP smoke on the connected editor |
