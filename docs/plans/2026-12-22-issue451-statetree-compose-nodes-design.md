# statetree_compose: nodes, bindings, aliases, preflight (issue 451) - design

## Problem

`statetree_compose` sends only state and transition commands. Tasks, conditions, bindings and node removals need one
`statetree_cmd` call each, with its own fingerprint round trip.

A source-confirmed defect sits on the same path: `UEConnection.send_command` raises `UECommandError` on a refused command, but
the composite only checks for a returned `success: false`. In production a failed step therefore skips the create-mode cleanup
and the step report.

## Surface

New arguments: `nodes`, `bindings`, `node_removals`, `dry_run`. `transitions[]` and `nodes[]` items accept `alias`. Everything
else is unchanged (`asset_path`, `mode`, `schema_class`, `expected_fingerprint`, `validate`, `compile`, `save`).

```
nodes:         [{slot, class, alias?, name?, index?, properties?, owner_ref? | state_id? | state_path? | transition_id?}]
bindings:      [{to_ref, to_path, from_ref?, from_path?, kind?, completion?, to_struct_part?, from_struct_part?}]
node_removals: [{node_id}]
```

- `owner_ref`: a transition alias or id for `transition_condition`; a state path or id for state slots; absent for tree slots.
- `bindings`: `to_ref` is a node alias/id or a transition alias/id. `kind` (default `node`) is the native `source.kind`;
  `from_ref` is a node alias/id (`node`), a state path/id (`state_parameter`), a context name (`context`), absent
  (`tree_parameter`).
- `properties` becomes a `set_node_properties` step after the node's `add_node`.
- Unknown keys in `nodes`/`bindings`/`node_removals` items are refused (a per-node `dry_run` included: use the top-level one),
  as is `dry_run` in the params of the six node/binding operations: a skipped step would leave later aliases without an id.
- Explicit `operations` additionally accept `add_node`, `move_node`, `remove_node`, `set_node_properties`, `add_binding`,
  `remove_binding`.

## Order

`operations` -> `node_removals` -> `removals` -> `states` -> `transitions` -> `nodes` -> `bindings` -> validate -> compile -> save.

The issue sketch lists transitions after nodes and bindings. That order cannot work: a transition condition and an `OnDelegate`
listener binding need their transition first. Removals stay ahead of additions, as before.

## Aliases

One namespace for node and transition aliases, declared in `nodes[].alias`, `transitions[].alias`, or the `params.alias` of an
explicit `add_node`/`add_transition`. An alias is an identifier (`[A-Za-z_][A-Za-z0-9_]*`) that is not a GUID; declaring one
twice is refused. It is usable by any later step, wherever that step takes a `node_id` or `transition_id`. Using it before its
step is refused in preflight. The reply maps `aliases: {alias: id}`.

## Preflight (before any write)

A planned-tree model (states with parent and type, transitions, nodes) is seeded from `dump_tree` (update) or the single root
state (create, `root_name` or `Root`), and every planned step is checked and applied to it in order: state and transition
selectors, node/transition references, slot names, slot-owner kind, task slots only on `State`/`Subtree` states, one
`single_task` without `name`/`index`, index bounds, a transition target, `remove_state` on the root or on a parent without
`remove_children`, binding kinds and endpoint shapes. This also fixes the old preflight refusing a parent
state created earlier in the same call.

Selectors are matched as the native commands match them: paths, ids, transition ids, slot names and state types ignore case,
node ids take any GUID format, state types may be qualified, and an omitted state selector means the first root state.

Node classes and schema slot rules need the engine, so a read-only command is added:

```
statetree.describe_node_class {slot, class?, schema_class? | asset_path?}   (exactly one of the last two)
  -> {slot, class, node_type, instance_properties[], node_properties[]}
```

It reuses `add_node`'s type resolution (class, slot base, schema `Allow*` and `IsStructAllowed`/`IsClassAllowed`), so both
refuse the same input with the same error. `NOT_AVAILABLE` below UE 5.8, like `add_node`. It is called once per distinct
(slot, class), with `schema_class` in create mode and `asset_path` in update mode. Without `class` it checks only the schema
slot, which is what moving an existing node into another slot needs.

For endpoints that are nodes planned in this call, the first segment of each binding path (index stripped) must name a property
the command reported for the chosen `struct_part` (either part when omitted), and each `properties` key an instance property
(case-insensitive, as `FName`). Core-redirected old names are therefore refused for new nodes. Deeper segments, types,
accessibility and references to existing nodes' properties stay with the native step.

`dry_run: true` stops after preflight and returns the planned steps (`dry_run_mode: "static"`, `applied: false`). In create mode
it also calls `statetree.create_asset {dry_run: true}` (new parameter), which runs the path, existence and schema checks only.

## Atomicity

- Mutating steps are sent once (`send_command_once`): a replay after a lost connection would report an applied step as refused.
- Create: any refused step (compile failure included) deletes the created asset, with the fingerprint the refusal reports; a
  stale refusal of the delete is retried once with `current_fingerprint`. A response timeout or lost connection does not delete:
  the queued command may still run, so the reply says the asset was left.
- Update: native commands are one transaction each and there is no cross-command rollback (as in the other composites). The
  failure reply lists `committed_steps` (index, command, alias, id). Some state and transition commands change the tree before
  refusing a bad value, so `failed_step.outcome` is derived from a fresh fingerprint: `not_applied`, `partially_applied` or
  `unknown`. `saved` says whether any step persisted the package.

A `remove_binding` of an absent id still honours `save`/`compile`, so a no-op last step does not leave earlier edits unsaved.

## Reply

Success adds `aliases` and `saved`; `completed_steps`, `total_steps`, `operations_executed`, `validation`, `compile`,
`fingerprint` as before. Failure adds `aliases`, `committed_steps`, `saved`.

## Not in scope

`replace_node` inside compose, parameter creation, transition depth (453), cross-command rollback.

## Acceptance ledger

| Criterion | Proof |
|---|---|
| One create call: states, native task, enter condition, transition, transition condition, binding; validate, compile, save; reply maps aliases | Python unit test; live editor run |
| Same tree as step by step (`dump_tree include_nodes` + `get_node_bindings`, IDs normalised) | live editor run |
| Unknown alias, unknown class, invalid slot/owner refused with no asset / no mutation | Python unit tests; `Cortex.StateTree.NodeEdit.DescribeClass`; live editor run |
| Stale fingerprint refuses before the first step; compile failure in create mode cleans up | Python unit tests; live editor run |
| State/transition-only calls unchanged | existing `test_statetree_composites.py` |
