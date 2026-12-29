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
- `blueprint.create`, `blueprint.add_scs_component`, `blueprint.rename_scs_component` (with its
  dependents), `blueprint.remove_scs_component`, `blueprint_compose` (create mode) and
  `widget_compose`.
- `data.create_datatable`, `data.create_string_table`, `data.create_data_asset`,
  `data.create_user_struct`, `data.create_user_enum` and gameplay tag edits.
- `material.create_material`, `material.create_instance`, `material.create_collection`,
  `material.create_material_function`. `material_compose` therefore writes the new asset; it saves
  the graph only when `instances` is given.
- `level.create_level` and `level.duplicate_level`. `create_level` with `open: true` first saves
  every dirty package.
- These save unless `save: false`: `sequencer.create`, `niagara.create_system`,
  `metasound.create_source`, `metasound.create_patch`, `mvvm.create_viewmodel`,
  `data.update_user_struct`, `data.update_user_enum`, `blueprint.cleanup_migration`,
  `level_compose`, `statetree_compose`.
- `graph.set_pin_value` with `text` saves the whole package, earlier unsaved edits included.

## What stays in memory until you save
- Graph node and pin edits, variables, functions, timelines: `blueprint.save`.
- `umg.*` edits: `blueprint.compile`, then `blueprint.save`.
- Data rows, imports, data asset and curve edits, material graph and parameter edits:
  `core.save_asset`.
- `object.set` never saves.
- Any other optional `save` defaults to false. `blueprint.remove_graph` and
  `data.verify_type_replacement` require it.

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
