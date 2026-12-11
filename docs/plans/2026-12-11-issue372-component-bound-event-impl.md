# Issue 372: configured component-bound events — implementation

Design: `docs/plans/2026-12-11-issue372-component-bound-event-design.md`.

## Change set (UnrealCortex)

| Area | Change |
|---|---|
| `Source/CortexGraph/Private/Operations/CortexGraphNodeContract.{h,cpp}` | Register the `ComponentBoundEvent` family (`K2Node_ComponentBoundEvent` aliases); describe the two required params and prerequisites; refuse unknown construction params and `K2Node_ActorBoundEvent` (unsupported, reason in the contract); resolve the component with a hierarchy-walking `FindFProperty<FObjectProperty>` on the skeleton class (generated fallback) and the delegate on the component class; call `InitializeComponentBoundEventParams` in `ApplyNodeConstructionParams` with an `else if` so the generic `UK2Node_Event` branch cannot overwrite it; add the shared duplicate-binding helper used by the add_node route. |
| `Source/CortexGraph/Private/Operations/CortexGraphNodeOps.cpp` | Refuse a duplicate `(component, delegate)` binding before the transaction; refuse a component-bound event when the resolved graph is not an ubergraph; publish `component_name`/`delegate_name` in the `graph.add_node` response; publish them in `SerializeNode` for `search_nodes`/`get_subgraph`/`get_node` readback. |
| `Source/CortexGraph/Private/Operations/CortexGraphPatchOps.cpp` | Add the component-bound branch to `CompareNodeSymbol` before the generic `UK2Node_Event` branch; refuse a duplicate binding with a clear message only for a **new** deterministic identity (replay keeps reusing the existing GUID); the generic `CanPasteHere` check stays as the fallback. |
| `Source/CortexGraph/Private/Tests/CortexGraphComponentBoundEventTestTypes.h` | Native test parent with a Blueprint-visible component property, a non-Blueprint-visible object property, a non-object property, and a component class with an assignable and a non-assignable multicast delegate. |
| `Source/CortexGraph/Private/Tests/CortexGraphComponentBoundEventTest.cpp` | `Cortex.Graph.ComponentBoundEvent` automation test: widget and native-property positive routes, describe contract, pin allocation, add_node response/readback, apply_patch create + replay + duplicate refusal, and every refusal path with an unchanged graph. |

No command name or parameter signature changes, so the MCP fallback (`_fallback_generated.py`,
`capabilities_cache_full.json`) and the pinned cortex-toolkit MCP surface are unaffected.

## Ordered steps

1. Write the test types and `Cortex.Graph.ComponentBoundEvent` automation test first; build and
   record the red result (family unsupported / unconfigured node created / missing readback fields).
   The widget fixture sets `bIsVariable = true` and compiles the Widget Blueprint
   (`FKismetEditorUtilities::CompileBlueprint`) so the skeleton class declares the widget property,
   matching the engine's `BindToEventProperty` precondition.
2. Implement the contract family, validation, initializer call, duplicate helper, compatibility
   refusal, readback comparator and node serialization until the test is green.
3. Run `Cortex.Graph.ComponentBoundEvent`, then `Cortex.Graph+` for the shared-contract regression.
4. Run the Clang syntax gate on the changed translation units.
5. Exercise the live MCP route (`graph_cmd add_node` on a disposable Widget Blueprint) against a
   running editor, verify the node's component/delegate readback, then delete the asset.
6. Update `docs/systems/cortex-graph.md` (CortexSandbox), `docs/tech-debt/cortex-graph-tech-debt.md`
   (TD-GRAPH-012) and the cortex-toolkit family table / tool reference on a local toolkit branch
   (publication is a separate repository decision).
7. Bump the plugin and MCP patch versions separately.

## Test matrix

