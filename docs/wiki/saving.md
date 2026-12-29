---
domains: core
---
# Saving and unsaved work

## Use it for
Before a restart or shutdown, after any edit, and when a change did not reach disk.

## Example
```
core_cmd(command="list_dirty_packages")
core_cmd(command="save_asset", params={"asset_path": "/Game/Data/DT_Items"})
level_cmd(command="save_all")
```

## Comes back
`save_asset` answers `saved` and `was_dirty`. A clean package answers `saved: true` without writing.

## What writes to disk at once
- `blueprint.create`, `add_scs_component`, `rename_scs_component` (and its dependents),
  `remove_scs_component`.
- `graph.set_pin_value` with `text` saves the whole package, earlier unsaved edits included.
- `data.create_datatable`, `create_string_table`, `create_data_asset`.
- `blueprint_compose` (create mode).

## What stays in memory until you save
- Graph node and pin edits, variables, functions, timelines: `blueprint.save`.
- All `umg.*` edits: `blueprint.compile`, then `blueprint.save`.
- Data rows, imports, data asset and curve edits: `core.save_asset`.
- `set_translation`, `update_string_table` save only with `save: true`.
- `material_compose` and material parameter edits: `core.save_asset`.
- `object.set` never saves.
- Niagara, MetaSound, animation, StateTree and Behavior Tree writes default to `save: false`.

## Traps
- `level.save_level` saves the persistent level only. Sublevel actors need `level.save_all`.
- `level.save_all` answers success even when saving failed: check `saved`, then list dirty packages.
- `level.open_level` with `save_current: true` saves every dirty package, unchecked.
- After a `run_python` edit that did not call `modify()`, pass `force: true` to `save_asset`.
- Save a map with `save_asset` or `level.save_level`, not `close_asset {save: true}`.

## What discards work
`core.shutdown` and `editor_restart` refuse with `UNSAVED_CHANGES`; `force: true` discards.
`core.reload_asset` drops unsaved changes of that asset. `delete_material`, `delete_instance` and
`delete_data_asset` do not check referencers: use `core.delete_asset`, which does.
