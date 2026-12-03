# Issue 320 design: accept MaterialInstanceConstant as material instance parent

**Request:** [UnrealCortex#320](https://github.com/etelyatn/UnrealCortex/issues/320). `material_instance_compose` (via `material.create_instance`) rejected any parent that was itself a `UMaterialInstanceConstant` with `MATERIAL_NOT_FOUND`, even though Unreal Engine supports `UMaterialInstanceConstant` parents for material instances (`UMaterialInterface` inheritance chains).

Reproduced on `origin/main` (`f23bc81c`, 0.4.49): the three red tests in `CortexMaterialIssue320ParentInstanceTest.cpp` failed before the fix (`MATERIAL_NOT_FOUND` on MI parents and on non-material existing assets).

## Decisions

### 1. Load parents via `FCortexMaterialAssetOps::LoadMaterialInterface`

- Add `FCortexMaterialAssetOps::LoadMaterialInterface(const FString& AssetPath, FCortexCommandResult& OutError)`.
- Guard with `FindPackage` + `FPackageName::DoesPackageExist` before loading to avoid `SkipPackage` warnings.
- Load via `LoadObject<UObject>` first and `Cast<UMaterialInterface>` rather than `LoadObject<UMaterialInterface>`, so an existing asset of another class (for example `UMaterialParameterCollection` or `UTexture2D`) does not emit `LogUObjectGlobals` warnings and returns `INVALID_FIELD` (`Asset is not a material or material instance`) instead of `MATERIAL_NOT_FOUND`.
- Missing packages/objects continue to return `MATERIAL_NOT_FOUND`.

### 2. Validate supported parent types and initialize via `SetParentEditorOnly`

- In `FCortexMaterialAssetOps::CreateInstance`, validate that the loaded `UMaterialInterface` is either `UMaterial` or `UMaterialInstanceConstant` (matching `UMaterialInstance::SetParentInternal`, which rejects `UMaterialInstanceDynamic` and other runtime types); refuse unsupported types with `INVALID_FIELD`.
- Assign the parent via `Instance->SetParentEditorOnly(ParentMaterial)` rather than raw `Instance->Parent = ...`, so `InitStaticPermutation()`, `ValidateStaticPermutationAllowed()`, `UpdateCachedData()`, and `FObjectCacheEventSink::NotifyMaterialChanged_Concurrent` run cleanly.

### 3. Parameter operations on inherited `UMaterialInterface` chains

- `FCortexMaterialParamOps::SetParameter` already auto-detects parameter types via `Instance->Parent->Get{Scalar,Vector,Texture}ParameterValue`, which traverses the `UMaterialInstance` parent chain up to the root `UMaterial`.
- Update `FCortexMaterialParamOps::ListParameters` and `GetParameter` to use `LoadMaterialInterface` instead of probing `LoadMaterial` (which emitted a `LogUObjectGlobals` warning on every instance asset) and falling back to `LoadInstance`.
- Update `create_instance` command description (`CortexMaterialCommandHandler.cpp` and `MCP/tests/fixtures/capabilities_cache_full.json`) and `create_material_instance` docstring (`MCP/src/tools/material/composites.py`) to reflect `UMaterial` or `UMaterialInstanceConstant` parents.

## Non-goals

- No change to `list_parameters` `is_overridden` semantics or `static_switch` authoring in `set_parameter`.

## Acceptance

| Criterion | Proof |
|---|---|
| `material.create_instance` accepts `UMaterialInstanceConstant` parents (`parent_material` and `parent` alias), populates `get_instance` and `list_instances` | `Cortex.Material.Issue320.ParentInstance.CreateFromMaterialInstance` |
| Existing non-material or unsupported `UMaterialInterface` assets refuse with `INVALID_FIELD`; missing paths return `MATERIAL_NOT_FOUND` | `Cortex.Material.Issue320.ParentInstance.InvalidParentType` |
| `set_parameter` auto-detects inherited types, `get_parameter` / `list_parameters` / `reset_parameter` resolve against the parent MI's inherited parameter set | `Cortex.Material.Issue320.ParentInstance.InheritedParameters` |
| `material_instance_compose` (`create_material_instance`) forwards MI parent paths and verifies own overrides | `MCP/tests/test_material_composites.py::TestCreateMaterialInstanceTool::test_material_instance_parent_success` (forwarding) and `MCP/tests/test_material_instance_composites_e2e.py::TestMaterialInstanceCompositeE2E::test_create_instance_from_material_instance_parent` (live TCP E2E) |
