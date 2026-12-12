# Issue 377 — Implementation guide

**Design:** `2026-12-12-issue377-material-depth-design.md`

## Slice order and ownership

| Order | Slice | Files | Red test first |
|---|---|---|---|
| 1 | Statistics | `Source/CortexMaterial/Private/Operations/CortexMaterialStatisticsOps.{h,cpp}`, handler, `Private/Tests/CortexMaterialStatisticsTest.cpp` | `Cortex.Material.Statistics.*` |
| 2 | Material functions | `Operations/CortexMaterialFunctionOps.{h,cpp}`, handler, `Private/Tests/CortexMaterialFunctionAssetTest.cpp` | `Cortex.Material.FunctionAsset.*` |
| 3 | Collections | `Operations/CortexMaterialCollectionOps.{h,cpp}`, handler, `Private/Tests/CortexMaterialCollectionRuntimeTest.cpp` | `Cortex.Material.CollectionRuntime.*` |
| 4 | Effective instance parameters | `Operations/CortexMaterialParamOps.cpp`, `Operations/CortexMaterialAssetOps.cpp`, `Private/Tests/CortexMaterialEffectiveParamTest.cpp` | `Cortex.Material.EffectiveParam.*` |
| 5 | Docs, fallback, version | handler command declarations, `MCP/src/cortex_mcp/_fallback_generated.py`, docs/toolkit | drift tests |

Single owner for all slices while the handler and command contracts change; no concurrent edits.

## Slice 1 — statistics

1. New `FCortexMaterialStatisticsOps::GetStatistics`.
2. Parse `platform` with `FGenericDataDrivenShaderPlatformInfo::GetShaderPlatformFromName`; refuse
   `SP_NumPlatforms`. Parse `quality` from `StaticEnum<EMaterialQualityLevel::Type>()` names/indices.
3. Compile path: update cached data (`UMaterial::UpdateCachedExpressionData`, for an instance also
   `UMaterialInstance::UpdateCachedData`), create `FMaterialResourceStats`, `SetMaterial`, call
   `CacheShaders()` then `FMaterial::FinishCompilation`; delete the resource through `ON_SCOPE_EXIT`.
   Read path: `GetMaterialResource(Platform, Quality)`.
4. Extract with the exported accessors listed in the design. `GetRepresentativeInstructionCounts`
   is not linkable outside MaterialEditor; reproduce its loop with
   `GetRepresentativeShaderTypesAndDescriptions` + `GetMeshShaderMap`/`GetShaderList` +
   `GetMaxNumInstructionsForShader`, and omit the module-private statistics string. Include
   `statistics_basis`.
5. Route `get_statistics` and declare `asset_path`, `platform`, `quality`, `compile`.
6. Add the conditional MCP receive window in `MCP/src/cortex_mcp/tools/routers.py`
   (`material.get_statistics` with `compile: true` -> long synchronous window) with a router test.
7. Red test: call `Handler.Execute("get_statistics", ...)` with `compile=true` and
   `platform=PCD3D_SM6` on a temp material (constant + texture sample -> BaseColor); before
   implementation it fails `UNKNOWN_COMMAND`. Green asserts engine-accessor parity, instance path,
   unknown platform/quality refusal and function-asset `INVALID_FIELD`. Cleanup: mark material,
   expressions and package garbage.

## Slice 2 — material functions

1. `FCortexMaterialFunctionOps` with create/list/get/update/publish/delete.
2. Create through `IAssetTools::CreateAsset` + `UMaterialFunctionFactoryNew`; save with
   `FCortexMaterialAssetOps::SaveNewAsset`.
3. Get: `GetInputsAndOutputs` for the signature; `GetExpressionCollection().Expressions` count;
   metadata from `Description`, `UserExposedCaption`, `bExposeToLibrary`, `LibraryCategoriesText`.
4. Update: validate fields, `FScopedTransaction`, `Modify`, assign, `PostEditChange`,
   `UMaterialEditingLibrary::UpdateMaterialFunction`; never save implicitly.
5. Publish: `UpdateMaterialFunction` + `SavePackage`.
6. Delete: Asset Registry referencer gate (`HAS_REFERENCES` details), then
   `FCortexMaterialAssetOps::DeleteMaterial`-style package removal; inspect the existing delete
   helper first and share it rather than duplicating.
7. Red test: handler round trip plus the end-to-end compile proof (function -> call node -> material
   -> `get_statistics(compile=true, platform=PCD3D_SM6)`); do not rely on `RecompileMaterial` under
   the suite's `-NullRHI` default platform. Keep helper names unique (unity builds merge test
   namespaces).

## Slice 3 — collections

1. `create_collection`: optional `parameters` array; validate all before `CreatePackage`; after the
   asset exists, `PreEditChange(nullptr)`, add entries with fresh GUIDs, `PostEditChange()` (builds
   the uniform-buffer struct and `StateId`), `SetupWorldParameterCollectionInstances()`, then save.
2. Move refusal checks in `add_collection_parameter`, `remove_collection_parameter` and
   `set_collection_parameter` before `PreEditChange` so a refusal leaves no pending edit.
3. Red test: create collection with scalar+vector params, material with `CollectionParameter`
   node connected to BaseColor, `set_node_property` for `Collection` (asset path) and
   `ParameterName`; compile through `get_statistics(compile=true, platform=PCD3D_SM6)` and assert
   no shader errors; record the material's shader-map pointer; `set_collection_parameter`; assert
   the editor world's collection instance value changed, the material is not recompiled
   (shader-map identity), and the missing-parameter refusals leave the collection editable.

## Slice 4 — effective instance parameters

1. In `ListParameters`, for instances, replace `GetScalarParameterValue(Info, Value)` override
   probing with `GetParameterOverrideValue` for own values. Compute `parent_value` from
   `Instance->Parent` and `effective_value` from own/parent. Keep `default_value` as today.
2. Same for vector, texture and static switch entries.
3. Red test: parent/child fixture described in the design; assert every field for scalar, vector,
   texture and static switch, plus the `get_instance` static-switch override.

## Verification commands

- Build: UBT `CortexSandboxEditor Win64 Development`.
- Tests: `cli/Testing/RunTests.ps1 'Cortex.Material+'` (or the narrow `Cortex.Material.Statistics+`,
  `Cortex.Material.FunctionAsset+`, `Cortex.Material.CollectionRuntime+`,
  `Cortex.Material.EffectiveParam+` during development), zero warnings.
- Clang gate: changed `.cpp` paths only.
- MCP: `uv run python scripts/sync_fallback.py --from-fixture --check` after refreshing the
  capabilities fixture from a real editor run; `uv run pytest tests/test_capabilities.py -v`.
- Toolkit: `CORTEX_PLUGIN_REF=<plugin-sha> uv run --frozen --project ../Plugins/UnrealCortex/MCP python -m pytest tests` plus the LF-copy shell tests noted in the workspace rules.
