# Issue 428 implementation guide

Design: [2026-12-15-issue428-material-parameter-validation-design.md](2026-12-15-issue428-material-parameter-validation-design.md).

## Steps

1. **Red (C++).** Add `Source/CortexMaterial/Private/Tests/CortexMaterialIssue428UnknownParameterTest.cpp`:
   - `SetParameter.UnknownName`: parent with scalar `Alpha`, `Roughness`; instance; explicit scalar
     and omitted-type unknown names refuse `PARAMETER_NOT_FOUND` with the exact available-list
     message and record no override; valid `Alpha` still applies.
   - `SetParameter.WrongType`: scalar name requested as vector refuses without storing an override;
     message names requested/found types.
   - `SetParameters.Batch`: unknown entry fails all-failed call with the message in
     `details.errors`; mixed valid+unknown preserves partial success and reports the error.
   - `ParentInstance.Chain`: unknown name refused on a child whose parent is a
     `UMaterialInstanceConstant`, including when the parent carries a stale override for that name;
     inherited valid parameter still applies.
   - `ComposeBatch.Validation`: a `material_compose`-shaped batch in one `batch` command
     (`create_material`, scalar parameter node, `create_instance`, `set_parameters`) still
     validates and stores the authored parameter (`PostEditChange` is deferred until batch end).
2. **Red (Python).** Add unit tests in `MCP/tests/test_material_composites.py`:
   - Single unknown parameter whose `material.set_parameters` step fails with `details.errors`
     returns `success: false`, surfaces the offending-name/available message in `_message` and
     `failed_step.error`, and cleans up the instance.
   - Composite batch result with `material.set_parameters` success + non-empty `errors` returns
     `success: false`, first error code/message, `recovery_action.deleted_partial`, and calls
     `material.delete_instance`.
   - `create_material_graph` with instances surfaces `set_parameters` entry errors as a failed step
     and cleans up the material and instances.
   - Verification with requested parameter stored as override but absent / not overridden in
     `material.list_parameters` returns `verification.verified: false` with warning naming it.
   - Existing success-path mock updated to include the `list_parameters` readback and assert
     `verified: true`.
3. **Green (C++).** `Source/CortexMaterial/Private/Operations/CortexMaterialParamOps.cpp`:
   - Helpers collecting parent global declared scalar/vector/texture parameter names
     (case-insensitive membership) and formatting `['A', 'B']`; helper refreshing
     `BaseMaterial->UpdateCachedExpressionData()` once per command when in batch.
   - `SetParameter`: validate against the parent's global declared parameter names before the
     transaction; refuse unknown or mismatched type with `PARAMETER_NOT_FOUND` and available-list
     text; preserve auto-detection and valid writes. `SetParameters` refreshes cache once and reuses
     the implementation without per-entry refresh.
4. **Green (Python).** `MCP/src/tools/material/composites.py`:
   - Shared `_set_parameters_failure` helper: surface `details.errors[0]` for failed
     `set_parameters` steps and treat partial `set_parameters` errors as failed steps in both
     `create_material_instance` and `create_material_graph`.
   - `create_material_instance`: verify via `get_instance` + `list_parameters` (non-empty parameters
     only) with case-insensitive name matching; report `verified: false` and warning if any
     requested override is missing or not resolved; reject case-only duplicate names in
     `_validate_instance_spec`; docstring note.
5. **Update old fixtures.**
   - `CortexMaterialParamTest.cpp`: declare scalar/vector parameter nodes on fixture materials and
     adjust the obsolete "even if it doesn't exist" comment/assertion.
   - `CortexMaterialUndoTest.cpp`: add `Roughness`, `Metallic`, `Specular` scalar parameter nodes to
     the in-memory fixture material and refresh cached expression data.
6. **Verify.** Build plugin, run `Cortex.Material+` (zero warnings), run targeted Python tests then
   fast stage, Clang syntax gate on changed C++ files. Live editor exercise over MCP/TCP for the
   issue repro, mixed valid/unknown, valid verification, direct explicit/auto unknown, wrong type.
7. **Docs/release.** Record results in `Plugins/UnrealCortex/docs/verification/2026-12-15-issue428.md`;
   update parent `docs/systems/cortex-material.md` and toolkit material docs; patch-bump plugin
   (`UnrealCortex.uplugin`, `README.md`, `MCP/pyproject.toml` + `uv lock`, capabilities version
   pin/fixture) in its own commit.
