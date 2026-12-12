# Issue 377 — Material depth: statistics, functions, collections, effective instance parameters

**Date:** 2026-12-12
**Issue:** https://github.com/etelyatn/UnrealCortex/issues/377
**Target:** plugin main 4799e020 (0.4.82), UE 5.8 sandbox
**Status:** Design and implementation plan (reviewed before implementation)

## Accepted scope

| # | Criterion | Current state | Route | Owner |
|---|---|---|---|---|
| 1 | `material.get_statistics` returns instruction, texture-sample, sampler, interpolator and virtual-texture numbers for a `UMaterial` and a `UMaterialInstanceConstant`, from the same engine sources the Material Editor Stats panel uses; `platform` selects the shader platform, `quality` the quality level, `compile=true` synchronously compiles a preview resource first | Missing | Implement | CortexMaterial |
| 2 | Material function assets can be created, listed, read, updated, published and deleted through `material.*`; a function created through the API can be called from a material and compiles | Graph editing already accepts function assets; lifecycle commands missing | Implement | CortexMaterial |
| 3 | `create_collection` accepts initial `parameters`; a material reading an MPC parameter compiles, and changing the collection default updates the world collection instance without recompiling the material | Collection commands exist; create cannot seed parameters; runtime route unproven | Implement + prove | CortexMaterial |
| 4 | `list_parameters` distinguishes this instance's own override from an inherited value (`is_overridden` = own override only, plus `parent_value`, `effective_value`, `default_value`); `get_instance` reports static-switch overrides | `is_overridden` is true when any ancestor instance overrides; `get_instance` omits static switches | Fix | CortexMaterial |
| 5 | MCP fallback, toolkit skill/reference and surface fixture describe the new commands | — | Required sync | CortexMaterial + cortex-toolkit |

Explicit non-goals:

- **Compilation visibility** (`compile_status`/`shader_errors` on `material_compose`) stays issue #371.
  `get_statistics(compile=false)` reports `compiled` for the requested platform; it does not make
  every other material call compile.
- **`estimated_cost`** is not invented. The engine exposes no cost scalar; instruction counts,
  texture samples, samplers and interpolator scalars are the authoritative inputs. The response
  documents the basis instead of returning a fabricated number.
- Material function **instances** remain read-only (existing graph contract). `publish` updates and
  saves a `UMaterialFunction`; it does not create function instances.
- Motion-vector/RVT-only stats, cooked-platform shader maps, and offline compiler installation are
  out of scope. `get_statistics` reports `offline_compiler_available` and returns whatever
  instruction statistics the compiled shader map carries.
- No `material_function.*` namespace: commands keep the single `material.` namespace and the
  `material_cmd` router.

## Design

### 1. `get_statistics`

Params: `asset_path` (required), `platform` (optional `EShaderPlatform` name such as
`PCD3D_SM6`; default `GMaxRHIShaderPlatform`), `quality` (optional `low|medium|high|epic` or
`0..3`; default `high`), `compile` (optional bool, default `false`).

