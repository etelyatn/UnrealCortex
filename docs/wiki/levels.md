---
domains: level
---
# Actors and levels

## Use it for
Spawn, move, configure and organise actors; sublevels. Two or more spawns or three or more edits:
[spec-level_compose](spec-level_compose.md).

## Example
```
level_cmd(command="find_actors", params={"pattern": "Lamp*"})
level_cmd(command="spawn_actor", params={"class_name": "PointLight",
    "location": [0, 0, 300], "label": "LampA", "folder": "Lighting"})
level_cmd(command="set_actor_property", params={"actor": "LampA",
    "property": "PointLightComponent.Intensity", "value": 5000})
level_cmd(command="save_all")
```

## Traps
- `actor` takes a label, internal name or path.
- During PIE, `level.*` still edits the editor world unless `world: "pie"`.
- `level_compose` spawn ignores `level`; for a sublevel use `level.spawn_actor` with `level`.
- `level_compose` saves even after failed steps and fails on an untitled map: pass `save: false`.
- In `level_compose` modify, rename in a separate operation.
- `list_actors` region: `{"type":"box","center":[x,y,z],"extent":[x,y,z]}` or
  `{"type":"sphere","center":[x,y,z],"radius":r}`.
- Saving: [saving](saving.md).

## Cost
`list_actors` on a big map: filter by `class`, `tags`, `folder` or `region`, and page with `limit`.
