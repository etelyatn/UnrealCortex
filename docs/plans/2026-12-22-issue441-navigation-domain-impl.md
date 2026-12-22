# Issue 441: navigation queries (`nav` domain) — implementation guide

Design: `docs/plans/2026-12-22-issue441-navigation-domain-design.md`
Branch: `feat/issue441-nav-domain` (plugin), toolkit branch of the same name.

## Files (plugin)

```
Source/CortexNavigation/
  CortexNavigation.Build.cs
  Public/CortexNavigationModule.h
  Private/CortexNavigationModule.cpp            # LogCortexNavigation, RegisterDomain("nav", ...)
  Private/CortexNavigationCommandHandler.{h,cpp}# routing, resolve world, declared params (StrictParams)
  Private/Operations/CortexNavWorld.{h,cpp}     # world resolution (auto/editor/pie), nav system/data/agent/filter lookup
  Private/Operations/CortexNavParams.{h,cpp}    # vector/number/extent parsing, JSON writers
  Private/Operations/CortexNavQueryOps.{h,cpp}  # ProjectPoint, FindPath, RandomPoint, TestReachable (take UWorld&)
  Private/Operations/CortexNavInfoOps.{h,cpp}   # GetInfo
  Private/Tests/CortexNavFixture.{h,cpp}        # transient nav world builder (floor, wall, island, volume, sync build)
  Private/Tests/CortexNav{Registration,Info,Query}Test.cpp
UnrealCortex.uplugin                            # Modules += CortexNavigation (Editor, PostEngineInit)
README.md                                       # module dependency table row
MCP/src/cortex_mcp/capabilities.py              # CORE_DOMAINS += "nav", _ROUTER_SUMMARIES["nav"]
MCP/src/cortex_mcp/tool_guides.py               # "nav_cmd" guide
MCP/src/cortex_mcp/_fallback_generated.py       # regenerated (scripts/sync_fallback.py)
MCP/tests/fixtures/capabilities_cache_full.json # nav commands copied from Saved/Cortex/capabilities-cache.json
MCP/tests/test_nav_domain.py                    # router/capability wiring
MCP/tests/test_capability_index.py, test_tool_surface_budget.py  # counts
docs/plans/ (this pair); parent docs/systems/cortex-navigation.md + INDEX.md (parent repo PR)
```

Ops take a `UWorld&` so tests drive them against a transient world; the handler only resolves the
world, then delegates. Handlers never cache module/world pointers across calls.

## TDD order

1. **Registration test** (red: module absent). Add module, Build.cs, uplugin entry, handler declaring the
   five commands with `StrictParams()`. Green.
2. **Fixture** `FCortexNavFixture` (reviewed sequence): `UWorld::CreateWorld(EWorldType::Editor, false)` (the world
   already owns an uninitialized nav system; `CreateNavigation(false)` for the no-nav-system case); spawn floor
   (`/Engine/BasicShapes/Cube` scaled, collision on), a wall and a disconnected elevated island; spawn the
   `ANavMeshBoundsVolume` and give it a cube brush with `UActorFactory::CreateBrushForVolumeActor(Volume, UCubeBuilder)`;
   `FNavigationSystem::AddNavigationSystemToWorld(*World, FNavigationSystemRunMode::EditorMode)`;
   `RemoveNavigationBuildLock(AsyncLoadLock, NoRebuild)`; `NavSys->Build()` (blocks via `EnsureBuildCompletion`);
   assert nav data exists, bounds valid, no dirty areas queued. Fixture failures are fixture failures (explicit
   message), not product failures. Teardown `DestroyWorld(false)`.
3. **project_point tests** (red: ops missing) → `FCortexNavQueryOps::ProjectPoint`. Cases: floor valid, far above
   `no_navmesh_at_point`, `no_nav_data` world (nav system without nav data), refusals.
4. **find_path / test_reachable tests** → `FindPath`/`TestReachable`: detour path length vs straight line,
   island unreachable with reason, partial path semantics with `radius`, off-mesh endpoints.
