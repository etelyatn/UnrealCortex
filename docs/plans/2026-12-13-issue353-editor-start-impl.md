# Issue 353 implementation plan

1. `MCP/src/tools/editor/composites.py`: extract the launch + verify phases of `do_restart_editor` into
   `_launch_and_verify(mode=...)` (restart output unchanged); add `do_start_editor` and the `start_editor` composite.
2. `MCP/src/cortex_mcp/tools/standalone/editor.py`: register `editor_start`; add it to the `ui`, `blueprint` and `data`
   toolsets in `capabilities.py` next to `editor_restart`.
3. `MCP/tests/test_editor_lifecycle.py`: `TestStartEditor` (launch + pinned probe, map argument and its refusal,
   live-editor refusal, stale port file ignored, zero/several `.uproject`, unresolvable engine, alive-but-unverified,
   dies on launch, wrong project); existing restart tests stay green unchanged.
4. Verify with a live start against the sandbox project; toolkit docs and surface re-pin; patch bump.
