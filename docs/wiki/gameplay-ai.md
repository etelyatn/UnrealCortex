---
domains: statetree, ai, nav
---
# StateTree, Behavior Tree, EQS and navigation

## Use it for
Inspect and author gameplay AI assets; ask the navmesh. A whole StateTree at once:
[spec-statetree_compose](spec-statetree_compose.md).

## Example
```
statetree_cmd(command="dump_tree", params={"asset_path": "/Game/AI/ST_Guard"})
statetree_cmd(command="check_structure", params={"asset_path": "/Game/AI/ST_Guard"})
ai_cmd(command="get_tree", params={"asset_path": "/Game/AI/BT_Guard", "include_properties": false})
ai_cmd(command="add_key", params={"asset_path": "/Game/AI/BB_Guard", "name": "Target",
    "key_type": "Object", "dry_run": true})
nav_cmd(command="get_info")
nav_cmd(command="find_path", params={"start": [0,0,0], "end": [1000,0,0]})
```

## StateTree traps
- `validate_asset` is not a read: engine cleanup can delete stored bindings and transitions. Use
  `check_structure` to inspect.
- `compile: true` on a state or transition edit keeps the edit when compile fails; node edits roll
  back.

## Behavior Tree and EQS traps
- Writes need `expected_fingerprint` from a read or a `dry_run`, and return the next one; `save`
  defaults to false. `get_blackboard` lists own and inherited keys.
- `parent` is a node id or `"root"`. Children run in index order; in SimpleParallel index 0 is the
  main task, 1 the background branch.
- `class` takes a name (`BTTask_MoveTo`), `/Script/` path or Blueprint path. A key selector takes
  the key name; a value-or-key property takes a literal or `{"Key": name}`.
- `remove_key` and a breaking `update_key` refuse with `HAS_REFERENCES` unless `force`; uses in
  Blueprint graphs or C++ are not detected. `save` is refused while key references are broken.
- A tree without node ids (`has_graph` false) must be saved in its editor before writes.
- EQS: `get_query` lists options with node ids; `add_option`, `remove_option`, `add_test`,
  `remove_test` and `set_query_node_properties` edit them. An option id addresses its generator,
  and a context property takes a class name or path.
- EQS provider values take a literal or `{"DefaultValue", "DataBinding": {"_class":
  "AIDataProvider_QueryParams", "properties": {"ParamName": name}}}`.

## Navigation
Read only. Points are `[x,y,z]`; `world` is `auto`, `editor` or `pie`. Call `get_info` first:
`bounds: null` means no navmesh yet. A negative answer is a normal reply with a `reason`, not an
error: `no_nav_data`, `no_navmesh_at_point`, `partial_path`, `search_limit_reached`,
`path_not_found`, `sampling_failed`. `find_path` returns up to 512 points (`path_truncated`).
`test_reachable` with `radius` accepts a partial path ending that close (`within_radius`).
`random_point` samples reachable points, or any navigable one with `navigable_radius: true`.
`agent` takes a name from the `supported_agents` of `get_info`.
