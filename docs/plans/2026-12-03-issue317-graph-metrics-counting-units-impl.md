# Issue 317 implementation guide

Design: [2026-12-03-issue317-graph-metrics-counting-units-design.md](2026-12-03-issue317-graph-metrics-counting-units-design.md).

## Steps

1. **Red:** `Source/CortexBlueprint/Private/Tests/CortexBPGraphMetricsTest.cpp`
   - `CountingUnits`: BeginPlay -> PrintString -> standard `IsValid` macro instance. Assert per-entry and totals `direct_functional_nodes` 1, `macro_instances` 1, `macro_expansion_nodes` = the macro graph's functional nodes, `functional_nodes = direct + expansion`, and `all_nodes = direct + entry_nodes + macro_instances`.
   - Extend `MacroAndCompositeExpanded`: nested, recursive and external instances. Assert `macro_instances` 4 (outer, nested, cyclic, standard macro), `macro_expansion_nodes` = 3 + the macro's functional nodes, `direct_functional_nodes` 0.
2. **Green:** `Source/CortexBlueprint/Private/Operations/CortexBPGraphMetricsOps.cpp`
   - Extend `FLogicCounts` with `MacroInstances` and `ExpansionNodes`.
   - In `CountContext`, count every expandable node with a child context or a resolvable but recursive inner graph as an instance; add the child context's total functional count to `ExpansionNodes` at the instance edge (so nested nodes count once).
   - Publish `direct_functional_nodes` (`Functional - ExpansionNodes`), `macro_instances`, `macro_expansion_nodes` on every entry and in `totals`; totals accumulate over `LiveRoots` exactly like `functional_nodes`.
3. **Schema:** `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp` graph_metrics description: add the three fields and the counting rules (macros/collapsed graphs expanded per instance, unresolved instances counted as one node, reroutes/comments never, tunnels authored-only, disabled/unreachable separated, findings limited to the Blueprint's own graphs and macro/collapsed bodies). `Source/CortexCore/Private/CortexCoreCommandHandler.cpp` `get_operation_schema` now returns `description`, so the rules are reachable through the schema route rather than only `get_capabilities`.
4. **Totals distinctness:** extend `Cortex.Blueprint.GraphMetrics.TunnelPinRouting` (two entries reaching one collapsed instance) to prove totals use the merged context instead of summing entries.
5. **Verify & review:** focused `Cortex.Blueprint.GraphMetrics.+` and `Cortex.Core.OperationSchema`, full `Cortex.Blueprint+`, Python MCP unit suite, review, version bump, PR and merge; toolkit reference/skill docs updated in a companion PR.
