# Issue 321 design: function result node signature pins and extra-node removal

**Request:** [UnrealCortex#321](https://github.com/etelyatn/UnrealCortex/issues/321). Two defects hit when adding an extra `K2Node_FunctionResult` to a Blueprint function graph:

1. Adding a `K2Node_FunctionResult` through `graph.add_node` or `graph.apply_patch` creates a node with only the `execute` pin, missing the function's return value and output parameters.
2. `graph.remove_nodes` refuses to remove any `K2Node_FunctionResult` even when another result node exists in the graph, forcing `core.reload_asset`.

Both reproduce on `origin/main` (`735d2079`, 0.4.48): the three red tests in `CortexGraphIssue321FunctionResultTest.cpp` fail before the change.

## Decisions

### Call `PostPlacedNewNode()` for `UK2Node_FunctionResult` on both creation paths

In Unreal Engine (`UK2Node_FunctionResult::PostPlacedNewNode`), placing a result node calls `SyncWithEntryNode()` and `SyncWithPrimaryResultNode()`, which copy the entry's `FunctionReference` and `bIsEditable` plus any `UserDefinedPins` from the primary result node, then reconstruct pins.

- **`graph.add_node` (`CortexGraphNodeOps::AddNode`):**
  - Refuse `UK2Node_FunctionResult` on incompatible graphs (`!CDO->IsCompatibleWithGraph(Graph)`, e.g. `EventGraph` or Construction Script) with `INVALID_OPERATION` before opening a transaction.
  - After adding the node to `Graph` and allocating default pins, call `PostPlacedNewNode()` (and `AllocateDefaultPins()` if `Pins.Num() == 0`), matching the existing `UK2Node_Composite` lifecycle and running before relative `placement` measurement and pin serialization.
- **`graph.apply_patch` (`CortexGraphPatchOps`):**
  - In `Preflight`, when `TargetGraph` is present and any planned node resolves to `UK2Node_FunctionResult`, set `bNeedsExistingModel = true` so `CloneExistingGraphIntoPlanningGraph` copies the existing `UK2Node_FunctionEntry` and primary `UK2Node_FunctionResult` into `PlanningGraph` even when the patch has no `pin_updates` or `node_guid` links.
  - After checking `IsCompatibleWithGraph && CanPasteHere`, call `PostPlacedNewNode()` on `UK2Node_FunctionResult` before `AddPlannedPinSignature` and default/connection validation so preview plans the full signature.
  - In `ApplyPrepared`, after `Graph->AddNode`, call `PostPlacedNewNode()` on `UK2Node_FunctionResult` so live pins match the planned signature at readback.

### Allow `graph.remove_nodes` to remove extra `UK2Node_FunctionResult` nodes while keeping at least one

- Count `UntargetedResultNodes` (result nodes not in the removal set) before scanning `Graph->Nodes`.
- Initialize `bHasKeptResultNode = (UntargetedResultNodes > 0)`.
- When visiting a targeted `UK2Node_FunctionResult`:
  - If `!bHasKeptResultNode`, keep this node (`bHasKeptResultNode = true`, reason `"last function result node"`) so the graph always retains at least one result node (the first/primary result node when all are targeted).
  - Otherwise check `Node->CanUserDeleteNode()` (which in UE returns `true` for both editable and non-editable functions whenever another `UK2Node_FunctionResult` exists in `Graph->Nodes`) and allow removal.
- `cascade_exec_chain` keeps `UK2Node_FunctionResult` in `BlockedNodes` so upstream cascades still stop at return nodes and never delete one implicitly.
- Update the `remove_nodes` command description in `CortexGraphCommandHandler.cpp` and `MCP/tests/fixtures/capabilities_cache_full.json`.

## Non-goals

- No change to `graph.remove_node` (single-node legacy mutator) or `graph.describe_node` probe behavior.
- No change to `K2Node_FunctionEntry` protection (still always kept).

## Acceptance

| Criterion | Proof |
|---|---|
| `graph.add_node` with `K2Node_FunctionResult` gets signature pins on user and override functions, compiles, and refuses EventGraph | `Cortex.Graph.Issue321.FunctionResult.AddNodeReceivesSignaturePins` |
| `graph.apply_patch` with `K2Node_FunctionResult` plans/applies signature pins and defaults, passes readback/compile, and refuses EventGraph | `Cortex.Graph.Issue321.FunctionResult.ApplyPatchReceivesSignaturePins` |
| `graph.remove_nodes` removes extra result nodes (`node_ids`, `keep_node_ids`, `dry_run`, undo, override function) while always keeping at least one | `Cortex.Graph.Issue321.FunctionResult.RemoveNodesKeepsAtLeastOne` |
