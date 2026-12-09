# Issue 334 implementation guide

Design: [2026-12-09-issue334-subgraph-expand-design.md](2026-12-09-issue334-subgraph-expand-design.md).

## Steps

1. **Red:** `Source/CortexGraph/Private/Tests/CortexGraphIssue334SubgraphExpandTest.cpp`. Fixture EventGraph: `EntryA -> PrintA -> PrintB`, `PrintA.InString <- Conv_IntToString <- Add_IntInt`, `PrintB.InString <- Conv_IntToString <- EntryB.Value`, `EntryB -> PrintC`.
   - `Cortex.Graph.GetSubgraph.Expand`: `exec`, `data`, the impure-source stop, `all` with five edges, `expand_depth: 1` truncation, single `node_id` container shape, unchanged plain shape, four refusals.
   - `Cortex.Graph.SearchNodes.QueryAlias`: `query` matches like `display_name`; both together refused.
2. **Green:** `Source/CortexGraph/Private/Operations/CortexGraphTraceOps.cpp`
   - `TryParseSubgraphExpand` validates `expand` / `expand_depth` before the Blueprint loads.
   - `ForEachExpansionLink` follows output exec pins forward and data input pins back to pure nodes.
   - `ExpandSelection` walks breadth-first from the selection, records `included_by` / `via_node` / `depth`, and reports truncation at `expand_depth`.
   - `GetSubgraph` serializes the included list; the single-node shortcut is skipped when expanding; `expand_truncated` is added to the container.
3. **Alias:** `FCortexGraphNodeOps::SearchNodes` reads `query` into the display-name filter and refuses `query` + `display_name`.
4. **Schema:** `CortexGraphCommandHandler.cpp` declares `expand`, `expand_depth` (get_subgraph) and `query` (search_nodes); refresh `MCP/tests/fixtures/capabilities_cache_full.json` entries from the live cache and regenerate `_fallback_generated.py` with `scripts/sync_fallback.py --from-fixture`.
5. **Verify & ship:** focused tests, full `Cortex.Graph+` and `Cortex.Core+`, Python unit suite, review, version bump, PR, merge; toolkit graph reference updated in a companion PR.
