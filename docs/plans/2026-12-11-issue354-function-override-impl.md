# Issue 354: overridable functions with a return value — implementation

Design: `docs/plans/2026-12-11-issue354-function-override-design.md`. Plan review findings were
folded in before implementation: engine-parity `Modify()` calls, `ConformImplementedInterfaces`
before resolution, name-redirect and macro-library refusals, explicit cleanup instead of relying on
`FScopedTransaction::Cancel()`, node-pin readback with exec/self/hidden filtering, expanded guard
tests, and the separately versioned MCP package.

## Change set (UnrealCortex)

| Area | Change |
|---|---|
| `Source/CortexBlueprint/Private/Operations/CortexBPStructureOps.h` | Declare `AddFunctionOverride`; document the command and error contract |
| `Source/CortexBlueprint/Private/Operations/CortexBPStructureOps.cpp` | Conformance, declaration resolution, duplicate/event refusal, `Blueprint->Modify()` + `NewGraph->Modify()`, `AddFunctionGraph<UClass>(..., false, DeclaringClass)`, node-pin readback, explicit cleanup; inherited-name refusal in `AddFunction` |
| `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp` | Dispatch `add_function_override`; advertise it in `GetSupportedCommands`; describe the new `add_function` refusal |
| `Source/CortexBlueprint/Private/Tests/CortexBPAddFunctionOverrideTestTypes.h` | Native test parent: returning `BlueprintImplementableEvent`, void overridable event, non-overridable function |
| `Source/CortexBlueprint/Private/Tests/CortexBPAddFunctionOverrideTest.cpp` | `Cortex.Blueprint.AddFunctionOverride` and `Cortex.Blueprint.AddFunctionOverrideGuards` |
| `MCP/tests/fixtures/capabilities_cache_full.json` + `MCP/src/cortex_mcp/_fallback_generated.py` | Insert the new command into the synthetic fixture and regenerate the fallback; the fixture is a minimal registration input, not a full live-cache copy, and command descriptions are not compared |
| `MCP/src/tools/blueprint/composites.py` | `create_blueprint_graph` docstring notes that an inherited overridable function name is refused by `add_function` and needs `add_function_override` on the existing asset |
| `docs/systems/cortex-blueprint.md` (CortexSandbox) | Document the route, the `add_function` refusal, and the `get_info` pin-readback limitation |

No MCP Python tool code is required beyond the docstring: `blueprint_cmd` is a generic router, and
the new command is advertised by the editor capabilities. The offline fallback must still list it.

## Change set (cortex-toolkit)

Required by `cortex-sync-toolkit` for a new command:

- `resources/blueprint-development.md`, `resources/blueprint-patterns.md`,
  `resources/mcp-tool-reference.md`: name `add_function_override` and the `add_function` refusal.
- `tests/fixtures/cortex-mcp-surface.json`: re-pin with
  `scripts/sync-cortex-mcp-surface.py --plugin ../Plugins/UnrealCortex --ref <commit-ish>`, then run
  `python -m pytest tests/test_cortex_tool_names.py` and `bash tests/test-skill-taxonomy.sh`.
- Toolkit publication is a separate repository decision; the issue delivery records whether the
  sync ships there or stays local.

## Ordered steps

1. Add the test-only native fixtures and the two automation tests first; build and observe the red
   result (`add_function` creates a shadow graph, `add_function_override` is unknown).
2. Implement `AddFunctionOverride` and the `AddFunction` refusal; run both tests until green.
3. Rebuild, start the editor once so `Saved/Cortex/capabilities-cache.json` includes the command,
   then insert the command into the synthetic fixture and run `scripts/sync_fallback.py --from-fixture`.
4. Run the capability/drift Python tests and the Clang syntax gate.
5. Exercise the live MCP route (`blueprint_cmd add_function_override`) against a disposable
   Blueprint parented to the test fixture, then delete it.
6. Update the system doc and toolkit surface.
7. Bump the patch versions separately (base `origin/main` 4c45e88b is 0.4.64 / 0.2.57):
   - `UnrealCortex.uplugin`: `Version` 85 -> 86, `VersionName` 0.4.64 -> 0.4.65;
   - `README.md`: v0.4.64 -> v0.4.65;
   - `MCP/pyproject.toml`: 0.2.57 -> 0.2.58, then `uv lock` in `MCP/` (the MCP package has its own
     version line; do not set it to the plugin version).

## Test matrix

