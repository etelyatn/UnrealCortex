---
domains: reflect
---
# Code and asset analysis

## Use it for
Class hierarchy, overrides, usages, referencers, and the risk of a breaking change.

## Example
```
reflect_cmd(command="class_detail", params={"class_name": "AActor", "detail": "summary"})
reflect_cmd(command="find_usages", params={"symbol": "Health", "class_name": "/Game/BP_Hero"})
reflect_cmd(command="get_referencers", params={"asset_path": "/Game/BP_Door"})
impact_analysis(change_type="removed_function", target_class="/Game/BP_Hero", symbol="Heal")
```

## Impact analysis
`change_type`: `removed_function`, `removed_class`, `changed_property`, `removed_interface`,
`changed_hierarchy`. `target_class` takes a native class name, or the package, object or generated
class path of a Blueprint. `deep_scan=true` loads unloaded Blueprints; `path_filter` scopes it.
The reply groups affected Blueprints by risk and lists `not_scanned` when coverage is partial.

## Traps
- Name a Blueprint by its path: the bare asset name answers `CLASS_NOT_FOUND`.
- `class_detail` with `detail: "full"` is refused as too large on big classes such as `AActor`.
- Only loaded Blueprints are searched, up to `max_blueprints`: an empty result is not proof of no
  use. Check `not_scanned`.
- For plain asset dependencies `get_referencers` is enough.
