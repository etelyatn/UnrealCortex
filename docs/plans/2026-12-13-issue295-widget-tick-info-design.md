# Issue 295 design: Widget Blueprint tick prediction in `blueprint.get_info`

**Request:** [UnrealCortex#295](https://github.com/etelyatn/UnrealCortex/issues/295), split from #288 item 4.
A Widget Blueprint reparented to a native class may start ticking every frame because the native parent lacks the
`DisableNativeTick` metadata; `graph_metrics.has_tick` stays false because it measures Blueprint Tick events only.
The compiler's result (`TickFrequency` / `TickPrediction` / `TickPredictionReason`) was only visible in Asset Registry
tags. Delivery: make it a first-class read field.

## Decision

`blueprint.get_info` (not `graph_metrics`) reports the compiler-owned widget tick state for Widget Blueprints:

| Field | Values | Source |
|---|---|---|
| `tick_frequency` | `Auto`, `Never` | `UWidgetBlueprint::TickFrequency` |
| `tick_prediction` | `WontTick`, `OnDemand`, `WillTick` | `UWidgetBlueprint::TickPrediction` |
| `tick_prediction_reason` | `""`, or `Script`/`Native`/`Anim`/`Latent` joined by `\|` | `UWidgetBlueprint::TickPredictionReason` |

- The three fields are omitted for Blueprints that are not Widget Blueprints; `graph_metrics.has_tick` is unchanged.
- Values are the last compiler result, exactly what the Asset Registry tags carry; a stale or failed compile is already
  signalled by `is_compiled`, and the read never compiles or mutates the asset.
- CortexBlueprint keeps its no-`UMGEditor`-dependency rule: the Widget Blueprint class is resolved dynamically and the
  properties are read through `FEnumProperty`/`FStrProperty` reflection. The existing duplicate widget-class helpers in
  Analysis/Snapshot ops move to one shared `FCortexBPAssetOps::IsWidgetBlueprint`.
- Field names mirror the engine properties in snake_case so an operator can compare them with the `TickFrequency` /
  `TickPrediction` / `TickPredictionReason` Asset Registry tags without a mapping table.

## Verification

- `Cortex.Blueprint.GetInfo.WidgetTickPrediction`: a Widget Blueprint under `UUserWidget` reports `Auto/WontTick/""`;
  after `blueprint.reparent` to a native `UUserWidget` subclass without `DisableNativeTick` it reports
  `Auto/WillTick/Native`; a non-widget Blueprint omits the fields; a `Never` frequency is echoed verbatim.
- Existing `Cortex.Blueprint.GetInfo.*` tests stay green; no parameter or command surface changes.

## Non-goals

- No automatic compile inside `get_info`; no change to `has_tick` semantics.
- No `graph_metrics` tick fields (the issue accepted either location; `get_info` is the asset-level read).