Resolve the asset through `FCortexMaterialAssetOps::LoadMaterialInterface`; a material function
asset is refused by that resolver with `INVALID_FIELD` ("Asset is not a material or material
instance"), consistent with every other material command.

When `compile=true`, build an `FMaterialResourceStats` preview resource exactly like the Stats panel:
refresh cached data (`UMaterial::UpdateCachedExpressionData`, `UMaterialInstance::UpdateCachedData`),
`SetMaterial(BaseMaterial, Instance, Platform, Quality)`, `CacheShaders()`, then
`FMaterial::FinishCompilation(AssetName, {Resource})`; extract, then `delete` it.
When `compile=false`, use `MaterialInterface->GetMaterialResource(Platform, Quality)` and report
`compiled:false` when the resource has no finalized game-thread shader map.

Extraction (exported MaterialEditor/Engine APIs; the Stats panel's private `FShaderStatsInfo` and
the non-exported `FMaterialStatsUtils::GetRepresentativeInstructionCounts` are not used):

| Response field | Engine source |
|---|---|
| `representative_shaders[]` (`shader_type_index`, `description`, `instructions`) | `FMaterialStatsUtils::GetRepresentativeShaderTypesAndDescriptions` (MATERIALEDITOR_API) + `FMaterialShaderMap::GetMeshShaderMap`/`GetShaderList` + `FShaderMapContent::GetMaxNumInstructionsForShader` (all public/exported), reproducing the panel loop without its module-private statistics string |
| `instruction_count` | max `instructions` across representative shaders (worst representative pass) |
| `texture_samples.{vs,ps}` | `FMaterialResource::GetEstimatedNumTextureSamples` |
| `sampler_count.{used,max}` | `GetSamplerUsage` + `GetExpectedFeatureLevelMaxTextureSamplers` |
| `interpolator_scalars.{uv,custom,total}` | `GetUserInterpolatorUsage` |
| `virtual_texture_samples` | `GetEstimatedNumVirtualTextureLookups` |
| `virtual_texture_stacks` | `GetNumVirtualTextureStacks` |
| `shader_errors` | `GetCompileErrors` |
| `offline_compiler_available` | `FMaterialStatsUtils::IsPlatformOfflineCompilerAvailable` |

Also return `asset_path`, `asset_kind`, `platform`, `quality`, `feature_level`, `compiled` and
`statistics_basis` (constant string naming the engine sources). `compile=true` costs real shader
work; the default read is bounded and never compiles.

Validation: unknown platform names refuse `INVALID_FIELD` naming the requested value; unknown
quality strings refuse `INVALID_FIELD`; `compiled:false` is a successful read, not an error.

### 2. Material function lifecycle

New commands (all resolve material function assets by path):

| Command | Params | Behavior |
|---|---|---|
| `create_material_function` | `asset_path`, `name` | `UMaterialFunctionFactoryNew` through AssetTools, save package, return path |
| `list_material_functions` | `path?`, `recursive?` | Asset Registry filter on `UMaterialFunction`; `functions[]`, `count` |
| `get_material_function` | `asset_path` | Name/path, `description`, `user_exposed_caption`, `expose_to_library`, `library_categories`, `inputs[]`, `outputs[]` (name, type, sort priority, id), `node_count` |
| `update_material_function` | `asset_path`, optional `description`, `user_exposed_caption`, `expose_to_library`, `library_categories` | Validate all fields first, then one transaction; `UMaterialEditingLibrary::UpdateMaterialFunction`; no implicit save |
| `delete_material_function` | `asset_path` | Refuse non-writable mounts and referenced functions (`HAS_REFERENCES` with `referencers`), mirroring `delete_collection`; delete package file |
| `publish_material_function` | `asset_path` | `UpdateMaterialFunction` + save the package; return `published:true` and the signature |

Calling a function from a material uses existing commands: `add_node` with
`MaterialFunctionCall`, `set_node_property` `MaterialFunction` = function asset path (the serializer
loads object references and `PostEditChangeProperty` refreshes pins), then `connect`.

### 3. Collections

- `create_collection` gains optional `parameters: [{name, type: scalar|vector, default_value}]`.
  The whole array is validated (name uniqueness against each other, known type, finite numeric /
  4-component vector) before the package is created. Seeding runs inside the collection's edit
  protocol (`PreEditChange`, add entries, `PostEditChange`) so the uniform-buffer struct and
  `StateId` are created; the command then calls the exported
  `UMaterialParameterCollection::SetupWorldParameterCollectionInstances()` so every world has a
  collection instance, and saves the asset.
- `set_collection_parameter` writes the asset default and calls `PostEditChange`; the regression
  test proves the editor world's `UMaterialParameterCollectionInstance` reads the new default while
  the collection `StateId` (the engine's recompile trigger) stays stable.
- `add_collection_parameter`, `remove_collection_parameter` and `set_collection_parameter` must not
  leave a `PreEditChange` unbalanced on a refusal; move the failure checks before `PreEditChange`.

### 4. Effective instance parameters

`list_parameters` (instance only) gains per-parameter:

- `is_overridden` — true only when **this** instance's own value array contains the parameter
  (`UMaterialInstance::GetParameterOverrideValue`), not when an ancestor overrides it.
- `current_value` — this instance's own override (existing field, unchanged meaning).
- `parent_value` — the effective value from `Instance->Parent` (material default or the parent
  instance's effective value); `null` when no parent resolves it.
- `effective_value` — `current_value` when overridden, else `parent_value`.
- `default_value` — the chain-resolved default (existing field, unchanged meaning: a parent
  instance's override is the resolved default for its child).

`get_instance` adds `overrides.static_switch[]` (`name`, `value`) beside scalar/vector/texture.
`get_parameter` keeps its existing effective-value response shape.

## Verification

| Acceptance | Proof |
|---|---|
| Statistics on a controlled material/instance | Automation test builds a material with one texture sample, compiles through the command with `compile=true` and `platform=PCD3D_SM6` (the suite runs `-NullRHI`, so the platform is pinned), asserts `compiled:true`, `sampler_count.used`, `texture_samples.ps >= 1`, `representative_shaders` equal a direct engine-accessor read, and `instruction_count` equals the max of them. Instance path asserts `asset_kind=material_instance`. Refusals: unknown platform/quality, material function asset. |
| Function called from material compiles | Automation test creates the function through `material.create_material_function`, adds a `FunctionOutput` + constant through graph commands, publishes; creates a material, adds `MaterialFunctionCall`, sets `MaterialFunction`, connects to BaseColor, then calls `get_statistics(compile=true, platform=PCD3D_SM6)` and asserts `compiled:true` with no `shader_errors`. Lifecycle test covers list/get/update/delete and duplicate refusal. |
| MPC runtime drivability | Automation test creates a collection with `parameters`, a material with `CollectionParameter` (collection + parameter set through `set_node_property`), connects and compiles; changes the default through `set_collection_parameter`; asserts the editor world's collection instance reports the new default and the collection's `StateId` (the engine's recompile trigger) is unchanged. |
| Effective instance listing | Automation test: material scalar/vector/texture/static-switch defaults, parent instance overrides scalar, child instance overrides vector only. `list_parameters` on the child asserts scalar `is_overridden=false`, `parent_value`=parent override, `effective_value`=parent override; vector `is_overridden=true`, `parent_value`=material default; static switch inherited; `get_instance` shows the vector and static-switch overrides. |

Negative/refusal cases: duplicate function path, missing function asset, function delete with
referencers, unknown platform/quality, statistics on a function asset (`INVALID_FIELD`),
invalid collection parameter entry, and the missing-parameter refusals of
`add_collection_parameter`, `remove_collection_parameter` and `set_collection_parameter` (no
unbalanced edit state).

## Risks

- `FinishCompilation` blocks the game thread for real shader work; bounded by one asset and one
  platform/quality, and opt-in through `compile=true`.
- Instruction statistics can be zero when the offline compiler or shader statistics are
  unavailable. Tests compare against the engine function used by the panel, not a hard-coded count.
- `FMaterialResourceStats` allocates a non-UObject preview resource; the command deletes it on all
  exit paths.
- `compile=true` can exceed the MCP router's 60 s default socket window on a cold DDC; the Python
  router gives `material.get_statistics` a long window when `compile` is true.
- Material function deletion while referenced must refuse like collection deletion; Asset Registry
  referencers are the source, not an in-memory scan.

## Documentation

- `docs/systems/cortex-material.md` (parent workspace) — new commands and semantics.
- `cortex-toolkit/resources/mcp-tool-reference.md` § Material, `material-development.md` where the
  workflow needs the new capability, and the surface fixture regeneration.
- `MCP/src/cortex_mcp/_fallback_generated.py` refresh after the capabilities cache changes.
