# StateTree transition depth (UnrealCortex #453)

## Scope

`statetree.add_transition` and `statetree.set_transition_properties` author the whole `FStateTreeTransition`; `get_state`,
`dump_tree` and both mutation replies read it back. Owner: `CortexStateTree` (+ `statetree_compose` preflight, toolkit docs).

## Parameters

Top level for `add_transition`, inside `properties` for `set_transition_properties`:

| Param | Shape | Engine | Patch rule |
|---|---|---|---|
| `trigger`, `event_tag`, `priority`, `enabled` | existing | 5.6+ | `add_transition` now honors `enabled` |
| `target` | `{kind, state_id?|state_path?}` | 5.6+ (`parent`, `next_parent`, `next_selectable_parent` exist from 5.8) | replaces the link |
| `target_state_id/path` | legacy | 5.6+ | same as `target {kind: goto}` |
| `required_event` | `{payload_struct?: path or "", consume_on_select?: bool}` | 5.6+ | absent fields keep the stored value |
| `delay` | `{enabled?: bool = true, duration?, random_variance?}` | 5.6+ | absent numbers keep the stored value |
| `delegate` | the `source` object of `add_binding` (`{kind: "node", node_id, property_path | completion}`) | 5.8+ | replaces the listener binding |
| `reactivate_target_state` | `Default`, `ForceChanged`, `ForceSustained` | 5.8+ | |
| `payloads` | `[{struct, data?}]` | 5.9+ | replaces the array; `[]` clears |

`kind` is the snake_case or engine name of `EStateTreeTransitionType` (`goto` = `GotoState`): `none`, `succeeded`, `failed`,
`goto`, `parent`, `next_state`, `next_selectable_state`, `next_parent`, `next_selectable_parent`. `NotSet` and hidden entries
are refused.

A param the engine version lacks returns `NOT_AVAILABLE`.

## Refusals (checked before any write)

- `target` together with `target_state_id/path`; `goto` without exactly one selector; any other kind with a selector;
  `add_transition` with neither.
- Unknown keys inside `target`, `required_event`, `delay`, a payload entry.
- `required_event` when the resulting trigger is not `OnEvent`; unknown `payload_struct`.
- `delegate` when the resulting trigger is not `OnDelegate`; a resulting `OnDelegate` trigger set by this call with no
  `delegate` and no stored listener binding. A listener source follows every `add_binding` rule (node source, dispatcher type,
  accessibility).
- `delay` enabled on a completion trigger (`OnStateCompleted`, `OnStateSucceeded`, `OnStateFailed`; the compiler discards it);
  `duration`/`random_variance` outside the editor's 0..25 or non-numeric.
- A payload struct that is not a concrete `FStateTreeTransitionPayloadBase` child; `data` with an unknown or unconvertible
  field; two payloads of one struct unless its `Resolve` keeps both; a payload struct with instanced object properties
  (both compiler errors).
- A resulting transition the compiler always rejects, when the call touches the fields involved: target `none` on a
  completion trigger; `OnEvent` with neither tag nor payload struct.
- A change that breaks a stored binding that resolved before (for example replacing an `OnEvent` payload struct that
  conditions read, or moving off `OnEvent`). Each binding's source resolution is compared before and after, because the
  engine's validation pass ignores source paths by default; the drop count covers targets. The reply lists the
  `binding_id`s and nothing changes.

Editor parity: switching to a completion trigger clears `bDelayTransition`. Switching away from `OnDelegate`/`OnEvent` keeps
the stored listener/required event (the compiler ignores them), and the readback still reports them.

## Readback (per transition)

Existing fields plus `target {kind, state_id, state_path}`, `delay {enabled, duration, random_variance}`,
`required_event {tag, payload_struct, consume_on_select}`, `delegate` (`null` or the stored binding as `get_node_bindings`
reports it, with `binding_id`), `reactivate_target_state` (5.8+), `payloads` (5.9+). Conditions stay under `include_nodes`,
listed by node id. Mutation replies carry `transition` with this object, conditions included.

## Atomicity

The patch is applied to a copy of the transition; the copy is assigned only after every check passed. The listener binding
is planned after the copy is in place (accessibility is computed from the stored transition); a refusal restores the previous
transition (or removes the added one), cancels the transaction and restores the dirty flag. `compile:true` keeps the existing
transition-command behaviour (a failed compile returns `CompileFailed`, the edit stays).

## statetree_compose

Compose orders transitions before nodes, so a listener source created in the same call cannot be given inline. Preflight
rewrites: an `OnDelegate` step without `delegate` that a later `bindings[]`/`add_binding` step targets is written as a
disabled `OnTick` transition (which allows every other field, `delay` and target `none` included, and stays inert if a later
step of an update fails), and that binding step becomes
`set_transition_properties {trigger: "OnDelegate", delegate: <source>, enabled: <requested or stored>}` keeping its own
`save`/`compile`/`expected_fingerprint`. Without such a step, and without a stored listener in
`dump_tree`, preflight refuses before writing. Preflight also accepts `target {kind}`, checks its state selector, asks
`dump_tree` for nodes when a step carries `delegate`, and resolves aliases inside `delegate`.

## Issue points not implemented as written

- "Bound to a context dispatcher": the compiler builds dispatchers only from node data (and, behind a CVar, global
  parameters); `add_binding` already refuses other sources. Listeners bind to task, global task or evaluator dispatchers.
- `delegate.listener_name`: the engine listener has no name; it is identified by the binding.
- Reactivation names `default|only_when_changed|always` do not exist; the engine enum names are used.
- Inline condition specs in `add_transition` (optional in the issue): `statetree_compose` `nodes[]` with `owner_ref` covers it.