| Case | Expected |
|---|---|
| `graph.describe_node K2Node_ComponentBoundEvent` | `supported:true`, canonical class, required `component_name`/`delegate_name`, prerequisites name `umg.set_widget_variable` |
| `graph.describe_node K2Node_ActorBoundEvent` | unsupported, message points at the level-actor limitation |
| Widget Blueprint, compiled, `is_variable=true` `UButton`, `OnClicked` | success; node is `UK2Node_ComponentBoundEvent`; `ComponentPropertyName`/`DelegatePropertyName` set; `EventReference` is the delegate signature; pins contain `then`, `Delegate` |
| Same node via `graph.add_node` response and `search_nodes` | `component_name` and `delegate_name` echo the binding |
| Native parent, Blueprint-visible `UPrimitiveComponent` property, `OnComponentBeginOverlap` | success; configured node; pin `SweepResult` (and `OtherActor`) present from the delegate signature |
| `graph.add_node` with no params | `INVALID_FIELD`, details name `params.component_name`, graph node count unchanged |
| Extra param (e.g. `function_name`) | `INVALID_FIELD`, node created neither configured nor as an override |
| Unknown `component_name` | `INVALID_FIELD`, field `params.component_name`, unchanged graph |
| Designer widget `is_variable=false` | `INVALID_FIELD`, message contains `umg.set_widget_variable`, unchanged graph |
| Non-object property | `INVALID_FIELD`, field `params.component_name` |
| Object property without `BlueprintVisible` | `INVALID_FIELD`, field `params.component_name`, message says not Blueprint-visible |
| Unknown `delegate_name` | `INVALID_FIELD`, field `params.delegate_name` |
| Non-BlueprintAssignable delegate | `INVALID_FIELD`, field `params.delegate_name`, message names `BlueprintAssignable` |
| Duplicate `(component, delegate)` via `add_node` | `INVALID_OPERATION`, names the existing node, graph node count unchanged |
| Function graph target | `INVALID_OPERATION`, unchanged graph |
| `graph.apply_patch` preview + apply | configured node created, readback `matched` |
| Same patch replayed | reused / `unchanged`, no second node, readback matched |
| Same `patch_id` replay with a different delegate | refused by the symbol comparison; no reuse, no mutation |
| Two new nodes in one patch binding the same component/delegate | `INVALID_OPERATION` naming the pair; no mutation |
| `graph.apply_patch` duplicate with a different `patch_id` | `INVALID_OPERATION` naming the existing binding, no mutation |
| `graph.apply_patch` with a bad delegate | refused at preview, fingerprint/node set unchanged |

## Verification record

Candidate: `feat/issue372-component-bound-event`, merged base `origin/main` at `d8f55837` (plugin
0.4.77), UE 5.8.2 / Win64, patch bump 0.4.78 / MCP 0.2.71.

| Check | Evidence |
|---|---|
| TDD red | Before implementation, `Cortex.Graph.ComponentBoundEvent` failed: the family had no required params, `K2Node_ActorBoundEvent` was authorable, the add_node response had no `component_name`, and the event reference was unconfigured. Log `AutomationTest_2026-12-11_230805.log`. |
| Focused green | Final `Cortex.Graph.ComponentBoundEvent` on the merged candidate: 1/1 passed (`AutomationTest_2026-12-11_235005.log`). Covers the widget and native positive routes, describe contracts, add_node response and search readback, apply_patch create/readback/replay/duplicate refusal, and every refusal path with an unchanged graph. |
| Graph module regression | `Cortex.Graph+` on the merged candidate: 460/460 passed, 0 failed (`AutomationTest_2026-12-11_235029.log`). |
| Candidate review | Findings folded in: one patch refuses two new nodes binding the same component/delegate (planned-binding set), the function-graph refusal test uses an unbound pair and asserts the ubergraph message, and a retargeted same-`patch_id` replay is pinned to the symbol comparison. |
| Build | UBT `CortexSandboxEditor Win64 Development` succeeded with zero warnings on the merged candidate. |
| Clang syntax gate | Merged candidate: 123/123 translation units passed, 0 errors, 0 warnings (`Saved/ClangSyntaxCheck/units`). |
| Python capability fixture | `tests/test_capabilities.py`: 86 passed. |
| Live MCP route | Connected editor 0.4.70: `graph.describe_node` on a fresh WBP refused the widget property before compile with "compile the Blueprint and retry"; `blueprint.compile` then `graph_cmd add_node` returned `K2Node_ComponentBoundEvent_0`, display `On Clicked (MenuButton)`, `component_name: MenuButton`, `delegate_name: OnClicked`; `graph.search_nodes` read the same fields; a duplicate add returned `INVALID_OPERATION` naming the existing node; the disposable `/Game/Temp/WBP_Issue372Live` was deleted and the editor shut down. |
| MCP fallback | No command or parameter signature change; `sync_fallback.py`/pinned surface untouched. |
| Docs | `docs/systems/cortex-graph.md` (CortexSandbox) and TD-GRAPH-012 added; cortex-toolkit family table/tool reference updated on a local branch (publication is a separate repository decision). |

Limitations: the plugin advertises UE 5.6+; this change was exercised on UE 5.8 only. The widget
fixture was compiled before binding (the engine's own `BindToEventProperty` has the same
precondition). The apply_patch duplicate row proves the new-identity refusal; replay is covered by
the same test.

