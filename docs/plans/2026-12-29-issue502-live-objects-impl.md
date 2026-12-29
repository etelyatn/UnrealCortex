# Issue 502 implementation guide

Design: `2026-12-29-issue502-live-objects-design.md`

## Files (`Source/CortexCore/Private`)

| File | Change |
|---|---|
| `Operations/CortexObjectLocator.{h,cpp}` (new) | Path and selector resolution, class resolution, PIE world, value import and live-value export (moved from `CortexObjectPropertyOps.cpp`) |
| `Operations/CortexObjectLiveOps.{h,cpp}` (new) | `Find`, `Call` |
| `Operations/CortexObjectPropertyOps.cpp` | Use the locator |
| `CortexObjectCommandHandler.cpp` | Declare and route `find`, `call`; describe selectors |
| `Tests/CortexObjectLiveOpsTest.cpp`, `Tests/CortexObjectLiveOpsTestTypes.h` (new) | `Cortex.Core.Object.Live+` |
| `../Public/CortexTypes.h` | `FUNCTION_NOT_FOUND`, `FUNCTION_NOT_CALLABLE` |
| `CortexCoreModule.cpp` | `object` domain version 1.1.0 |
| `CortexCommandRouter.cpp` | A batch refuses `object.call` |
| `../CortexCore.Build.cs` | private dependency `EditorSubsystem` |

Python: `capabilities.py` (object domain line), `docs/wiki/playtest.md` (usage of both commands),
`tools/routers.py` and `response.py` (`object.call` sent once with a bounded outcome, `object.find`
as a native-owned page), regenerated `_fallback_generated.py` and
`tests/fixtures/capabilities_cache_full.json`, `tests/test_object_tools.py`,
`tests/test_capability_index.py` (command count).

Docs: `docs/systems/cortex-core.md` in CortexSandbox.

## Steps

1. Tests first: editor-world `find`, refusals without PIE, then one PIE session covering `find`,
   `call` and each selector. They fail with `UNKNOWN_COMMAND` before the implementation.
2. Extract the locator; existing `Cortex.Core.Object+` tests stay green.
3. Implement `find`, then `call`.
4. Build, run `Cortex.Core+`, sync the Python fallback, run the Python suite.
5. Live check through the MCP router against a running editor in PIE.
6. Review, version bump, PR.

## Risks

- `ProcessEvent` runs game code: the parameter buffer is initialized and destroyed per property,
  and object names are captured before the call because it may destroy the target.
- Test UCLASSes stay inert: not placeable, no test subsystem (it would start in every game).
