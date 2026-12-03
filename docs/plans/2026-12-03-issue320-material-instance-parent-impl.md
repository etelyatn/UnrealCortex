# Issue 320 implementation guide

Design: [2026-12-03-issue320-material-instance-parent-design.md](2026-12-03-issue320-material-instance-parent-design.md).

## Steps

1. **Red:** `Source/CortexMaterial/Private/Tests/CortexMaterialIssue320ParentInstanceTest.cpp`
   - `CreateFromMaterialInstance`: `M_Base -> MI_Parent -> MI_Child` (`parent_material`) -> `MI_GrandChild` (`parent` alias), `get_instance`, `list_instances(parent_material=MI_Parent)`.
   - `InheritedParameters`: `set_parameter` auto-detection for parent-overridden and base-material parameters, `get_parameter`, `reset_parameter` reverting to `MI_Parent`, and `list_parameters` `default_value` reflecting `MI_Parent`.
   - `InvalidParentType`: `UMaterialParameterCollection` asset -> `INVALID_FIELD`, transient `UMaterialInstanceDynamic` -> `INVALID_FIELD`, missing path -> `MATERIAL_NOT_FOUND`.
2. **Green:**
   - `Source/CortexMaterial/Private/Operations/CortexMaterialAssetOps.h` / `.cpp`: add `LoadMaterialInterface`; update `CreateInstance` to load `UMaterialInterface`, enforce `UMaterial` or `UMaterialInstanceConstant`, and call `Instance->SetParentEditorOnly(ParentMaterial)`.
   - `Source/CortexMaterial/Private/Operations/CortexMaterialParamOps.cpp`: use `LoadMaterialInterface` in `ListParameters` and `GetParameter`.
   - `Source/CortexMaterial/Private/CortexMaterialCommandHandler.cpp` & `MCP/tests/fixtures/capabilities_cache_full.json`: update `create_instance` `parent_material` description.
   - `MCP/src/tools/material/composites.py`, `MCP/tests/test_material_composites.py`, `MCP/tests/test_material_instance_composites_e2e.py`: update docstring and add unit + E2E coverage for MI parents.

## Verification

`cli/Testing/RunTests.ps1 'Cortex.Material+'`, `cli/clang/clang-syntax-check.py`, Python MCP unit suite, and `sync_fallback.py --from-fixture --check`. Results recorded in `docs/verification/2026-12-03-issue320.md`.