| Case | Expected |
|---|---|
| `add_function` on inherited `ReceiveGetSomething` | `FUNCTION_EXISTS`, details `declaring_class` + `suggested_command`, no graph created |
| `add_function_override` on `ReceiveGetSomething` | success; `parent_class`, `parent_function`, a one-element entry pin set (`Input`, Actor) and result pin set (`ReturnValue`, Actor) with no exec/self pins |
| Created graph readback | entry `FunctionReference` names the declaring class/function; result node exists |
| Compile | Blueprint compiles; generated function has the parent return property |
| `add_function` on a unique name | still succeeds |
| `add_function` on non-overridable `PlainCallable` | still succeeds (the guard does not over-refuse) |
| Second `add_function_override` | `FUNCTION_EXISTS` (existing function graph) |
| Non-overridable `PlainCallable` | `INVALID_OPERATION` |
| Unknown name | `INVALID_OPERATION` |
| Empty name | `INVALID_FIELD` |
| Pre-existing shadow graph | `FUNCTION_EXISTS`, `override:false`, `suggested_command` `blueprint.remove_graph` |
| Existing event-node override (uncompiled) | `FUNCTION_EXISTS`, event form |
| Existing event-node override (compiled, so the skeleton declares the function) | `add_function` still resolves the parent declaration and refuses, creating no graph |
| Interface function via `add_function` | `FUNCTION_EXISTS`, inherited guard |
| Interface function via `add_function_override` | `FUNCTION_EXISTS` for the conformed interface graph |

Source-only rows: a Macro Library Blueprint is refused with `INVALID_OPERATION` before conformance;
the `create` command cannot create a Macro Library, so this row is not in the automation test.

## Verification record

Candidate: `fix/354-function-override`, base `origin/main` (`4c45e88b`, plugin 0.4.64),
UE 5.8 / Win64, patch bump 0.4.65 / MCP 0.2.58.

| Check | Evidence |
|---|---|
| TDD red | Before implementation, `Cortex.Blueprint.AddFunctionOverride` failed on `add_function` creating a graph (2 graphs instead of 1) and `add_function_override` returned `UNKNOWN_COMMAND`; guards failed with `UNKNOWN_COMMAND`. Log: `Saved/TestLogs/AutomationTest_2026-12-11_131019.log`. |
| Focused green | Final `Cortex.Blueprint.AddFunctionOverride` and `...Guards`: 2/2 passed (`AutomationTest_2026-12-11_140208.log`). The guards include the compiled-event state that the first review found: after the event Blueprint compiles, `add_function` still resolves the parent declaration and refuses, creating no graph; and `add_function` still accepts non-overridable `PlainCallable`. |
| Full module regression | `Cortex.Blueprint+`: 481/481 passed, 0 failed (`AutomationTest_2026-12-11_140238.log`). |
| Python capability/fallback | `pytest tests/test_capabilities.py tests/test_blueprint_composites.py`: 139 passed. `sync_fallback.py --from-fixture --check` passes. |
| Clang syntax gate | Full CortexBlueprint module (148 translation units) passed before the review fixes; final changed units (`CortexBPStructureOps.cpp`, `CortexBPCommandHandler.cpp`, `CortexBPAddFunctionOverrideTest.cpp`): 3/3 passed, 0 errors, 0 warnings. |
| Live MCP route | `blueprint_cmd create` then `add_function_override` on a disposable Actor Blueprint parented to `ACortexBPOverrideParent` returned `added:true`, `parent_class:/Script/CortexBlueprint.CortexBPOverrideParent`, entry `Input` (Actor), result `ReturnValue` (Actor); `compile` returned success with 0 errors/0 warnings; a duplicate call returned `FUNCTION_EXISTS` with `existing_graph` and `override:true`; the disposable asset was deleted and the task-owned editor shut down. |
| Toolkit sync | `sync-cortex-mcp-surface.py` re-pinned the surface with `blueprint.add_function_override`; `tests/test_cortex_tool_names.py` 9 passed, 1 skipped; taxonomy checks passed when run from the stripped script body (the `.sh` file has CRLF, so a direct Windows invocation is not usable). |

Limitations: interface function-graph creation after conformance is exercised through the
conformed-graph refusal, not by deleting the conformed graph; `get_info` pin serialization is
unchanged by design. Workspace retains the unrelated parent-repo dirty files and the toolkit
changes are on a separate local branch (publication is a separate repository decision).

