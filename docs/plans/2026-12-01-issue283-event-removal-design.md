# Issue 283 design: EventGraph event removal and guard/schema agreement

**Request:** [UnrealCortex#283](https://github.com/etelyatn/UnrealCortex/issues/283), migration feedback from a Widget
Blueprint-to-C++ migration on 0.4.31. Three items:

1. `blueprint.remove_graph` with `names[]` is rejected unless both `expected_validation_hash` and
   `expected_fingerprint` are supplied, while the operation schema presents them as alternatives.
2. No command removes one EventGraph event node together with the execution chain it owns.
3. No command removes an event dispatcher; dependents are not listed first.

Triage against `main` 0.4.37:

| Item | Current source | Disposition |
|---|---|---|
| 1 | `CortexBPRemoveGraphOps::Execute` requires `expected_validation_hash` for every apply (single and `names[]`); `expected_fingerprint` is optional and checked when supplied. The command schema says exactly that. | Already resolved by #277 (`b8ff85f2`). Add a `names[]` hash-only apply regression, including a fingerprint-only refusal. |
| 2 | `graph.remove_nodes` removes selected nodes but never expands to their downstream chain. `prune_island` keeps the entry node by contract; `retire_entries` is the reviewed migration shell, not node removal. | Implement: add `cascade_exec_chain` to `graph.remove_nodes`. |
| 3 | `blueprint.remove_variable` removes a dispatcher through `FBlueprintEditorUtils::RemoveMemberVariable`; the dry run lists its binding/call nodes through the member-reference scan; a requested compile conforms the stale signature graph away. The schema called the member a variable only. | Already works; state dispatcher coverage in the schema and pin the behavior with a regression test. |

## Decision: `graph.remove_nodes`, not `blueprint.remove_graph`

`remove_graph` owns whole graphs and custom events: function-generating entries whose removal needs its guarded
compile/readback/rollback journal. An inherited EventGraph event is a graph node; `graph.remove_nodes` already owns
node removal, publishes the `override_events` pre-flight added for #277 item 11, and works for every event node class.
Extending it keeps one owner for node removal and avoids a second, name-based event selector in `remove_graph` (which
would need ambiguity rules for component-bound events whose display names repeat).

## Contract

### `graph.remove_nodes`

New optional strict boolean `cascade_exec_chain` (default `false`). It is valid only with `node_ids`; a keep set
already removes every other node and is refused with `INVALID_FIELD`.

When enabled, every selected node is a seed. The cascade follows exec outputs and unresolved (wildcard) reroute knots
and adds a downstream node only when every exec input that reaches it comes from the removal set. A node driven from
outside the set (a shared event, another entry) stays; function entry/result nodes and nodes the editor refuses to
delete are boundaries and are never added. A typed data reroute is not an execution wire and stops the walk; pure data
nodes are not followed: this is the exec chain, not the whole island. The walk is the same one `remove_graph` used for
`cascade_exec_chain`, moved to `FCortexGraphExecCascade` so both commands keep one implementation.

Response adds:

- `cascade_exec_chain`: the echoed flag.
- `cascade_node_ids`: the node ids the cascade added, in graph order (explicitly selected ids are not repeated).
- `removed_node_ids`, `removed_count`, `kept`, `override_events` describe the final removal set.

Preview and apply compute the same set; `dry_run` still mutates nothing.

### `remove_variable` (item 3)

Schema only: the command removes a variable **or an event dispatcher**; a dispatcher's binding/call nodes are the
references the dry run lists, and the requested compile conforms its signature graph away.

## Non-goals

- No new event-name selector in `remove_graph`.
- No pure-data island expansion; `prune_island` owns the reviewed island partition.
- No `retire_entries` behavior change.

## Verification

- `Cortex.Graph.Issue283.RemoveNodes.CascadeExecChain`: exclusive event -> node -> node chain, preview/apply, apply
  count, and a post-removal compile.
- `Cortex.Graph.Issue283.RemoveNodes.CascadeExecChainPreservesShared`: a node driven by two events stays.
- `Cortex.Graph.Issue283.RemoveNodes.CascadeExecChainRefusals`: keep set + cascade and non-boolean flag are refused
  before mutation.
- `Cortex.Blueprint.RemoveGraph.Batch.HashOnlyApply`: `names[]` preview, fingerprint-only refusal naming
  `expected_validation_hash`, hash-only apply.
- `Cortex.Blueprint.Cleanup.GuardedRemoveVariable`: dispatcher with an `AddDelegate` binding, dry-run reference,
  removal with `remove_referencing_nodes`, compile, signature graph gone.
- Existing `Cortex.Blueprint.RemoveGraph.*` cascade tests prove the moved walker kept `remove_graph` behavior.
