# Issue 334 design: `graph.get_subgraph` selection expansion

**Request:** [UnrealCortex#334](https://github.com/etelyatn/UnrealCortex/issues/334). To read one routine (an event or function entry, its calls, the getters feeding them, its result nodes), a caller had to dump the whole graph: `get_subgraph` returns only the nodes selected explicitly, `trace_exec` omits the pure feeders, and `include_connected_depth` is not a parameter. Minor, same area: `graph.search_nodes` refuses `query` although `display_name` is its free-text filter.

## `get_subgraph` additions

| Param | Meaning |
|---|---|
| `expand` | `exec`: add the downstream exec chain (output exec pins, followed forward). `data`: add the pure nodes (K2 nodes without an exec pin, so data-only macro instances and collapsed graphs count, although they do not override `IsNodePure`) feeding the data inputs of included nodes, transitively; an impure source is never added. `all`: both, so the exec chain's feeders are included too. Requires `node_id`/`node_ids`. |
| `expand_depth` | Only with `expand`: maximum hops from the selection, default unlimited. |

Expansion is a breadth-first walk from the selection, so each node keeps its shortest hop count. With `expand` set:

- every node carries `included_by` (`selected`, `exec`, `data`), `via_node` (the node whose link added it; absent for selected nodes) and `depth` (hops from the selection);
- the response carries `expand_truncated`: true when a node at `expand_depth` still has a link the walk would follow (exec downstream, or a pure feeder) to a node left out; the `out_path` summary carries it too;
- a single `node_id` returns the container (`nodes`, `node_count`, ...), not the bare node object, because the result is a set;
- `include_edges` returns the edges among all included nodes, as before.

Output order: the selected nodes in graph order, then expanded nodes in walk order. Without `expand` the request and response are unchanged.

Refusals (`INVALID_FIELD`): unknown `expand` mode, `expand` without a selection, `expand_depth` without `expand`, an `expand_depth` that is not a whole non-negative JSON number (strings, booleans and fractions are not coerced).

Decision on the "depth" unit: one hop per followed link whatever its kind, so `expand_depth` means the same in every mode. A caller who wants the whole routine omits it.

## `search_nodes` addition

`query` is declared as an alias of `display_name` (case-insensitive substring of the node title). Passing both is refused with `INVALID_FIELD` rather than guessing which wins. The unknown-param refusal already lists `display_name` among the accepted params.

## Non-goals

- No upstream exec expansion (callers of a node) and no cross-graph expansion through function calls or macro bodies.
- No change to `trace_exec` / `trace_dataflow`.

## Acceptance

| Criterion | Proof |
|---|---|
| `expand: exec` adds the downstream exec chain with reasons | `Cortex.Graph.GetSubgraph.Expand` |
| `expand: data` adds pure feeders transitively, stops at the first impure node | `Cortex.Graph.GetSubgraph.Expand` |
| One call per entry returns the complete routine (`all`), with edges | `Cortex.Graph.GetSubgraph.Expand` |
| `expand_depth` limits the expansion and reports truncation | `Cortex.Graph.GetSubgraph.Expand` |
| Refusals and unchanged plain selection | `Cortex.Graph.GetSubgraph.Expand`, full `Cortex.Graph+` |
| `search_nodes` accepts `query` | `Cortex.Graph.SearchNodes.QueryAlias` |
| Published schema | `GetSupportedCommands`, MCP fallback and fixture, toolkit reference |
