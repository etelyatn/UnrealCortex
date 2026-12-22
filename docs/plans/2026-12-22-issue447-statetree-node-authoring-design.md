# StateTree node authoring: add, move, remove (issue 447) - design

## Problem

The StateTree domain can create states and transitions and edit or replace existing nodes, but cannot create, move or delete a node. A tree cannot be built from scratch.

## Scope

In: `statetree.add_node`, `statetree.move_node`, `statetree.remove_node`; `dump_tree include_nodes` listing evaluators, global tasks and transition conditions.

Out: `statetree_compose` node operations (issue 451), authoring bindings (449), expression operand/indent and other transition depth (453), property-function nodes.

## Commands

```
statetree.add_node    {asset_path, slot, class, state_id?|state_path?, transition_id?, index?, name?,
                       expected_fingerprint, dry_run?, compile?, save?}
statetree.move_node   {asset_path, node_id, expected_fingerprint, index?, new_slot?,
                       new_state_id?|new_state_path?, new_transition_id?, compile?, save?}
statetree.remove_node {asset_path, node_id, expected_fingerprint, dry_run?, compile?, save?}
```

`compile`, `save`, `dry_run` default to false, matching the other StateTree mutators.

| slot | owner params | storage | node base |
|---|---|---|---|
| `task` | state | `State.Tasks` | task |
| `single_task` | state | `State.SingleTask` | task |
| `enter_condition` | state | `State.EnterConditions` | condition |
| `consideration` | state | `State.Considerations` | consideration |
| `transition_condition` | transition_id (state selector optional) | `Transition.Conditions` | condition |
| `global_task` | none | `EditorData.GlobalTasks` | task |
| `evaluator` | none | `EditorData.Evaluators` | evaluator |

A state slot without a state selector is refused: it never defaults to the root.

`class` is a native node struct path, a concrete native class deriving the slot's `UStateTree*BlueprintBase`, or a Blueprint generated class (`..._C`) deriving it. Structs without instance data (the engine base structs) and abstract, deprecated, superseded or transient (skeleton) classes are refused: the compiler rejects the former and the latter cannot be saved. Classes are wrapped in the engine wrapper node and the instance object is outered to the state (editor data for global tasks and evaluators), as `FixObjectNodes` expects.

`index`: add inserts at 0..Num (default end). move gives the final position in the destination array (default end). `single_task` takes no index.

`new_slot` defaults to the current slot, the owner to the current owner when the new slot takes the same owner kind. A move must request at least one of `index`, `new_slot` or a new owner. Only slots with the same node base are compatible.

## Rules

1. **Schema restrictions are enforced up front.** `UStateTreeEditorSchema::Validate` (run by every compile) silently empties disallowed arrays, so: `task` needs `AllowMultipleTasks()`, `single_task` needs it false (and empty), `evaluator` needs `AllowEvaluators()`, `enter_condition` needs `AllowEnterConditions()`, `consideration` needs `AllowUtilityConsiderations()`. The schema's `IsStructAllowed` (struct nodes) / `IsClassAllowed` (class nodes) gate the node type (add only; a move keeps the type). `single_task` is named after its state (engine rule), so `name` is refused there. Tasks are accepted only on `State` and `Subtree` states: the editor hides and later drops tasks on group and linked states.
2. **No silent binding loss.** `remove_node` removes exactly the bindings whose source or target is the node (its task-completion ID included) plus, transitively, the inputs of property functions owned by those removed bindings; all are reported in `removed_bindings`. `move_node` removes none, and refuses (`VERIFICATION_FAILED`, `inaccessible_bindings`) a move that makes a binding source no longer accessible to its target.
3. **Compile is verified and never destructive.** With `compile:true`, if the edited tree still holds anything the compiler's validation would delete (schema-disallowed nodes, bindings with an unresolvable or duplicate target) the call is refused before compiling (`compile_would_discard`). A compile error, or a node or binding count different from the planned one, rolls the call back. The recovery compile is skipped (`recovery_compile: skipped`) when it would delete restored content. Without a compile the tree is marked modified so PIE and cook recompile it.
4. **Guards.** `expected_fingerprint` is required on all three (the issue sketch marks it optional for move; its Behaviour section requires it for mutations). Quarantine is consulted first. `NOT_AVAILABLE` before UE 5.8, like `replace_node` (binding shims).
5. **One transaction per call**, so editor undo reverts one call. A failed phase restores a snapshot of every node array and the binding array, verifies it by content, and quarantines the asset if that verification fails.

Moving between owners duplicates the instance object (and instanced subobjects held by the node structs) into the new owner; the node ID is kept, so bindings survive.

## Capability index

The three commands pushed the `core.capabilities` text index past its 16,000-character budget. Following issue 432 (compact losslessly, keep the budget), adjacent commands that require the same params now share one `a|b params` line.

## Responses

All three: `asset_path`, `node_id`, `slot`, `owner_state_id`, `owner_state_path`, `transition_id` (transition conditions), `index`, `name`, `node_type {kind, struct_path|class_path, is_blueprint}`, `dry_run`, `applied`, `compile_status` (`not_run|success`), `compile?`, `saved`, `validation`, `fingerprint`. `remove_node` adds `removed_bindings[]`; `move_node` adds `previous {slot, owner_state_path, index}`. An add dry run has `node_id: null`.

`dump_tree(include_nodes=true)` adds top-level `evaluators`, `global_tasks` and a `conditions` array on each transition. Additive.

## Acceptance ledger

| Criterion | Proof |
|---|---|
| Create asset, add native task, set properties, compile, dump lists it, remove, compile; removal removes bindings | `Cortex.StateTree.NodeEdit.BuildFromScratch`, `.Remove`, MCP smoke |
| Enter condition, transition condition, consideration, global task, evaluator appear in `dump_tree` under the right owner/slot | `.BuildFromScratch` |
| Blueprint task/condition/evaluator: wrapper instance, editable, compiles | `.BlueprintNodes` |
| Move reorders and compiled tree matches; cross-state move | `.Move` |
| Stale fingerprint refused, dry run inert, undo reverts one call, failed compile leaves tree unchanged | `.Refusals`, `.Remove` |
| `set_node_properties`, `get_node_bindings` work with the returned ID | `.BuildFromScratch`, `.BlueprintNodes`, MCP smoke |
