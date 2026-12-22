# StateTree node authoring (issue 447) - implementation plan

Design: `2026-12-22-issue447-statetree-node-authoring-design.md`. All paths under `Source/CortexStateTree/Private/`.

1. **Red.** `Tests/CortexStateTreeNodeEditTest.cpp` drives the public command handler for the acceptance rows; `Tests/CortexStateTreeTestSchema.h` gains a schema that disallows multiple tasks and evaluators. Run: commands answer `UNKNOWN_COMMAND`.
2. **Shared node helpers.** Move from `Operations/CortexSTReplaceNodeOps.cpp` into `CortexSTNodeTypes.{h,cpp}`: slot base struct/class, struct/class lookup (now guarded by package existence), wrapper class assignment, editor-node content comparison. `replace_node` uses them; behaviour unchanged.
3. **Transition resolver.** Expose the existing `ResolveTransition` from `Operations/CortexSTTransitionOps` (no second transition-ID parser).
4. **Compat** (`CortexSTCompat.h`): property-function node ID on `FBindingInfo`; accessible-struct query; the existing journal restore doubles as the binding-array writer for removal.
5. **Ops.** `Operations/CortexSTNodeEditOps.{h,cpp}`: plan (pure) then snapshot, transaction, mutate, verify, compile, save, single recovery route. Register in `CortexStateTreeCommandHandler.cpp`.
6. **Inspection.** `CortexSTTypes.cpp` / `Operations/CortexSTInspectOps.cpp`: evaluators, global tasks, transition conditions under `include_nodes`.
7. **MCP.** Regenerate `_fallback_generated.py` and the capabilities fixture from the live editor; update the statetree domain note; python tests.
8. **Verify.** Build, `Cortex.StateTree+`, clang syntax gate, python suite, actual MCP smoke on a disposable asset.
9. **Docs/sync/release.** Verification report, README, cortex-toolkit StateTree guides, patch bump, parent `docs/systems/cortex-statetree.md`.

## Risks

| Risk | Handling |
|---|---|
| Compile silently wipes schema-disallowed nodes | Refused before mutation; node count checked after compile |
| Rollback leaves instance object under the wrong outer | Cross-owner move duplicates; the original object is never renamed |
| Recovery compile fails because the tree was already broken | Reported (`recovery_compile`), not a quarantine reason; quarantine only on content mismatch (same as `set_node_properties`) |
| Older engines (5.6/5.7) | Commands refuse; 5.8-only calls stay behind compat |
