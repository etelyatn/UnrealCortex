# Issue 294: Material parameters in live widget readbacks — implementation

**Design:** [2026-12-10-issue294-live-widget-material-parameters-design.md](2026-12-10-issue294-live-widget-material-parameters-design.md)
**Issue:** [etelyatn/UnrealCortex#294](https://github.com/etelyatn/UnrealCortex/issues/294)

## Shared contracts

| Surface | Change |
|---|---|
| `umg.get_live_widgets` style | `brush_parameters` object (`scalar` name -> number, `vector` name -> `{r, g, b, a}`) when the image brush or border background resource is a `UMaterialInstance`; omitted otherwise. Only overridden parameters. |
| `umg.snapshot_live_widgets` / `umg.diff_live_widgets` | No format change: the new style object takes part in the existing generic flattening, so parameter changes appear as typed leaves, for example `[0].widgets.Icon.style.brush_parameters.scalar.Progress`. |
| Capability text | `get_live_widgets` describes the new style field. |

## Source map

| Area | Files / symbols |
|---|---|
| Serialization | `CortexUMG/Private/Operations/CortexUMGLiveWidgetOps.cpp`: `BuildBrushParametersJson` (casts the brush resource, serializes `ScalarParameterValues`/`VectorParameterValues`, reuses `ColorJson`), called from `BuildStyleJson` for the `UImage` and `UBorder` branches. |
| Capability text | `CortexUMG/Private/CortexUMGCommandHandler.cpp`: `get_live_widgets` description. |
| Tests | `CortexUMG/Private/Tests/CortexUMGLiveWidgetTestTypes.h`: `UCortexUMGLiveMaterialTestWidget` (Image `Icon`, Border `Bar`); `CortexUMGLiveWidgetTest.cpp`: `Cortex.UMG.LiveWidgets.MaterialBrushParameters`. |

## Tests

| Test | Before the change | After |
|---|---|---|
| `Cortex.UMG.LiveWidgets.MaterialBrushParameters` | Failed: `Expected 'Icon brush_parameters present' to be true` (the style only carried `brush_resource` and `image_size`). | Builds a MID from `MI_PulsatingBlue`, sets scalar `Progress` (0.42) and vector `Tint` (1, 0.5, 0.25, 1) on an Image and a scalar on a Border, then asserts the readback values, that `brush_resource` still names the MID, and that a snapshot/diff pair after `Progress` 0.42 -> 0.75 reports exactly one difference with key `[0].widgets.Icon.style.brush_parameters.scalar.Progress` and numeric `before`/`after`. |

## Limitations

- Inherited (non-overridden) defaults and texture parameters are not reported; see the design.
- A pre-upgrade v2 snapshot lacks `brush_parameters`, so a diff against it reports the parameters as added until the
  snapshot is retaken.
