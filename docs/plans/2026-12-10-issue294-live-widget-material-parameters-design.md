# Issue 294: Material parameters in live widget readbacks — design

**Issue:** [etelyatn/UnrealCortex#294](https://github.com/etelyatn/UnrealCortex/issues/294)
**Date:** 2026-12-10
**Status:** Implemented

## Problem

`umg.get_live_widgets` reports an image's `style.brush_resource` (for a transient `MaterialInstanceDynamic`, its
object path) but nothing about its parameters. A progress bar whose fill comes from a scalar material parameter
can therefore only be compared by a Python harness: `snapshot_live_widgets` / `diff_live_widgets` see an unchanged
`brush_resource` while the visible fill changes. The same gap exists for a border background driven by a material.

## Decision

- When the brush resource of an `UImage` (its brush) or `UBorder` (its background) is a material instance — a
  `MaterialInstanceConstant` asset or a transient `MaterialInstanceDynamic` — the style gains one object:

  ```json
  "brush_parameters": {
    "scalar": { "Progress": 0.42 },
    "vector": { "Tint": { "r": 1.0, "g": 0.5, "b": 0.25, "a": 1.0 } }
  }
  ```

  Scalars are numbers, vectors reuse the readback's `{r, g, b, a}` color object. The field is omitted when the
  brush resource is not a material instance; it is present with `scalar`/`vector` (possibly empty) objects when it
  is, so its presence identifies a material-driven brush.
- Only values overridden on the instance are listed, read from `UMaterialInstance::ScalarParameterValues` /
  `VectorParameterValues`. Inherited defaults and texture parameters are not part of this request; a consumer that
  needs the full parameter set uses `CortexMaterial`'s material-instance tools.
- Object maps keyed by parameter name (not arrays) keep the readback diff-stable: a renamed parameter is an
  added/removed leaf, an unchanged one compares by key, and object member order does not affect the diff.
- Snapshot format stays `format_version` 2. The field is additive; a snapshot captured before this change lacks
  `brush_parameters`, so after the upgrade a material-driven brush reports its parameters as added entries until the
  snapshot is retaken. This is not special-cased: unlike `geometry.render_scale` (always present in new reads, so its
  absence proves an old capture), `brush_parameters` is legitimately absent for a non-material brush, so absence
  cannot be distinguished from "unobserved" and is treated as a real difference.
- The check is a `Cast<UMaterialInstance>` on the brush's resource object: no new dependency, no editor-only API, and
  it runs on the game thread with the rest of the readback.

## Rejected alternatives

- **Replace `brush_resource` with an object** (`path` + `parameters`): breaks every existing consumer and the
  documented style shape for no gain; a sibling field is additive.
- **List all parameters including inherited defaults**: the request's comparison case is the overridden value on a
  transient MID; enumerating the material hierarchy per widget adds cost and a second naming/association contract.
- **Include texture parameters**: not requested; the progress-bar case is scalar, and a texture readback would add
  asset-path leaves without a stated acceptance case.
