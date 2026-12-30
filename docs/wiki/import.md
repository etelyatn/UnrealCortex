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
object_cmd(command="set", params={"object_path": "/Game/UI/T_Icon.T_Icon",
    "property_path": "MipGenSettings", "value": "TMGS_NoMipmaps"})
```
`texture` has no mip option: turn mips off for UI art with the last call, then save.

## Comes back
`import_files`: per file `ok`, `warnings`, `errors` and `assets` (`asset_path`, `class`, `existed`,
`saved`, and facts such as `width`, `triangles` or `duration`). `reimport`: those facts for one asset.

## Traps
- A wrong file, name or option refuses the whole call. An importer failure does not: read `failed`.
- Animation only: `"fbx": {"mesh_type": "animation", "skeleton": "/Game/Hero/SK_Hero_Skeleton"}`.
- `reimport` needs the source file where it was imported from; `import_files` with
  `replace_existing` takes a new one.
- Both keep texture and static mesh settings, but an FBX file's materials take their mesh slots back.
  `reimport` also keeps a sound's settings; `replace_existing` resets them (attenuation, looping,
  volume, sound class).
- Neither can be undone, and `batch_query` takes only their `dry_run`. In `run_steps`, raise
  `timeout_seconds` for large files.
