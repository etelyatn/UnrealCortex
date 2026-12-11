# Issue 388: exec input links and node GUID addressing — implementation guide

Date: 2026-12-11

## Node identifiers (`graph.connect`, `graph.disconnect`)

`Source/CortexGraph/Private/Operations/CortexGraphNodeOps.cpp`:

- `FCortexGraphNodeOps::FindNode` parses the requested identity as an `FGuid` and matches
  a node when `Node->GetName() == NodeId` or `Node->NodeGuid == Guid`. Name matching is
  unchanged; a value that is neither a name nor a GUID still returns
  `NODE_NOT_FOUND` with the requested identity in the message.
- The declaration comment in `CortexGraphNodeOps.h` records the identifier contract.
- `CortexGraphCommandHandler.cpp` parameter descriptions for `connect.source_node`,
  `connect.target_node`, `disconnect.node_id`, `disconnect.source_node` and
  `disconnect.target_node` now state `node_id or node_guid`.
- `graph.connect` and `disconnect` keep their existing resolution paths
  (`ResolveMutableConnectionGraph`, `FindGraph`, `ResolveSubgraph`); only the node lookup
  gained the GUID form. Rollback re-resolution already matched `NodeGuid` or name.

## Exec inputs in `graph.apply_patch`

`Source/CortexGraph/Private/Operations/CortexGraphPatchOps.cpp` (authoring normalizer,
connection loop):

- After the direction check, `bExecInput = UEdGraphSchema_K2::IsExecPin(*TargetPin)`.
- The explicit competing-input check (`ConnectedInputs`, `ExistingDefaultInputs`,
  `bHasPlannedDefault`) and the `TargetPin->LinkedTo.Num() > 0` check run only for
  non-exec inputs. Data inputs keep the single-link rule and its existing error.
- The `Schema->CanCreateConnection(...).Response == CONNECT_RESPONSE_MAKE` gate is
  unchanged and still runs before any transient link is created. Consequences:
  - a second link from a different output into a linked exec input is planned and applied;
  - a repeated identical edge is refused (the exec output is already linked, schema
    answers `BREAK_OTHERS_A`), reported as `Schema rejected connection`;
  - linked data inputs and connected defaults are refused as before.
- An exec input of a `UK2Node_CallParentFunction` keeps the competing-input refusal: the
  implementation terminal is single-link, and a splice (disconnect entry -> parent call,
  then connect the new predecessor) still passes because disconnects run first.
- The applied patch journals and verifies the created link through the existing
  `Journal.Links` entry. `ComparePlannedEdges` (authoritative readback, reached by
  `FCortexGraphPatchOps::Execute`) now requires the planned edge on the target pin and
  applies the `LinkedTo.Num() == 1` rule only to data inputs, so a fan-in is not reported
  as `VERIFICATION_FAILED` and rolled back.
- The `connections` parameter description now states the exec/data distinction and the
  implementation parent-call exception (its exec terminal stays single-link; splice it by
  disconnecting the entry link first).

## Tests

`Source/CortexGraph/Private/Tests/CortexGraphIssue388Test.cpp`:

- `Cortex.Graph.Issue388.ExecInputMultipleLinks` builds a native exec link into a Branch
  `execute` pin, then applies a patch that adds a second link from a new `PrintString`
  `then` pin to that input through `FCortexGraphPatchOps::Execute` (the command route,
  including the authoritative readback); it asserts `applied`, `readback_status=matched`
  and both links on the live pin.
- `Cortex.Graph.Issue388.DuplicateEdgeRefused` sends the same exec edge twice and asserts
  the schema refusal (`INVALID_OPERATION`, "Schema rejected connection") with nothing
  connected in the live graph.
- `Cortex.Graph.Issue388.ConnectByNodeGuid` creates two Branch nodes, connects them with
  `source_node`/`target_node` as node GUIDs, and asserts an unknown GUID still returns
  `NODE_NOT_FOUND`.

Both tests failed before the change with the exact reported messages
(`Input '<guid>.execute' has competing connection/default`, `Node not found: <guid>`).

## Verification

- `Cortex.Graph+` automation suite (includes the three new tests and the issue-274
  parent-call splice test, which must stay green).
- `graph.connect` declaration text is description-only; the MCP fallback signature is
  unchanged (`uv run python scripts/sync_fallback.py --from-fixture --check`).
