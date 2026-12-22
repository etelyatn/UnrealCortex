# Issue 441: navigation queries (`nav` domain) — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/441
Owner: UnrealCortex — new `CortexNavigation` editor module (`nav.*`), Python MCP `nav_cmd` router,
Cortex Toolkit domain skill, system docs.

Related docs: `docs/systems/cortex-navigation.md`, `docs/systems/INDEX.md`,
`cortex-toolkit/skills/cortex-nav/SKILL.md`

## Accepted scope

Add a read-only `nav` domain that answers the common spatial questions an agent cannot answer today:
is there navmesh here, can this agent reach that point, how long is the path, where is the nearest
navigable point, what navigation data and agents exist.

| Command | Purpose |
|---|---|
| `nav.get_info` | Navigation system presence/build state, supported agents, nav data (bounds, tile count), `ANavMeshBoundsVolume` actors |
| `nav.project_point` | Nearest navigable point to a location (`UNavigationSystemV1::ProjectPointToNavigation`) |
| `nav.find_path` | Synchronous path between two locations (`FindPathSync`, regular mode) |
| `nav.random_point` | Random reachable (default) or random navigable point in a radius |
| `nav.test_reachable` | Boolean reachability + length, convenience over the `find_path` logic |

All five work in the editor world and the active PIE world through `world: "auto" | "editor" | "pie"`.

Acceptance (from the issue):

1. `project_point` near a floor returns a valid point on the navmesh; a point far above the level
   returns `valid: false` with a reason.
2. `find_path` between two reachable PIE actors returns a path whose length matches the expected
   route; an unreachable target returns `reachable: false` or `partial: true` with a reason.
3. `get_info` lists nav data with bounds and the supported agents.
4. Queries work in editor and PIE and never rebuild the navmesh.
5. Read-only commands do not dirty any package.

