# StateTree binding authoring: add_binding, remove_binding (issue 449) - design

## Problem

Cortex reads editor property bindings (`get_node_bindings`) and writes literal node values, but cannot create or remove a binding. A node added by `add_node` can only hold literals.

## Scope

In: `statetree.add_binding`, `statetree.remove_binding`; `binding_id` and `kind` in `get_node_bindings`; a compact `bindings` list in `dump_tree include_nodes`; delegate bindings (dispatcher -> listener property, dispatcher -> `OnDelegate` transition, task completion -> listener).

Out: output bindings (Output property -> parameter; refused), property-function bindings (creation), state/root parameter creation, `statetree_compose` binding steps (issue 451).

## Commands

```
statetree.add_binding {asset_path,
    target: {node_id | transition_id, property_path, struct_part?},
    source: {kind: node|state_parameter|tree_parameter|context,
             node_id?, struct_part?, state_id?|state_path?, context_name?, property_path?, completion?},
    expected_fingerprint, dry_run?, compile?, save?}
statetree.remove_binding {asset_path, binding_id, expected_fingerprint, dry_run?, compile?, save?}
```

`compile`, `save`, `dry_run` default false, as in the node commands. `compile` is additive to the issue sketch.

| source.kind | owner selector | property_path |
|---|---|---|
| `node` | `node_id` | required; omitted with `completion` |
| `state_parameter` | `state_id` or `state_path` | parameter name, optionally nested |
| `tree_parameter` | none | parameter name, optionally nested |
| `context` | `context_name` (optional when the schema has one context struct) | optional; empty binds the context object itself |

`completion` (`Succeeds|Fails|Completes`) uses the engine's task-completion dispatcher: source is a task, target must be a delegate listener.

`struct_part` (`instance|node_struct`, the readback `owner.struct_part`) picks the node's instance data or its node struct. Omitted: instance data, or the node struct when the first segment is not an instance member.

Paths use the syntax `get_node_bindings` reports: dot-separated property names with `[i]` array indices, relative to the owning struct. Context paths are relative to the context struct named by `context_name` (the readback `source.owner.name`), so `Actor->LightComponent.Intensity` is `{context_name: "Actor", property_path: "LightComponent.Intensity"}`.

`target.transition_id` accepts only `property_path: "DelegateListener"` on a transition whose trigger includes `OnDelegate`.

## Validation (all before any write)

Both sides fail with the same structured details: `side` (`source|target`), `path`, `struct_id`, `reason`, and `available` (property or context names at the failing level, when known).

1. Target path parses, is non-empty and resolves. A node-struct member is accepted only when it is a delegate listener or property reference (compiler rule `ValidateBindingOnNode`). Resolved segments are rewritten to the property's `FName` and instance struct, so one property has one path and one id.
2. Target usage follows the editor (`FStateTreeBindingExtension::CanBindToProperty`): `Input`/`Context` properties bind only at the root (one segment); `Output` is refused; every segment must be editable; members of a listener, dispatcher or reference struct cannot be targeted.
3. A target that contains, or is contained by, another bound target (`Foo` and `Foo.A`, `Arr` and `Arr[0]`) is refused with that binding's id: the engine silently deletes one of the two on load (`RemoveInvalidBindings`).
4. Source struct must be one of `GetBindableStructs(target)` (the compiler's accessibility rule): `INVALID_OPERATION` otherwise. A listener takes dispatchers of nodes only: the compiler does not compile context, subtree-parameter or (by default) tree-parameter dispatchers.
5. Source path resolves; every segment is editable or Blueprint-visible. A node-struct member is a source only when it is a dispatcher or property reference (`IsNodeStructEligibleForBinding`).
6. Inputs the engine would crash on or misread are refused before resolution or write: segments that are not `Name`/`Name[digits]` or reach `NAME_SIZE`; paths entering an `FInstancedStructContainer`; `[0]` on a scalar; a target through an object that is not a set, instanced subobject; an empty state selector.
7. Types: static-array dimensions must match; listener <- dispatcher only; dispatcher feeds only listeners; `FStateTreePropertyRef`, `FStateTreeStructRef` and `FStateTreeAnyEnum` targets follow the engine's editor rules; an empty source path needs a same-type struct or compatible object class; otherwise `UE::PropertyBinding::GetPropertyCompatibility`. Failure is `TYPE_MISMATCH`.

## Binding identity

The engine stores no binding ID; it allows one binding per exact target path. `binding_id` is `<target struct GUID>:<target path>`. It is stable across edits, compile, save/load, reorder and `replace_node` without a rename. A `property_map` rename changes the target path, so it changes the id of that binding (target side only; a renamed source keeps the id). Implicit context entries have `binding_id: null`.

## Apply, replace and remove

- One `FScopedTransaction` per call. The node-command apply path (snapshot of node arrays and bindings, compile preflight, readback, rollback, quarantine) is shared, not duplicated.
- Binding a target that is already bound replaces it, as the editor does; the response reports `replaced_binding`.
- The target's owning state is part of the transaction, and the target node's `OnBindingChanged` hook runs, as the Details panel does (enum conditions take their enum type from it). One undo reverts both.
- `remove_binding` of an id that is not stored succeeds with `applied: false, removed: false` (safe retry). A malformed id is `INVALID_FIELD`.
- Removing or replacing a property-function binding also removes, transitively, the function's input bindings and reports them.
- Binding never reallocates node instance data; responses state `instance_data_reallocation: false`.
- `NOT_AVAILABLE` before UE 5.8.

## Responses

`add_binding`: `asset_path`, `binding_id` (planned id on dry run), `kind`, `source_path`, `target_path`, `binding` (the `get_node_bindings` binding object; on dry run the planned one), `replaced_binding?`, `instance_data_reallocation`, `dry_run`, `applied`, `compile_status`, `compile?`, `saved`, `validation`, `fingerprint`.

`remove_binding`: same envelope with `removed` and `binding` (the removed one). Both commands report `removed_function_inputs[]`.

`get_node_bindings` binding objects gain `binding_id` and `kind` (`node|state_parameter|tree_parameter|context|property_function|unknown`, the `source.kind` vocabulary); a target transition owner reports `kind: transition`. `replace_node` needs no change: it already rewrites stored bindings.

## Acceptance ledger

| Criterion | Proof |
|---|---|
| Task property bound to a context property; compiles; runtime behaviour follows the context value; readback and dump list it | `Cortex.StateTree.Binding.Context`, `.Runtime`, live PIE smoke |
| Parameter and node-output sources validate and compile; invalid source/target refused before mutation with a path error | `.Sources`, `.Refusals` |
| `remove_binding` by id restores the literal; stale fingerprint refused | `.Remove` |
| `replace_node property_map` rewrites added bindings | `.ReplaceNode` |
| `dry_run` changes nothing; one-step undo | `.Sources`, `.Remove` |
| Delegate bindings authorable | `.Delegates` |
