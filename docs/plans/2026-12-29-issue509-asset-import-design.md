# Import and reimport asset files (issue #509)

## Problem

Cortex has no command to import asset files. Agents write an `unreal.AssetImportTask` in
`run_python` each time and check the result by hand.

## Commands

Both live in CortexCore beside `save_asset` and `delete_asset`.

`core.import_files`

| Param | Meaning |
|---|---|
| `files` | Source files: absolute, or relative to the project directory |
| `destination` | Writable content folder |
| `asset_name` | Name of the asset; only with one file |
| `replace_existing` | Default false |
| `dry_run` | Report the plan, change nothing |
| `save` | Default false |
| `texture` | `compression`, `srgb`, `lod_group`; applied to textures imported from image files |
| `fbx` | `mesh_type` (`static`, `skeletal`, `animation`), `skeleton`, `import_materials`, `import_textures`, `import_animations`, `combine_meshes` |

`core.reimport`: `asset_path`, `dry_run`, `save`.

## Behaviour

- Extensions are a fixed list of mesh, image and sound formats. Other factories (CSV, JSON, T3D)
  can open dialogs and are refused.
- Every predictable refusal happens before the first import: missing file, unknown extension,
  destination not writable, asset already there without `replace_existing`, two files with one
  asset name, bad option, unused option block, and an FBX option the chosen `mesh_type` would
  ignore.
- The import itself runs one file at a time through `UAssetImportTask` (`bAutomated`, no save), so
  Interchange and the legacy factories both work. FBX options are passed as `UFbxImportUI`, which
  Interchange converts to its pipelines.
- A file that produces no asset is reported in its entry with the importer's messages. When no file
  produces an asset the command fails with `IMPORT_FAILED`.
- Messages are the importer's results plus the warnings and errors logged while it ran. A logged
  line that repeats a result is dropped, and so is the call stack of an engine ensure.
- Without `replace_existing`, the existence check covers the asset named after each file. An existing
  material or texture of the same name that a mesh refers to is reused and left unchanged.
- `core.reimport` uses `FReimportManager`. It refuses before calling it when the asset has no import
  source or a source file is missing, because the manager would open a file dialog.
- Neither command is undoable. Both are refused inside `batch_query` (except `dry_run`), and the MCP
  server sends them once with a long receive window.

## Reply facts

Textures: `width`, `height`. Static and skeletal meshes: `triangles`, `vertices`, `bounds_size`
(skeletal also `bones`). Sounds: `duration`, `channels`, `sample_rate`. Animations: `duration`,
`frames`.

## Out of scope

Sound options, scene import, pipeline selection, import to a new source file on reimport.
