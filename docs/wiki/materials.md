---
domains: material, niagara
---
# Materials and Niagara

## Use it for
Material graphs, instances, parameter collections; Niagara systems and live parameters. A new
graph at once: [spec-material_compose](spec-material_compose.md) and
[spec-material_instance_compose](spec-material_instance_compose.md).

## Materials
```
material_cmd(command="list_parameters", params={"asset_path": "/Game/Materials/MI_Wood"})
material_cmd(command="set_parameter", params={"asset_path": "/Game/Materials/MI_Wood",
    "parameter_name": "Roughness", "value": 0.6})
core_cmd(command="save_asset", params={"asset_path": "/Game/Materials/MI_Wood"})
```

## Niagara
```
niagara_cmd(command="get_system", params={"asset_path": "/Game/FX/NS_Sparks"})
niagara_cmd(command="set_module_input", params={"asset_path": "/Game/FX/NS_Sparks",
    "emitter": "<name>", "module": "<name>", "input": "<name>", "value": 2.0,
    "expected_fingerprint": <from get_system>, "dry_run": true})
niagara_cmd(command="compile", params={"asset_path": "/Game/FX/NS_Sparks", "wait": true})
```
Emitter, module, input and user parameter edits take the `fingerprint` of the last read as
`expected_fingerprint` and default `save` to false. `get_emitter` reads one emitter; `get_compile_state` reports the last compile
result and whether a recompile is requested.

## Traps
- `set_parameter` takes scalar, vector and texture only; a vector is `[R,G,B,A]`.
- `set_collection_parameter` changes the asset default, not a running game value, and is unsaved.
- `material.connect` replaces an existing link on the input without saying so.
- Close an open Material Editor first: it holds its own copy.
- Niagara `module` is matched by name across all stacks, first match wins.
- A failed `add_module` can leave the module behind: fix it with `set_module_input`, do not re-add.
- Run `compile` with `wait: true` after structural edits; `save` is refused with `EDITOR_BUSY`
  while compiling.
- Only local module inputs are writable; stateless emitters are read-only.
- `set_component_var` in the editor world dirties the level.
