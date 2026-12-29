---
domains: customizable_object
---
# Mutable customizable objects

## Use it for
Instance parameters, update, bake, and guarded graph authoring.

## Example
```
customizable_object_cmd(command="list_parameters", params={"asset_path": "/Game/CO/CO_Hero"})
customizable_object_cmd(command="set_parameter", params={"instance": "/Game/CO/COI_Hero",
    "name": "Outfit", "value": "Formal"})
customizable_object_cmd(command="update_instance", params={"instance": "/Game/CO/COI_Hero"})
customizable_object_cmd(command="get_job", params={"job_id": "<id>"})
```
From nothing: `create_object`, `list_node_types`, `add_node` by `node_type`, `link`, `compile`,
`create_instance`.

## Comes back
`compile`, `update_instance` and `bake` return a `job_id`; poll `get_job`. Pass `field` to page
`diagnostics`, `saved_packages`, `applied`, `ignored` or `components`.

## Traps
- `get_graph` gives the `fingerprint` that `add_node`, `link`, `set_node_props`, `remove_node` and
  `move_node` require as `expected_fingerprint`; `save` defaults to false.
- `set_parameter` writes bool, enum, float, color, asset, transform, projector and
  instanced struct values. `set_instance_state` picks a compiled state.
- `bake` needs `save: true` unless `dry_run: true`.
- `set_parameter` refuses invalid options; the next `update_instance` lists them in `ignored`.