5. **random_point tests**: reachable sampler lands inside the radius and on the navmesh (`ProjectPoint` of
   the result succeeds); `navigable_radius:true` works; zero/negative radius refused; off-mesh origin reason.
6. **get_info tests**: agent list, nav data bounds + tile count > 0, volume listed and its bounds contain the
   floor region, truncation fields, no-nav-system world.
7. **No-mutation test**: clear the fixture world package's dirty flag, then around every command assert it stays
   clean and `NavDataSet.Num()`, `HasDirtyAreasQueued()`, `PendingNavBoundsUpdates.Num()`,
   `GetNumRemainingBuildTasks()`/`GetNumRunningBuildTasks()` and the populated tile set are unchanged.
8. **Handler-level tests** through `FCortexNavigationCommandHandler::Execute` for world resolution
   (`pie` without PIE → `PIE_NOT_ACTIVE`, `auto` → `editor`, bad `world` value).
9. Python tests: `nav_cmd` router built from the capabilities fixture, guide text, counts.

## Engine API facts used (UE 5.8, verified in source)

- `UNavigationSystemV1::NavDataSet` is a public `TArray<TObjectPtr<ANavigationData>>`; `SupportedAgents` via
  `GetSupportedAgents()`; `GetDefaultNavDataInstance(FNavigationSystem::DontCreate)`.
- `FPathFindingQuery(Owner, NavData, Start, End, Filter)` + `.SetAllowPartialPaths(true)`; `FindPathSync(Query)` falls
  back to `GetDefaultNavDataInstance(DontCreate)` and never creates data. `FPathFindingResult::IsSuccessful()/IsPartial()`,
  `Path->GetPathPoints()`, `Path->GetLength()`.
- `ProjectPointToNavigation(Point, FNavLocation&, Extent, const ANavigationData*, Filter)`; random samplers
  `GetRandomReachablePointInRadius` / `GetRandomPointInNavigableRadius`.
- `ANavigationData::GetBounds()` (Recast: `GetNavMeshBounds()`, invalid `FBox` when empty),
  populated tile count = `GetAllNavMeshTiles` refs passing `GetNavMeshTileXY` (not `GetNavMeshTilesCount`, which is pool
  capacity), `GetConfig()` (`FNavDataConfig`: `Name`, `AgentRadius`, `AgentHeight`,
  `AgentStepHeight`, `bCanFly`, `DefaultQueryExtent`, `GetNavDataClass`).
- `ANavMeshBoundsVolume::SupportedAgents` (`FNavAgentSelector`), actor bounds via `GetComponentsBoundingBox`.
- `UNavigationQueryFilter::GetQueryFilter(const ANavigationData&, TSubclassOf<UNavigationQueryFilter>)` (static) yields the
  `FSharedConstNavQueryFilter`; `GetNavDataForAgentName(FName)` selects nav data without the main-nav-data fallback;
  `FNavigationPath::GetLength()` is the path length; `Path->DidSearchReachedLimit()` distinguishes a node-budget partial.

## Delivery steps after green

1. Build (UBT) + `Cortex.Navigation+`; run `Cortex.Editor.PIE+`-free neighbours untouched (no shared code changed).
2. Clang syntax gate on the changed `.cpp` paths only.
3. Regenerate fallback, copy nav command entries into the curated capabilities fixture, update counts, run the
   non-e2e Python suite.
4. Live smoke through MCP (editor + PIE), including that `get_info` reports `is_building` honestly and that
   `list_dirty_packages` is unchanged after the queries.
5. Docs: system doc, INDEX row, README table row. Toolkit: `cortex-nav` skill + resource guide + template + wiring,
   surface fixture re-pinned to the plugin head SHA, version bumps (plugin +1 patch, toolkit +1 patch).
6. Independent code review, PR(s), merge, parent gitlink/docs PR, issue reconcile.
