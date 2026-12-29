---
domains: umg
---
# Live UI

## Use it for
Read and drive widgets while PIE runs. Replaces guessing screen coordinates.

## Example
```
umg_cmd(command="find_live", params={"text": "Start", "visible_only": true})
umg_cmd(command="act", params={"ref": "<ref from find_live>", "action": "click"})
qa_cmd(command="wait_for", params={"type": "widget_visible", "name": "<widget>", "timeout": 5})
```
Read a subtree: `umg.get_live_tree {depth: 4, max_nodes: 100}`.

## Comes back
`find_live` returns matches with a `ref`. `act` returns what it did, or `refused: true` with the
reason: it still counts as success, so read the field.

## Traps
- A ref stays valid until its widget is destroyed, then answers `WIDGET_REF_STALE`: find again.
- `find_live`, `get_live_tree` and the widget waits see only widgets added to the viewport. World
  space UI (`WidgetComponent`) is invisible to them: read it with `umg.get_live_widgets` (by class)
  and click it with `qa.interact_widget`.
- `run_steps` cannot take `matches[0].ref` from an earlier step: find first, then pass the ref.
- To click by coordinates use `editor.inject_mouse {action: "click", x, y, space: "viewport",
  target: "pie_window"}`: `viewport` makes x/y the pixels of `capture_screenshot` (the default is
  screen coordinates) and `pie_window` hovers before pressing. The reply names the widget that
  handled it.
- To drag, or to hold longer than `click`'s `hold_ms` allows: `inject_mouse` with `action`
  `press`, then `move`, then `release` (without x/y it lets go where the pointer is). The button
  stays down until `release`, the end of PIE, or the close of the connection that pressed it.

## Cost
`get_live_tree` can be very large. Narrow with `depth` and `max_nodes`, or write it to a file with
`out_path`.
