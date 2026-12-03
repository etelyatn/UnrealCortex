# Issue 321 implementation guide

Design: [2026-12-03-issue321-function-result-design.md](2026-12-03-issue321-function-result-design.md).

## Steps

1. **Red:** `Source/CortexGraph/Private/Tests/CortexGraphIssue321FunctionResultTest.cpp`
   - `AddNodeReceivesSignaturePins`: user function (`ReturnValue`, `OutFlag`), override function (`ComputeScore`: `ReturnValue`, `OutIds`), EventGraph refusal, clean compile.
   - `ApplyPatchReceivesSignaturePins`: `graph.apply_patch` via `graph_ref` with `defaults` on `ReturnValue` and `OutFlag` (no `node_guid` endpoints), readback + compile check, EventGraph refusal.
   - `RemoveNodesKeepsAtLeastOne`: `dry_run`, apply + undo, targeting both result nodes, `keep_node_ids`, refusing/keeping last remaining result node, override function extra result removal.
2. **Green:**
   - `Source/CortexGraph/Private/Operations/CortexGraphNodeOps.cpp`:
     - `AddNode`: compatibility check for `UK2Node_FunctionResult`, plus `PostPlacedNewNode()` after `Graph->AddNode` and `AllocateDefaultPins()`.
     - `RemoveNodes`: `UntargetedResultNodes` / `bHasKeptResultNode` guard so extra `UK2Node_FunctionResult` nodes are removable while keeping at least one.
   - `Source/CortexGraph/Private/Operations/CortexGraphPatchOps.cpp`:
     - `Preflight`: set `bNeedsExistingModel = true` when `TargetGraph` is present and any node resolves to `UK2Node_FunctionResult`; call `PostPlacedNewNode()` after compatibility checks and before `AddPlannedPinSignature`.
     - `ApplyPrepared`: call `PostPlacedNewNode()` on `UK2Node_FunctionResult` after `Graph->AddNode`.
   - `Source/CortexGraph/Private/CortexGraphCommandHandler.cpp` & `MCP/tests/fixtures/capabilities_cache_full.json`: update `remove_nodes` description.

## Verification

`cli/Testing/RunTests.ps1 'Cortex.Graph+'`, Python MCP unit suite + `sync_fallback.py --from-fixture --check`, and `cli/clang/clang-syntax-check.py`. Results recorded in `docs/verification/2026-12-03-issue321.md`.
