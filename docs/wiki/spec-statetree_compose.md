---
domains: statetree
---
# statetree_compose

```text
Create or update a StateTree asset: states, transitions, nodes and property bindings.

mode='create' builds a new asset and requires schema_class (root state: root_name, default
'Root'); mode='update' requires expected_fingerprint, the initial stale-write guard,
refreshed after each step. validate/compile/save gate the trailing steps.

Shorthands: states / transitions (add_state / add_transition params), removals
({states, transitions}), node_removals ([{node_id}]), and
nodes: [{slot, class, alias?, name?, index?, properties?, owner_ref? | state_id? |
state_path? | transition_id?}] - owner_ref is a transition alias or id for
transition_condition, a state path or id for state slots, absent for global_task and
evaluator; properties become set_node_properties.
bindings: [{to_ref, to_path, from_ref?, from_path?, kind?, completion?, to_struct_part?,
from_struct_part?}] - to_ref is a node or transition; kind is node (default, from_ref is a
node), state_parameter (from_ref is a state), tree_parameter (no from_ref) or context
(from_ref is the context name, optional).
operations: [{command, params}] for any supported command, move_node and remove_binding
included.

Order: operations, node_removals, removals, states, transitions, nodes, bindings,
validate, compile. transitions[], nodes[] and add_node/add_transition operations accept
alias; later steps use it wherever a node_id or transition_id goes, and the reply maps
aliases to ids.
An OnDelegate transition takes its listener from delegate (a node source, existing node)
or from a bindings[] entry targeting its DelegateListener.

Preflight runs before any write: selectors, references, slots, owners, node classes and
schema slot rules (statetree.describe_node_class), and the first property name of paths on
planned nodes. Types and accessibility are checked by the step itself. dry_run=true stops
after preflight and returns the planned steps. Node classes and bindings need UE 5.8+.

A failed step in create mode deletes the asset (not after a lost response). Update mode has
no cross-step rollback: the failure lists committed_steps, failed_step.outcome and saved.
```