Non-goals / excluded slices (none of these is part of the issue's proposal):

- Navmesh build/rebuild, nav-bounds volume authoring, nav modifier/area/link authoring.
- `FNavigationPath` handles, async path queries, hierarchical path finding, nav raycasts, path cost
  limits, per-area filter flag overrides. `query_filter` selects a `UNavigationQueryFilter` class only.
- Agent selection by raw radius/height (`FNavAgentProperties`); `agent` is the configured
  `FNavDataConfig.Name`.
- Standalone-game/commandlet worlds: only the editor world and the active PIE world are resolved.

## Module and routing decision

**New module `CortexNavigation`, domain `nav`, core MCP router `nav_cmd`** — not a `level` sub-domain.

- The issue allows either. A new module keeps the `NavigationSystem` engine dependency (and its
  Recast types) out of `CortexLevel`, which is already the largest editor-world module, and matches
  the one-concern-per-domain precedent (`automation`, `metasound`, `niagara`).
- Dependencies: `Core`, `CortexCore` public; `CortexEditor` (shared infrastructure, for
  `FCortexPIEUtils::GetPIEWorld`/`PIENotActiveError`), `Engine`, `CoreUObject`, `Json`, `UnrealEd`,
  `NavigationSystem` private. No domain-to-domain edge.
- `nav` joins `CORE_DOMAINS` (always exposed when the editor registers it) — it has no optional
  runtime prerequisite, only an engine module that ships with the editor.
- No new composite tool and no one-shot boundary: every command is a pure read, so the generic router
  path and `batch_query` already fit.

## Reuse inventory

- World resolution: `FCortexPIEUtils` (PIE world + `PIE_NOT_ACTIVE`). The editor world comes from
  `GEditor->GetEditorWorldContext().World()`; `CortexLevel`'s `ResolveWorld` is private to that module
  and only supports `editor`/`pie`, so nav adds a small `auto`-capable resolver instead of coupling to it.
- Vector params use the existing `[x, y, z]` array convention of `level.*`.
- Errors use existing `CortexErrorCodes` (`INVALID_FIELD`, `INVALID_VALUE`, `EDITOR_NOT_READY`,
  `PIE_NOT_ACTIVE`); no new codes. Coordinates in replies are rounded to 0.001 to bound payload size.

**Plan review:** revised after an independent source review (tile count semantics, build-lock based
`is_building`, sampler retry/radius, strict agent lookup, positive-only extents, search-limit reason,
fixture sequence, mutation-test baseline).

## Command contract

Common params (all commands): `world` (`auto` default, `editor`, `pie`), `agent` (optional
`FNavDataConfig.Name`; default = the navigation system's default nav data), and for filtered queries
`query_filter` (optional `UNavigationQueryFilter` class: short native class name, `/Script/...` path or
Blueprint generated-class path; default none = engine default filter). Strict params: unknown fields
are refused by the router; required fields are enforced.

Every query response carries `world` (the resolved `editor`/`pie`), and `is_building`.

### Result vs error policy

A *question with a negative answer* is a successful reply with `valid:false` / `reachable:false` and a
short machine `reason`; an *invalid call* is an error:

| Situation | Result |
|---|---|
| World has no `UNavigationSystemV1`, or no nav data for the requested/default agent | success, `valid/reachable:false`, `reason: "no_nav_data"` |
| Point cannot be projected within the extent | success, `valid:false`, `reason: "no_navmesh_at_point"` |
| Path exists only partially (`find_path`) | success, `reachable:false`, `partial:true`, `reason: "partial_path"`, points of the partial path |
| Partial because the A* node budget ran out (`Path->DidSearchReachedLimit()`) | success, `reachable:false`, `partial:true`, `reason: "search_limit_reached"` (not evidence of disconnection) |
| No path and not partial | success, `reachable:false`, `reason: "path_not_found"` |
| Navmesh still building | normal reply computed from the data available now, plus `is_building:true` |
| Malformed/missing vector, non-finite number, `extent` component <= 0, `radius` <= 0 (`random_point`) or < 0 (`test_reachable`), non-boolean `navigable_radius`, unknown `world` value | error `INVALID_FIELD`/`INVALID_VALUE` |
| `agent` not among the navigation system's valid supported agents (`FNavDataConfig::IsValid()`) | error `INVALID_VALUE` listing the supported names; in a world with no nav system the name cannot be validated and the reply is `no_nav_data` |
| `query_filter` unresolved or not a `UNavigationQueryFilter` subclass | error `INVALID_VALUE` (nav data is queried through `UNavigationQueryFilter::GetQueryFilter(NavData, FilterClass)`) |
| `world: "pie"` with no active PIE | error `PIE_NOT_ACTIVE`; `world: "auto"` falls back to the editor world |
| Editor world unavailable | error `EDITOR_NOT_READY` |

### `nav.get_info {world?}`

```
{world, navigation_system_present, is_building,
 default_agent,                                   // name of the default nav data's agent, null if none
 supported_agents: [{name, radius, height, step_height, can_fly, default_query_extent:[x,y,z], nav_data_class}],
 nav_data: [{name, class, agent, is_default, bounds:{min:[...],max:[...]}|null, tile_count?, is_pie}],
 build_locked, needs_rebuild,                      // IsNavigationBuildingLocked(), IsNavigationDirty()
 bounds_volumes: [{actor, label, bounds:{min,max}, supported_agents:[names]}],
 bounds_volume_count, bounds_volumes_truncated}
```

`tile_count` is the number of **populated** tiles, present only for Recast nav data: it counts
`ARecastNavMesh::GetAllNavMeshTiles()` refs for which `GetNavMeshTileXY` succeeds.
`GetNavMeshTilesCount()` is the tile-pool capacity (`dtNavMesh::getMaxTiles`) and `GetNumActiveTiles()` is
generator-only (0 for static PIE navmesh), so neither says whether the navmesh covers an area.
Agents are listed only when `FNavDataConfig::IsValid()` (agents masked out by `SupportedAgentsMask` keep their
name but are invalidated). `nav_data[].agent` is the nav data's `FNavDataConfig.Name`.
`bounds` is the nav data's own bounds (`GetBounds`) and is `null` while the box is invalid (nothing
generated yet) — that is how an agent detects "volume exists but navmesh not built". `bounds_volumes`
lists up to 100 `ANavMeshBoundsVolume` actors of the resolved world with their world-space bounds so a
volume's coverage can be compared with the generated navmesh bounds.

### `nav.project_point {point, extent?, agent?, query_filter?, world?}`

`extent` defaults to the nav data's `DefaultQueryExtent`. Reply:
`{valid, point?, distance?, extent, agent, reason?, is_building, world}` — `point` is the projected
navigable location, `distance` the Euclidean distance from the requested point.

### `nav.find_path {start, end, agent?, query_filter?, extent?, world?}`

Nav data is selected by agent name only (`GetNavDataForAgentName`, or the default nav data when `agent` is
omitted) — never by `GetNavDataForProps`, which silently falls back to the main nav data.
Start and end are first projected onto the navmesh with `extent` (same semantics as `project_point`);
a failed projection returns `reachable:false, reason:"no_navmesh_at_point", failed_point:"start"|"end"`.
The path query then runs from the projected points with partial paths allowed. Reply:
`{reachable, partial, reason?, path:[[x,y,z]...], path_length, point_count, path_truncated, start_projected, end_projected, agent, is_building, world}`.
`reachable` is true only for a complete path. `path` is capped at 512 points (`path_truncated` set;
`point_count` and `path_length` always describe the full path).

### `nav.random_point {origin, radius, navigable_radius?, agent?, query_filter?, world?}`

`radius` must be > 0 and is a horizontal (XY) distance from the *projected* origin. `navigable_radius`
(boolean, default false; the issue lists it without a type, this is the recorded interpretation) selects the
sampler: false = `GetRandomReachablePointInRadius` (connected to `origin`); true =
`GetRandomPointInNavigableRadius` (any navigable location in the radius). The origin is projected first;
failure gives `reason:"no_navmesh_at_point"`. Each sampler is retried up to 16 times and a sample is accepted
only when its XY distance to the projected origin is <= `radius` (the engine samplers try few polygons and the
navigable one can return a point on another floor). When the reachable sampler is exhausted (small radius on open
floor), up to 16 navigable samples are tried and the first one joined to the origin by a complete path is returned;
exhausting everything gives `reason:"sampling_failed"`. `radius` and every `extent` component are capped at
100000 cm (the engine scans every tile coordinate in the query box).
Projection starts at the agent's default extent and grows 4x per retry up to the requested extent: the engine keeps
only 128 candidate polygons per query and a large box silently overflows into a far snap.
Reply `{valid, point?, reason?, is_building, world, agent}`. The result is random by definition and is
not seeded by Cortex.

### `nav.test_reachable {from, to, radius?, agent?, query_filter?, extent?, world?}`

Same pipeline as `find_path` without returning geometry. `radius` (default 0) is an acceptance
radius: a *partial* path counts as reachable when its last point is within `radius` (3D) of the projected
`to`; the reply is then `reachable:true, partial:true, reason:"within_radius"`. A `to` that cannot be
projected is `no_navmesh_at_point` regardless of `radius`. Reply `{reachable, path_length, partial, reason?, ...}`.

## Read-only and never-rebuild guarantees

- No `FScopedTransaction`, no `MarkPackageDirty`, no property writes, no `Build`, no dirty-area
  registration, no console command. The only mutable engine state touched is the navigation filter cache
  (`ANavigationData::StoreQueryFilter`, an in-memory map) when `query_filter` is used.
- Nav data is looked up with `UNavigationSystemV1::GetDefaultNavDataInstance(DontCreate)` and by walking
  `NavDataSet`; the code never calls the creating overloads, so a world with a nav system but no nav data
  stays that way (`no_nav_data`).
- `is_building` is `NavSys->HasDirtyAreasQueued() || NavSys->IsNavigationBuildInProgress()`. The static
  `IsNavigationBeingBuilt` is not used: it reports false whenever any build lock is set (auto-update off,
  async-load lock, editor world during PIE), exactly when the navmesh is stale. `get_info` additionally reports
  `build_locked` and `needs_rebuild`. Queries still run against the tiles currently present.
- A PIE client world has no navigation system unless client-side navigation is enabled; it answers
  `navigation_system_present:false` / `no_nav_data`. `world:"pie"` is `GEditor->PlayWorld` only.

## Verification plan

Native automation (`Cortex.Navigation.*`), using a transient editor-type world with a nav system, a static
floor, wall and island, a `ANavMeshBoundsVolume` (with a cube brush) and a synchronously built Recast navmesh
(the test builds; the command never does):

- `project_point` on the floor is valid and snaps to the navmesh; a point far above is
  `no_navmesh_at_point`.
- `find_path` around an obstacle returns a path longer than the straight line and ≈ the expected detour;
  to a disconnected navigable island returns `reachable:false, partial:true, reason:"partial_path"`;
  start/end off-mesh return `no_navmesh_at_point`; `test_reachable` with `radius` accepts the partial path.
- A world with a nav system but no nav data returns `no_nav_data` and spawns no nav data; a world without a nav
  system returns `no_nav_data` / `navigation_system_present:false`. Around every command the world package
  is cleared of its dirty flag first and must stay clean, and `NavDataSet.Num()`, `HasDirtyAreasQueued()`,
  `PendingNavBoundsUpdates.Num()`, build-task counts and the populated tile set are unchanged.
- `get_info` lists the agent, the nav data with bounds/tile count and the volume; a nav-data-less world
  reports `navigation_system_present` accordingly.
- Argument refusals (bad vector, unknown agent, bad filter, `pie` without PIE).
- Registration contract test (five commands, strict params).

Python: router/capability wiring, fallback regeneration, tool guide, surface budget counts.

Live (acceptance criteria 2 and 4 name PIE): in the running editor, place a floor, a wall and a nav bounds
volume in a temporary level, let the engine build, drive each command through MCP in the editor world, then
start PIE and repeat in `pie`/`auto` with two real actors, a known route length and an unreachable target; check
`list_dirty_packages` before/after. Native automation covers `world` resolution (`pie` without PIE, `auto`
fallback); the PIE query path is the same ops code on `GEditor->PlayWorld`.
