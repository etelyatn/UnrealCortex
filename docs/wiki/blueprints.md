---
domains: blueprint, graph
---
# Blueprints and graphs

## Use it for
Read and edit Blueprint structure and graphs. Whole new Blueprints:
[spec-blueprint_compose](spec-blueprint_compose.md).

## Example
```
blueprint_cmd(command="get_info", params={"asset_path": "/Game/BP_Door", "compact": true})
graph_cmd(command="search_nodes", params={"asset_path": "/Game/BP_Door", "query": "Open"})
graph_cmd(command="get_subgraph", params={"asset_path": "/Game/BP_Door", "graph_name": "EventGraph"})
graph_cmd(command="describe_node", params={"node_class": "CallFunction",
    "params": {"function_name": "KismetSystemLibrary.PrintString"}})
graph_cmd(command="add_node", params={"asset_path": "/Game/BP_Door", "node_class": "CallFunction",
    "params": {"function_name": "KismetSystemLibrary.PrintString"}})
graph_cmd(command="connect", params={"asset_path": "/Game/BP_Door", "source_node": "<id>",
    "source_pin": "then", "target_node": "<id>", "target_pin": "execute"})
blueprint_cmd(command="compile", params={"asset_path": "/Game/BP_Door"})
blueprint_cmd(command="save", params={"asset_path": "/Game/BP_Door"})
```
Guarded multi-node edits: `graph.get_authoring_context`, then `graph.apply_patch` with `dry_run`.

## Traps
- Sequence output pins are `then_0`, `then_1`.
- ForEach is a macro: `add_node` `MacroInstance` with `params.macro_path`
  `/Engine/EditorBlueprintResources/StandardMacros.StandardMacros:ForEachLoop`.
- Variable types: bool, int, float, double, string, name, text, vector, rotator, FLinearColor,
  dispatcher, a struct name, or a loaded class name. No arrays, maps, sets or enums.
- No command makes a variable Instance Editable; `is_exposed` does nothing.
- `blueprint.create` finds a Blueprint parent only when loaded: call `get_info` on it first.
- `delete {force: true}` skips the reference check.
- `delete_orphaned_nodes` needs `graph_name` and works on event graphs only.
- `set_component_defaults` can succeed with `partial_failure`; then nothing is saved.
- Level Blueprint: `__level_bp__:/Game/<map path>`; save with `level.save_level` with that map open.
- Compact graph reads drop unlinked hidden pins without defaults; `compact: false` shows all.
- What saves at once: [saving](saving.md).

## Batches
`core.batch_query` keeps going and reports success despite failed steps: set `stop_on_error` and
check `results`. `$steps[N].data.field` works only as a whole string. `rollback_on_error` covers
`graph.add_node` and `graph.connect` only. Waits and input go in `core.run_steps`.

## Cost
`get_subgraph` and `export_text` of large graphs are big: pass `node_ids` or `out_path`.
