# statetree_compose nodes and bindings (issue 451) - implementation

Design: `2026-12-22-issue451-statetree-compose-nodes-design.md`.

1. **Red** `MCP/tests/test_statetree_composites.py`: full create with aliases; preflight refusals (unknown alias, alias used
   early, unknown class, slot/owner mismatch, planned property typo) send no mutation; `UECommandError` from a step deletes the
   asset in create mode and reports `committed_steps` in update mode; timeout leaves the asset; dry run; stale fingerprint.
2. **Native** `CortexSTNodeEditOps`: move `AddNode`'s type resolution into a helper, add `DescribeNodeClass`; register
   `describe_node_class` in `CortexStateTreeCommandHandler`; `create_asset` gains `dry_run`. Red/green test in `CortexStateTreeNodeEditTest.cpp`
   (`Cortex.StateTree.NodeEdit.DescribeClass`): accepts native and Blueprint classes, reports properties; refuses unknown class,
   wrong slot base, schema-disallowed slot and class, both or neither of `schema_class`/`asset_path`, as `add_node` does.
3. **Python** `MCP/src/tools/statetree/preflight.py`: operation synthesis, alias rules, planned-tree model, class checks.
   `composites.py`: ordering, alias substitution, step execution, `UECommandError`/`ConnectionError` handling, reply fields.
   Wrapper `cortex_mcp/tools/composites/statetree.py`: new arguments, description.
4. **Surface:** tool guide, capability fixture and `_fallback_generated.py`, signature snapshot, README.
5. **Verify:** build, `Cortex.StateTree+`, `Cortex.Core+`, clang syntax gate, Python suite, live editor smoke of the ledger.
6. **Toolkit:** `cortex-statetree` skill, StateTree resources and surface fixture (`cortex-sync-toolkit`), separate PR.
7. Patch version bump per repository, after verification.
