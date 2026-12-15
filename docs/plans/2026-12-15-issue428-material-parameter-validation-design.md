# Issue 428: refuse unknown material instance parameters

**Request:** [UnrealCortex#428](https://github.com/etelyatn/UnrealCortex/issues/428).
`material_instance_compose` and `material.set_parameter` with an explicit `parameter_type` accept
a parameter name that does not exist on the parent material, store it as an ignored override, and
the composite reports `verification.verified: true`.

## Problem

`FCortexMaterialParamOps::SetParameter` auto-detects a type through the parent's effective
parameter set only when `parameter_type` is omitted. An explicit type bypasses that lookup and
writes any name into the instance's override array. `material_instance_compose` then verifies only
that the stored override count equals the requested count, so the bogus override is reported as
verified.

## Acceptance

1. `material.set_parameter` (explicit type and auto-detected path) and `material.set_parameters`
   refuse parameter names that are not in the parent's effective scalar/vector/texture parameter
   set. The error names the offending parameter and lists available parameters in the
   `material_compose` instances text form: `Parameter '<name>' not found in parent material.
   Available: ['Alpha', 'Roughness']`.
2. A parameter name that exists on the parent under a different type is refused rather than stored
   under the requested type. Valid overrides, including inherited ones through a
   `UMaterialInstanceConstant` parent chain, still apply, and a stale override on a parent
   instance does not authorize a name the base material does not declare.
3. `material_instance_compose` refuses the whole call if any requested parameter is unknown,
   reports the offending name and available parameters (including when `set_parameters` fails the
   whole step: `failed_step`/`_message` carry the first entry error from `details.errors`), and
   removes the partial instance. `material_compose` with `instances` surfaces the same entry errors
   as a failed step and cleans up.
4. `material_instance_compose.verification.verified` is `true` only when every requested override is
   stored under its requested type and resolves to a real overridden parameter on the created
   instance (`material.list_parameters` readback). Unresolved overrides produce `verified: false`
   and a warning naming them. Name comparison matches UE `FName` equality (case-insensitive) and
   case-only duplicate requests are rejected during spec validation.

## Design

- Validation lives in the native `set_parameter` command (`CortexMaterialParamOps.cpp`), the shared
  authority behind `material.set_parameter`, `material.set_parameters`, and the composites' batch
  steps. Python does not duplicate parent parameter lookup or add a preflight round trip.
- `SetParameter` validates against the parent's declared global parameter set:
  - Inside a batch, refresh the base material's cached expression data
    (`UMaterial::UpdateCachedExpressionData()`) once per command: graph edits in the same batch
    defer `PostEditChange`, so `material_compose` with instances would otherwise validate against
    a stale parameter set.
  - Membership comes from `GetAll{Scalar,Vector,Texture}ParameterInfo` filtered to
    `GlobalParameter` (case-insensitive name match), not the engine value lookup: the setters and
    lookups target global parameters, and `GetScalarParameterValue` also finds stale overrides
    stored on a parent `UMaterialInstanceConstant`, which must not authorize a name the base
    material does not declare.
  - No explicit type: scalar, then vector, then texture membership.
  - Explicit type: validate the type string, then require a parent parameter of that type.
  - Unknown name: `PARAMETER_NOT_FOUND`, message
    `Parameter '<name>' not found in parent material. Available: [<sorted quoted names>]`.
  - Known name, other type: `PARAMETER_NOT_FOUND` naming the requested and found types and listing
    available parameters of the requested type.
  - Refusal happens before the transaction/write, so no override is stored.
- `set_parameters` keeps its documented partial-success contract for independent entries; each
  invalid entry contributes its error string (`<CODE>: <message>`) to `errors`. It refreshes the
  parent parameter cache once before the entry loop.
- `material_instance_compose` (`create_material_instance` in
  `MCP/src/tools/material/composites.py`):
  - Treat a successful `material.set_parameters` batch step that carries non-empty `errors` as a
    failed step (first error code/message), triggering the existing partial-instance cleanup and
    canonical failure response.
  - When a failed `material.set_parameters` step reports entry diagnostics in `details.errors`,
    surface the first entry message in the failure summary instead of the generic
    `No parameters were set (N failed)` text.
  - `material_compose` with `instances` uses the same `material.set_parameters` step; its result
    loop shares the same entry-error failure handling so refused overrides cannot be reported as
    successful instance overrides.
  - Verification calls `material.list_parameters` on the created instance (only when parameters are
    requested) and checks each requested `(type, name)` is both stored in `get_instance.overrides`
    and present as `is_overridden: true` in the effective parameter readback. Keep
    `verified`/`override_count`/`expected_count`; add `unresolved` when verification fails.

## Non-goals

- No static-switch authoring in `set_parameter` (unchanged).
- No change to `set_parameters` partial-success semantics for direct callers.
- No change to `material.get_instance` or `list_parameters` response contracts.
- No change to `material_compose` instances path pre-validation: it already validates names against
  the composed material's parameter nodes before running.

## Acceptance ledger

| Criterion | Proof | Exit condition |
|---|---|---|
| 1. Unknown explicit/auto type refused with message | New C++ `Cortex.Material.Issue428.*` tests through `FCortexMaterialCommandRouter`; exact substring `Parameter 'NoSuchParam' not found in parent material. Available: ['Alpha', 'Roughness']`; no override stored | Tests pass |
| 2. Wrong type refused; valid/inherited overrides still applied; stale parent-instance override does not authorize a name | Same C++ test; existing `Cortex.Material.EffectiveParam.*` and `Cortex.Material.Issue320.ParentInstance.*` suites | Tests pass |
| 3. Composites refuse `set_parameters` errors and clean up | New Python unit tests in `MCP/tests/test_material_composites.py` driving `create_material_instance` (all-failed and partial-error) and `create_material_graph` (partial-error) with cleanup assertions | Tests pass |
| 4. Verification requires resolved parent parameters | New Python unit test where stored override exists but `list_parameters` shows parameter not overridden/absent; asserts `verified: false` and warning; happy path asserts `verified: true` | Tests pass |
| 5. Same-batch graph composition still validates authored parameters | New C++ test executing a `material_compose`-shaped batch (`create_material` + parameter node + `create_instance` + `set_parameters`) through the router; live E2E `test_material_with_one_instance` | Tests pass |
| Regression gates | `Cortex.Material+` Unreal suite zero warnings; Python MCP fast suite; Clang syntax gate on changed C++; live editor check | Green |

## Risks

- Several existing tests deliberately set parameters on an empty parent material. They pinned the
  old buggy behavior and are updated to declare real parameter nodes on their fixture material (no
  behavioral coverage removed).
- Adding the `material.list_parameters` verification call changes mock call sequences in unit tests;
  only tests with non-empty parameters need the extra readback response.
- Refreshing `BaseMaterial->UpdateCachedExpressionData()` inside batch validation must stay
  editor-only (`WITH_EDITOR`) and must not trigger `PostEditChange` or shader compilation.
