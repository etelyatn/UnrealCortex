# Issue 430: map actor and component object paths are not discoverable from the level domain — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/430
Owner: UnrealCortex — `CortexLevel` (paths) and `CortexCore` (object command descriptions)
Related docs: `cortex-toolkit/resources/mcp-tool-reference.md`, `cortex-toolkit/resources/level-design.md`,
`docs/systems/cortex-level.md`

## Problem

`object.describe` / `object.get` / `object.set` resolve any loaded map actor or component by its
full engine path (`/Game/Map.Map:PersistentLevel.Actor.Component`), but no level reply returns that
path and the `object_path` parameter description shows no concrete actor or CDO example. A caller
that lists an actor by label and passes the label or name to `object.*` gets `OBJECT_NOT_FOUND`.

Source evidence:

- `FCortexLevelUtils::SerializeActorSummary` (`list_actors`, `find_actors`, `select_actors`,
  `get_selection`) and `SerializeActorDetails` (`get_actor`, `set_transform`) emit `name`, `label`,
  `class`, and per-component `name`/`class`, never `object_path`.
- `FCortexLevelUtils::AppendComponentSummary` (`find_actors` with components),
  `SerializeComponent` (`list_components`) and the `spawn_actor` reply have the same gap.
- `CortexObjectCommandHandler.cpp` describes `object_path` only as "an asset path, an object path,
  an actor/component path, or a native/Blueprint CDO path".

## Decision

Add `object_path` = `UObject::GetPathName()` to the level replies named by the request and the
component replies returned alongside them:

| Reply | Field |
|---|---|
| `level.list_actors`, `level.find_actors`, `level.select_actors`, `level.get_selection` | actor `object_path` (shared `SerializeActorSummary`) |
| `level.find_actors` with `include_components` | component `object_path` (shared `AppendComponentSummary`) |
| `level.get_actor`, `level.set_transform` | actor `object_path` and component `object_path` in `components[]` (shared `SerializeActorDetails`) |
| `level.list_components` | component `object_path` in `components[]` |
| `level.spawn_actor` | actor `object_path` |

`GetPathName()` is the same string `FCortexLevelUtils::FindActorByLabelOrPath` already matches
exactly as a path identifier, and the object resolver's `FindObject` lookup accepts it for loaded
actors and components. No new resolution machinery is added.

Replace the shared `object_path` parameter description on `object.describe`, `object.get` and
`object.set` with concrete examples:

- actor: `/Game/Maps/Demo.Demo:PersistentLevel.PointLight_0`
- component: `/Game/Maps/Demo.Demo:PersistentLevel.PointLight_0.LightComponent0`
- asset: `/Game/Data/DA_Balance.DA_Balance`
- CDO: `/Game/Blueprints/BP_Lift.Default__BP_Lift_C`

and note that `level.*` `object_path` fields are valid inputs.

## Non-goals

- No `{actor, component}` parameters on `object.*`. The acceptance allows the returned
  `object_path` route; adding editor-world actor lookup to `CortexCore` would couple the foundation
  module to `CortexLevel` / editor world resolution for no additional acceptance coverage.
- No `object_path` on mutation replies that do not return a full actor/component identity
  (`duplicate_actor`, `rename_actor`, `add_component`, `get_bounds` entries) or on deleted actors.
- No change to property path grammar, object-path normalization, or property write semantics.

## Compatibility

Additive response fields only; existing fields, error codes and parameters are unchanged.
No game or domain-to-domain dependency is added.
