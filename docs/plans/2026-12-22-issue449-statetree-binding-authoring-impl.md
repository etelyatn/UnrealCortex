# Issue 449 implementation guide

Design: `2026-12-22-issue449-statetree-binding-authoring-design.md`.

## Files

| File | Change |
|---|---|
| `CortexStateTree/Private/Operations/CortexSTEditApply.{h,cpp}` | Move the transaction/apply/recover machinery and `asset_path`/fingerprint/compile/save opening out of `CortexSTNodeEditOps.cpp`; node edits and binding edits share it. No behaviour change. |
| `CortexStateTree/Private/Operations/CortexSTBindingEditOps.{h,cpp}` | `AddBinding`, `RemoveBinding`; body under `CORTEXST_HAS_NODE_BINDINGS`, `NOT_AVAILABLE` otherwise. |
| `CortexStateTree/Private/Operations/CortexSTBindingOps.{h,cpp}` | `binding_id`, `kind`, transition owner; export the single-binding JSON and id helpers to the edit ops and `dump_tree`. |
| `CortexStateTree/Private/CortexStateTreeCommandHandler.cpp` | Dispatch and command metadata. |
| `CortexStateTree/Private/Operations/CortexSTInspectOps.cpp` | `dump_tree include_nodes` adds `bindings`. |
| `Private/Tests/CortexStateTreeBindingEditTest.cpp`, migration test types | Tests; a task with a dispatcher and a listener. |
| `MCP/tests/fixtures/capabilities_cache_full.json`, `_fallback_generated.py`, router/capability tests | Regenerated surface. |
| `README.md`, `docs/verification/2026-12-22-issue449.md` | User-facing note and evidence. |
| `cortex-toolkit` | StateTree skill and resource guides. |

## Order

1. Red tests (`Cortex.StateTree.Binding.*`) through the public command handler.
2. Extract `CortexSTEditApply`.
3. Binding edit ops, readback fields, handler.
4. Python surface, docs, toolkit.
5. Build, `Cortex.StateTree+`, Python unit tests, clang gate, live editor/PIE smoke.

## Risks

- The shared apply path is refactored: `Cortex.StateTree.NodeEdit+` must stay green.
- `FPropertyBindingBindingCollection::AddBinding` removes the exact target before adding; rollback restores the captured array.
- Compiler-side validation can still reject a binding the editor rules accept; `compile:true` rolls back and reports it.
