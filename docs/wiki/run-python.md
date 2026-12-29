---
domains: editor
---
# When run_python is still needed

## Use it for
Only what no command does. It runs trusted editor Python and can change anything.

## Example
```
editor_cmd(command="run_python", params={"code": "import unreal\nprint(unreal.EditorAssetLibrary.duplicate_asset('/Game/A', '/Game/B'))"})
core_cmd(command="save_asset", params={"asset_path": "/Game/B", "force": true})
```

## Comes back
`output` holds what was printed. `result` carries no expression value: `print()` what you need.

## Recipes
`create_asset` returns `None` when the asset already exists.

- Duplicate or rename an asset that is not a Blueprint: `unreal.EditorAssetLibrary.duplicate_asset`
  or `rename_asset`, then `core.fixup_redirectors` on the old folder.
- New curve: `unreal.AssetToolsHelpers.get_asset_tools().create_asset(name, folder,
  unreal.CurveFloat, unreal.CurveFloatFactory())`, then `data.set_curve_keys`.
- Montage from a sequence: `unreal.AnimMontageFactory()` with `source_animation` and
  `target_skeleton` set, then `create_asset(name, folder, unreal.AnimMontage, factory)`.
- Import a file from disk: `unreal.AssetImportTask()` with `filename`, `destination_path`,
  `automated=True`, then `import_asset_tasks([task])`.
- Remove Sequencer content: `seq.get_bindings()[i].remove()`, `track.remove_section(section)`,
  `seq.remove_track(track)`; then `sequencer.get` again.

## Instead of
Properties: `object.describe/get/set`. Game objects: `object.find`, `object.call`
([playtest](playtest.md)). Running widgets: [live-ui](live-ui.md). Waiting:
`qa.wait_for`. Console: `editor.execute_console_command`. Screenshots:
`editor.capture_screenshot`. Input: `editor.inject_input_sequence`.
