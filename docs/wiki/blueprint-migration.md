---
domains: blueprint
---
# Blueprint to C++

## Use it for
Moving logic of an existing Blueprint into a C++ parent. No command writes C++: you do.

## Decide what moves
Move rules, state, math and per-frame logic. Keep designer content in the Blueprint: assets,
tuning values, cosmetic timelines and UI layout.

## Order
1. `blueprint.analyze_for_migration {asset_path}` and `blueprint.find_variable_references`.
2. `blueprint.export_snapshot {asset_path, out_path}` before any C++ that declares a same-named
   member: on load the engine adopts the variable and the saved default is gone.
3. Commit or copy the `.uasset`. Write the C++ parent. Get the person's approval for the plan.
4. Build with the editor closed, then `editor_start`. `editor.live_coding_compile` covers function
   bodies only, not new UPROPERTY or UCLASS.
5. `blueprint.reparent {asset_path, new_parent, dry_run: true}`, then apply with the returned
   fingerprint.
6. `blueprint.adopt_native_member` and `adopt_scs_into_native` move variables and components and
   retarget nodes. Do not remove members first: that loses settings.
7. Remove replaced graphs with `remove_graph` or `cleanup_migration`.
8. `compile`, `save`, `export_snapshot` again, `compare_snapshots`.
9. `recompile_dependents`, then save its `dirty_packages`.

## Traps
- `cleanup_migration` saves by default: pass `save: false` with every dry run.
- Each guarded command takes the fingerprint from its own dry run, not the graph authoring one.
- Reparent the original in place. Do not duplicate and swap names: `rename` moves referencers and
  leaves a redirector.
- `remove_scs_component` writes to disk at once and promotes the children.
- Struct or enum replacement: `data.plan_type_replacement`, then `verify_type_replacement`.

## Verify
Compile the Blueprint and its dependents, then play the changed behaviour: [playtest](playtest.md).
