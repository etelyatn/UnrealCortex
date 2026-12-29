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
Read the screen: `umg.get_live_tree {compact: true}`; a subtree: `{depth: 4, max_nodes: 100}`.

## Comes back
`find_live` returns matches with a `ref`, and `text` for text widgets. `act` returns what it did, or `refused: true` with the
reason: called alone it still counts as success, so read the field.

## Traps
- A ref stays valid until its widget is destroyed, then answers `WIDGET_REF_STALE`: find again.
- Without `actor`, `find_live`, `get_live_tree` and the widget waits see only the viewport. For
  world space UI (`WidgetComponent`) pass `actor` (and `component`) to the first two: no `ref`, click
  by `widget_name` with `qa.interact_widget`.
- `get_live_tree` lists a widget switcher's hidden pages; `compact`, `visible_only` and `widget_visible` skip them.
- `run_steps` cannot take `matches[0].ref` from an earlier step: find first, then pass the ref.
- To click by coordinates use `editor.inject_mouse {action: "click", x, y, space: "viewport",
  target: "pie_window"}`: `viewport` makes x/y the full-size pixels of `capture_screenshot` (the default is
  screen coordinates; from the shown image: x / `inline_scale` + `region.x`, same for y) and `pie_window` hovers before pressing. The reply names the widget that
  handled it.
- To drag, or to hold longer than `click`'s `hold_ms` allows: `editor.inject_mouse` `press`,
  then `move`, then `release` (without x/y it lets go where the pointer is).

## Cost
The full `get_live_tree` is very large; prefer `compact`. Else narrow with `depth` and `max_nodes`, or write it to a file with
`out_path`.
