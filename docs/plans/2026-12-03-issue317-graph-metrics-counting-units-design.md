# Issue 317 design: `graph_metrics` counting units and macro weighting

**Request:** [UnrealCortex#317](https://github.com/etelyatn/UnrealCortex/issues/317). `blueprint.graph_metrics` reports `functional_nodes` in expanded units (a reached macro or collapsed-graph instance is replaced by the functional nodes of its body) while `totals.all_nodes` reports unique authored nodes. On a Widget Blueprint the two totals therefore differ by the number of expanded instances plus reroute/tunnel exclusions, and nothing in the response says why.

Decision: keep `all_nodes` on its authored-unit contract from #277 and make the weighting explicit instead. Option 2 of the request (counting `all_nodes` in the expanded unit) would redefine a field shipped for migration budget reviews and its independent authored-node count.

## Response additions (per entry and in `totals`)

| Field | Definition |
|---|---|
| `direct_functional_nodes` | Functional nodes counted in the entry's own graph, i.e. reached without entering a macro or collapsed-graph body. Every one of them is an authored node of that graph. |
| `macro_instances` | Reached macro and collapsed-graph instance nodes whose bodies `functional_nodes` counts in place of the node itself. A recursive instance (its graph is already being expanded above it) is counted here and contributes no body nodes. An unresolved instance (no inner graph) is counted as a functional node instead, never here. Instances inside a macro graph from another asset are counted here even though that node is not in `all_nodes`. |
| `macro_expansion_nodes` | Functional nodes counted inside those bodies, including nested expansions. |

Identities, exact by construction:

- `functional_nodes = direct_functional_nodes + macro_expansion_nodes`.
- `all_nodes = direct_functional_nodes + entry_nodes + result_nodes + unreachable_nodes + disabled_nodes + macro_instances` when the Blueprint has no collapsed bodies, no macro graphs of its own, no instances inside a macro graph from another asset, and no other authored nodes outside the reachability buckets. With such bodies/instances, `all_nodes` counts each body node (and its tunnels) once at its definition, while `functional_nodes` counts reached body nodes once per instance; use `macro_expansion_nodes`/`macro_instances` to explain the delta instead of expecting the simple identity.

`totals` computes all three fields over the same merged per-graph contexts as `totals.functional_nodes`, so overlapping entries do not double-count an instance that several entries reach.

## Counting rules to publish in the command schema

- Macro and collapsed-graph instances are never counted as one functional node; a reached instance contributes its reached body nodes, a body node reached by two instances counts twice, a recursive instance contributes nothing, and an unresolved instance with no inner graph counts as one functional node instead.
- Reroute knots and comments are never counted anywhere. Structural tunnels are authored nodes in `all_nodes` but never logic, so never in `functional_nodes`.
- Disabled nodes and unreachable nodes are excluded from `functional_nodes` and reported in `disabled_nodes` / `unreachable`. Findings cover the Blueprint's own graphs and its own macro/collapsed bodies; nodes of a macro graph from another asset are counted by reachability but are not this Blueprint's findings.
- Entry nodes and function result nodes are separate buckets (`entry_nodes`, `result_nodes`), never functional nodes.
- `all_nodes` is the authored-unit view: every node of the Blueprint's own root and nested graphs including collapsed bodies and their tunnels, each counted once, never a comment or reroute knot.

## Non-goals

- No change to thresholds, violations, `asset_paths`, or the `export_migration_analysis` index summary.
- No rename or unit change of `functional_nodes` / `all_nodes`.

## Acceptance

| Criterion | Proof |
|---|---|
| Per-entry and totals macro weighting is explicit and internally consistent | `Cortex.Blueprint.GraphMetrics.CountingUnits` (external macro, exact authored-unit reconciliation) and `Cortex.Blueprint.GraphMetrics.MacroAndCompositeExpanded` (nested, recursive, collapsed, external) |
| Totals use the merged context, not a sum of entries | `Cortex.Blueprint.GraphMetrics.TunnelPinRouting` (two entries reaching one collapsed instance) |
| The counting rules are published and reachable through the schema route | `graph_metrics` description in `GetSupportedCommands`; `Cortex.Core.OperationSchema` (`get_operation_schema` returns `description`); toolkit reference updated |
| Existing behavior and schema are unchanged | focused `Cortex.Blueprint.GraphMetrics.+`, full `Cortex.Blueprint+` |
