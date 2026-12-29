---
domains: umg, mvvm
---
# Widget Blueprints and MVVM

## Use it for
Designer widget trees, styling, animations and viewmodel bindings. Running widgets:
[live-ui](live-ui.md). A whole screen at once: [spec-widget_compose](spec-widget_compose.md).

## Example
```
umg_cmd(command="get_tree", params={"asset_path": "/Game/UI/WBP_Menu", "names_only": true})
umg_cmd(command="add_widget", params={"asset_path": "/Game/UI/WBP_Menu",
    "widget_class": "TextBlock", "name": "Title", "parent_name": "Root"})
umg_cmd(command="set_text", params={"asset_path": "/Game/UI/WBP_Menu",
    "widget_name": "Title", "text": "Menu"})
blueprint_cmd(command="compile", params={"asset_path": "/Game/UI/WBP_Menu"})
blueprint_cmd(command="save", params={"asset_path": "/Game/UI/WBP_Menu"})
```
Viewmodels: `mvvm.create_viewmodel`, `add_property` (field notify by default), `attach`
(`creation_type: "create_instance"` makes the widget own one), then `bind_property`,
`bind_event`, `add_condition` or `add_list_extension`; check with `list_bindings`.

## Traps
- `umg.*` edits neither compile nor save. `mvvm.*` edits compile unless `compile: false`.
  `create_viewmodel` and `widget_compose` also save.
- To reference a designer widget from a graph, call `set_widget_variable` first.
- New animations are empty: add content with `ensure_animation_binding` and
  `set_animation_property_track` (float and color tracks, linear or constant keys).
- `set_padding` on a Border sets content padding; `target: "slot"` sets slot padding.
- A Designer binding still wins over a value written with `set_property`; check with
  `include_property_bindings`.
- `rename_widget` takes the `fingerprint` from `get_tree`.
- A binding between different types is refused with `CONVERSION_REQUIRED` and candidate functions:
  pass `conversion` as `ClassName:FunctionName`. `repair` reports orphaned bindings and keeps them.

## Cost
`get_tree` of a large screen is big: `names_only`, `depth`, `max_nodes` or `out_path`.
