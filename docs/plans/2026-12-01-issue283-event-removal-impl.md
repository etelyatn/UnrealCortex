# Issue 283 implementation: `cascade_exec_chain` for `graph.remove_nodes`

**Design:** `docs/plans/2026-12-01-issue283-event-removal-design.md`

**Request:** [UnrealCortex#283](https://github.com/etelyatn/UnrealCortex/issues/283)

## Changes

| Area | File | Change |
|---|---|---|
| Shared walker | `Source/CortexGraph/Public/CortexGraphExecCascade.h`, `Source/CortexGraph/Private/CortexGraphExecCascade.cpp` | `FCortexGraphExecCascade::GatherOwnedChain(Seeds, InOutRemovalSet, BlockedNodes)`: exec-output/reroute walk, external-exec-input exclusion, blocked boundaries. |
| Node removal | `Source/CortexGraph/Private/Operations/CortexGraphNodeOps.cpp` | `remove_nodes` parses strict `cascade_exec_chain`, refuses it with `keep_node_ids`, expands the removal set, and reports `cascade_node_ids`. |
| Schema | `Source/CortexGraph/Private/CortexGraphCommandHandler.cpp` | Publishes the new param and its contract. |
| `remove_graph` reuse | `Source/CortexBlueprint/Private/Operations/CortexBPRemoveGraphOps.cpp` | Local walker deleted; custom-event cascade calls the shared helper. Behavior unchanged. |
| Dispatcher schema | `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp` | `remove_variable` description/name/`remove_referencing_nodes` cover event dispatchers. |
| Tests | `Source/CortexGraph/Private/Tests/CortexGraphIssue283RemoveNodesCascadeTest.cpp` | Exclusive chain, shared chain, refusals. |
| Tests | `Source/CortexBlueprint/Private/Tests/CortexBPRemoveGraphBatchTest.cpp` | `names[]` hash-only apply and fingerprint-only refusal. |
| Tests | `Source/CortexBlueprint/Private/Tests/CortexBPRemoveVariableGuardTest.cpp` | Dispatcher with an `AddDelegate` dependent. |

## Semantics

- Seeds are the final `node_ids` removal set (explicitly selected nodes after the terminator/non-deletable filter).
- The walk adds a downstream node only when every exec input that reaches it belongs to the removal set. A node with
  an external exec input is preserved, and the walk does not continue through it.
- Function entry/result nodes and `!CanUserDeleteNode()` nodes are blocked boundaries.
- Unresolved (wildcard) reroute knots are followed while their links remain exec/wildcard-knot links; a typed data
  reroute stops the walk and is not expanded.
- The walk is the previous `remove_graph` custom-event walker. Its exec-chain and wildcard-reroute behavior is
  unchanged; the one refinement is that a typed data reroute now stops the walk instead of being followed.
- `cascade_node_ids` lists only nodes added beyond the explicit `node_ids`, in graph order.
- `override_events` is computed on the expanded set, so a cascade that removes an override event still reports its
  native fallback pre-flight.

## Verification commands

```bash
# Build
ENGINE_PATH=$(python cortex-toolkit/lib/cortex_config.py --project-dir . --get engine.path | tr -d "\r")
export DOTNET_ROOT="$ENGINE_PATH/Engine/Binaries/ThirdParty/DotNet/10.0/win-x64"
"$ENGINE_PATH/Engine/Binaries/DOTNET/UnrealBuildTool/UnrealBuildTool.exe" CortexSandboxEditor Win64 Development \
  -Project="$(pwd)/CortexSandbox.uproject" -WaitMutex -FromMsBuild

# Focused native tests
rtk proxy powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \
  "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Graph.Issue283+' }"
rtk proxy powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \
  "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Blueprint.RemoveGraph.Batch.HashOnlyApply' }"
rtk proxy powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \
  "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Blueprint.Cleanup.GuardedRemoveVariable' }"
```

The `CortexGraphIssue283RemoveNodesCascadeTest.cpp` file is compiled into the editor test module; no separate test
registration is needed.
