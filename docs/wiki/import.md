---
domains: core
---
# Importing files

## Use it for
Meshes and animations (fbx, gltf, glb, obj), images and sounds from disk.

## Example
```
core_cmd(command="import_files", params={"files": ["../Art/T_Brick_N.png"],
    "destination": "/Game/Textures", "texture": {"compression": "TC_Normalmap", "srgb": false}})
core_cmd(command="import_files", params={"files": ["../Art/Hero.fbx"], "destination": "/Game/Hero",
    "fbx": {"mesh_type": "skeletal"}, "save": true})
core_cmd(command="reimport", params={"asset_path": "/Game/Textures/T_Brick_N", "save": true})
```

## Comes back
`import_files`: per file `ok`, `warnings`, `errors` and `assets` (`asset_path`, `class`, `existed`,
`saved`, and facts such as `width`, `triangles` or `duration`). `reimport`: those facts for one asset.

## Traps
- A wrong file, name or option refuses the whole call. An importer failure does not: read `failed`.
- Animation only: `"fbx": {"mesh_type": "animation", "skeleton": "/Game/Hero/SK_Hero_Skeleton"}`.
- `reimport` needs the source file where it was imported from; `import_files` with
  `replace_existing` takes a new one.
- Neither can be undone, and `batch_query` takes only their `dry_run`. In `run_steps`, raise
  `timeout_seconds` for large files.
