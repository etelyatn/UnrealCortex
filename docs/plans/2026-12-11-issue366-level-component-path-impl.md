# Issue 366: Discoverable component property paths — implementation

**Design:** [2026-12-11-issue366-level-component-path-design.md](2026-12-11-issue366-level-component-path-design.md)
**Issue:** [etelyatn/UnrealCortex#366](https://github.com/etelyatn/UnrealCortex/issues/366)
**Status:** Implemented

Plan review: independent review requested changes on the actor-command write semantics
(component `Modify`/`PostEditChangeProperty` and undo) and on doc/error-code accuracy; the
write block was extracted into `WriteComponentPropertyValue`, the undo assertion was added,
and the docs were corrected before implementation.

## Shared contracts

| Surface | Change |
|---|---|
| `level.get_component_property` / `level.set_component_property` | `component` accepts an exact instance name or an unambiguous component class name (`PointLightComponent`, `UPointLightComponent`). Ambiguous class matches return `AMBIGUOUS_COMPONENT` with `candidates`; unknown identifiers keep `COMPONENT_NOT_FOUND` with `suggestions`. Success responses keep reporting the resolved instance name in `component`. |
| Batched `set_component_property` | Preflight and commit use the same identifier resolution, so a class identifier cannot pass preflight and fail commit (or vice versa). |
| `level.get_actor_property` / `level.set_actor_property` | If the first path segment is not an actor UPROPERTY, it is resolved as a component identifier and the remainder is resolved on that component. Actor-property-first resolution is unchanged. A component-target write uses the `set_component_property` write block (component `Modify`, Pre/Post `EditChangeProperty`, render-state refresh), not the plain actor write. |
| `level.list_components` | No response change. `name`, `class`, and the existing `include_properties` window are the discovery source. |
| Documentation | `level_compose`/`level_batch` example corrected to `PointLightComponent.Intensity`; path grammar and discovery documented in the tool docs, `docs/systems/cortex-level.md`, and toolkit level resources. |

## Source map

| Area | Files / symbols |
|---|---|
| Component resolution | `Source/CortexLevel/Private/CortexLevelUtils.h/.cpp`: `ResolveComponent(AActor*, const FString&, FCortexCommandResult&)` (exact name, then unique class name with optional `U` prefix; `AMBIGUOUS_COMPONENT` with plain instance names in `candidates`, matching the existing animation precedent). |
| Actor path resolution | `Source/CortexLevel/Private/CortexLevelUtils.h/.cpp`: `ResolveActorPropertyPath(AActor*, const FString&, FProperty*&, void*&, UActorComponent*& OutComponent, FCortexCommandResult&)` (actor path first, component fallback only when the first segment is not an actor property; remainder is a flat property name). |
| Component write block | `Source/CortexLevel/Private/Operations/CortexLevelComponentOps.h/.cpp`: `WriteComponentPropertyValue(UActorComponent*, const FString&, const TSharedPtr<FJsonValue>&, FProperty*&, TArray<FString>&, FCortexCommandResult&)` extracts lines 649-702; caller owns the transaction. |
| Component commands | `Source/CortexLevel/Private/Operations/CortexLevelComponentOps.cpp`: preflight (`PreflightSetComponentProperty`), `GetComponentProperty`, `SetComponentProperty` use `ResolveComponent`; `RemoveComponent` keeps the exact-name helper. |
| Actor commands | `Source/CortexLevel/Private/Operations/CortexLevelTransformOps.cpp`: `SetActorProperty`, `GetActorProperty` use `ResolveActorPropertyPath`. |
| Capability text | `Source/CortexLevel/Private/CortexLevelCommandHandler.cpp`: `component`/`property` parameter descriptions. |
| MCP docs | `MCP/src/tools/level/composites.py`: corrected example and discovery/path grammar text. |
| Toolkit sync | `cortex-toolkit/resources/level-design.md`, `level-patterns.md`, `mcp-tool-reference.md` when their examples or grammar are stale. |
| Docs | Parent repo `CortexSandbox/docs/systems/cortex-level.md`: component property path section (separate parent-repo commit, not the plugin submodule). |
| Tests | `Source/CortexLevel/Private/Tests/CortexLevelComponentTest.cpp`, `CortexLevelTransformTest.cpp`; `MCP/tests/test_level_batch.py`, `MCP/tests/test_level_tools.py`. |

## Tests (TDD order)

| Test | Before the change | After |
|---|---|---|
| `Cortex.Level.Component.ComponentClassPropertyPath` | `set_component_property component="PointLightComponent"` fails `COMPONENT_NOT_FOUND` (actual name `LightComponent0`). | Spawn `PointLight`; set/get `Intensity` through `PointLightComponent` and `UPointLightComponent`; assert success, value, and that the response reports `component="LightComponent0"`. |
| `Cortex.Level.Component.AmbiguousComponentClassRefused` | Class identifier is not found at all. | Spawn `PointLight`, add a second `PointLightComponent`, then resolve `PointLightComponent`; assert `AMBIGUOUS_COMPONENT`, two candidates, and that no property was written. |
| `Cortex.Level.Transform.ActorPropertyComponentClassPath` | `set_actor_property property="UPointLightComponent.Intensity"` fails `PROPERTY_NOT_FOUND`; `LightComponent0.Intensity` also fails. | Set/get through `UPointLightComponent.Intensity` and `LightComponent0.Intensity`; assert the values are applied to the same light component, then `GEditor->UndoTransaction()` restores the original value and redo re-applies it (proves the component is journaled, not only the actor). |
| Ambiguity shape | Class identifier is not found at all. | Assert `AMBIGUOUS_COMPONENT`, exactly two plain instance names in `error_details.candidates`, and that the original property value is unchanged. |
| MCP routing tests | Corrupted example doubles as a routing fixture. | Example cases use `PointLightComponent`; one instance-name case keeps `LightComponent0` coverage. |

## Verification commands

- `powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Level+' -Timeout 1800 }"`
- `cd Plugins/UnrealCortex/MCP && uv run --no-sync pytest tests/test_level_batch.py tests/test_level_tools.py -v`
- `python cli/clang/clang-syntax-check.py` for the changed plugin units (or explicit paths).
- Live editor smoke via MCP: spawn `PointLight`, apply the documented `PointLightComponent.Intensity` through `level_compose`, read it back, then `set_actor_property` with `UPointLightComponent.Intensity`; clean up the actor.

## Verification evidence (2026-12-11)

- Red: `Cortex.Level.Component+` ran 13 tests with the two new tests failing
  `COMPONENT_NOT_FOUND`; `Cortex.Level.Transform.ActorPropertyComponentPath` failed the
  actor-path write/read and the undo assertion.
- Green: `Cortex.Level+` 93/93 passed, zero warnings. `MCP/tests/test_level_batch.py` +
  `test_level_tools.py` 51 passed. Full MCP suite with `-m "not e2e"`: 1380 passed, 268
  deselected. The unfiltered suite's 241 errors were E2E cases with no running editor.
- Clang syntax gate: 26 CortexLevel translation units, 0 errors, 0 warnings.
- Live UE 5.8.3 sandbox editor: `level_compose` spawned a `PointLight` with
  `PointLightComponent.Intensity=4321`; `get_actor_property` resolved both
  `PointLightComponent.Intensity` and `LightComponent0.Intensity` to 4321;
  `set_actor_property UPointLightComponent.Intensity=4567` read back 4567;
  `list_components(include_properties=true)` exposed `name`, `class`, and the bounded property
  sample; `describe_class` listed `Intensity` (writable, default 5000). After adding a second
  `PointLightComponent`, the class identifier refused `AMBIGUOUS_COMPONENT` with
  `candidates=["LightComponent0","ExtraLight"]` while the instance-name write still worked.
  The actor was deleted without saving; the task-owned editor was stopped.

## Limitations

- Class matching is exact, case-sensitive, and non-inherited by design; see the design's rejected
  alternatives.
- `remove_component` does not accept class identifiers.
- `list_components` still returns at most 20 property values when asked; full discovery for a
  class is `describe_class`.
