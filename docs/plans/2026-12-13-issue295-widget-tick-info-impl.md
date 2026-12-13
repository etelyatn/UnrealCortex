# Issue 295 implementation plan

**Goal:** deliver [UnrealCortex#295](https://github.com/etelyatn/UnrealCortex/issues/295) per
`2026-12-13-issue295-widget-tick-info-design.md`.

## Steps

1. RED: `Source/CortexBlueprint/Private/Tests/CortexBPGetInfoWidgetTickTest.cpp` drives the public `get_info` route for
   a Widget Blueprint (WontTick), the same asset after `reparent` to a native non-`DisableNativeTick` parent
   (WillTick/Native), a non-widget Blueprint (fields absent), and a `Never` frequency.
2. `CortexBPAssetOps.h/.cpp`: declare `FCortexBPAssetOps::IsWidgetBlueprint`; in `GetInfo`, when true, read
   `TickFrequency`, `TickPrediction` and `TickPredictionReason` from the loaded `UBlueprint` by reflection
   (`FEnumProperty` -> enum name, `FStrProperty` -> string) and add the snake_case fields.
3. Replace the local `IsWidgetBlueprint` copies in `CortexBPAnalysisOps.cpp` and `CortexBPSnapshotOps.cpp` with the
   shared helper.
4. Update the `get_info` command description in `CortexBPCommandHandler.cpp` with the Widget-only fields.
5. Verify: build, focused `Cortex.Blueprint.GetInfo.*` automation, clean Clang syntax gate or scoped unit check.
6. Docs/sync: `docs/systems/cortex-blueprint.md` (CortexSandbox), toolkit `blueprint-development.md`,
   `blueprint-patterns.md`, `mcp-tool-reference.md`; plugin patch version bump; PR and merge.

## Constraints

- Read-only command: no transaction, no compile, no dirty package.
- CortexBlueprint must not add a `UMGEditor` dependency.
- New test helpers stay namespaced (`CortexIssue295WidgetTickTest`) for unity builds.
