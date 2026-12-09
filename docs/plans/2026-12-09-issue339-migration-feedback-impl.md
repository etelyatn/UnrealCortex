# Issue 339 implementation guide

## Changes

| Area | File | Change |
|---|---|---|
| Adopt readback | `Source/CortexBlueprint/Private/Operations/CortexBPAdoptMemberOps.cpp` | `ValueEquals` normalizes object/class references: export text (`Class'/Game/X'`), plain paths and object names compare through the referenced object; null/`None` compares as null. |
| Adopt docs | `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp` | `adopt_native_member` description records the engine-conformance default loss and the pre-change snapshot/`mappings[].default` route. |
| Event removal | `Source/CortexBlueprint/Private/Operations/CortexBPRemoveGraphOps.cpp` | `BuildPlan` resolves `UK2Node_Event` overrides (`bOverrideFunction`, `EventReference` member name), reuses the custom-event target/deletion/cascade path, and includes override names in the not-found hint. |
| Event docs | `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp` | `remove_graph` description/params name overridden parent events and their cascade. |
| Pin defaults | `Source/CortexGraph/Private/Operations/CortexGraphNodeOps.cpp` | `SerializePin` publishes `DefaultObject->GetPathName()` as `default_value` for object/class pins. |
| Snapshot completeness | `Source/CortexBlueprint/Private/Operations/CortexBPSnapshotOps.cpp` | Snapshot records treat `OBJECT_REFERENCE_IDENTITY_ONLY` as a complete value; other issues still mark `default_incomplete`/`incomplete`. |
| Compile/save schema | `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp`, `Source/CortexBlueprint/Private/Operations/CortexBPAssetOps.cpp` | `asset_path` is optional for the batch-capable `compile`/`save`; item shape `{target, expected_fingerprint?}` is named; sending both `items` and `asset_path` is `INVALID_FIELD`. |
| Placement aliases | `Source/CortexGraph/Private/Operations/CortexGraphPatchOps.cpp` | A `graph_ref` target with exactly one live `UK2Node_FunctionEntry`/`UK2Node_FunctionResult` exposes `entry`/`result` as `placement.relative_to` anchors. |
| Clear-body docs | `Source/CortexGraph/Private/CortexGraphCommandHandler.cpp` | `remove_nodes` documents `keep_node_ids` as the one-call function-body clear, including macro instances and shared pure nodes. |
| MCP fallback | `MCP/src/cortex_mcp/_fallback_generated.py`, `MCP/tests/fixtures/capabilities_cache_full.json` | The curated fixture keeps plugin 0.3.0/anim-absent policy; only the four changed blueprint commands were refreshed from the live editor, then the fallback was generated from the fixture. |
| Toolkit | `cortex-toolkit/resources/{cpp-migration,mcp-tool-reference,typed-blueprint-authoring,blueprint-development}.md` | Pre-conformance default capture, overridden-event removal, object-pin `default_value`, function-term placement aliases and the `keep_node_ids` clear-body recipe. |

## Tests

- `Cortex.Graph.Issue339.ClassPinDefaultValue` — `get_subgraph` reports the selected class path in `default_value`.
- `Cortex.Graph.Issue339.PlacementAliases` — `apply_patch` preview places a node left of `relative_to: "result"` in a function graph.
- `Cortex.Graph.Issue339.ClearFunctionBody` — `remove_nodes keep_node_ids` removes an `IsValid` macro and a pure getter shared with another node while keeping entry/result.
- `Cortex.Blueprint.AdoptMember.ClassDefaultReadback` — `engine_already_adopted` `mappings[].default` as a plain `TSubclassOf` path applies and reads back matched; the CDO carries the class.
- `Cortex.Blueprint.RemoveGraph.OverrideEvent` — a `BlueprintImplementableEvent` override is targeted by member name, cascades its exec chain, previews `kind: "event"`, and applies.
- `Cortex.Blueprint.Snapshot.ClassDefaultComplete` — a resolved class variable/CDO has no `default_incomplete`/`incomplete`, and `compare_snapshots` reports the changed class value without `incomplete`.

## Verification

See `docs/verification/2026-12-09-issue339.md`.

## Notes

- `prune_island` behavior is unchanged; the clear-body route uses `graph.remove_nodes keep_node_ids` instead of adding a second removal command.
- The capabilities fixture is curated: it intentionally omits `anim` and stays at plugin 0.3.0 for fallback tests. Only the changed commands were refreshed.
