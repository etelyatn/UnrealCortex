# Issue 368 implementation guide: restart starting state and target handling

Design: [2026-12-11-issue368-editor-restart-starting-state-design.md](2026-12-11-issue368-editor-restart-starting-state-design.md).

## Files

| File | Change |
|---|---|
| `MCP/src/cortex_mcp/tcp_client.py` | public `refresh_target()` (rename of `_refresh_discovered_target`), new `drop_target()`, `connect()` resolves `port = 0` when a required rediscovery finds nothing, `_validate_project` messages name the second editor |
| `MCP/src/tools/editor/composites.py` | `state: ready` on success; `_starting_result()` for a live relaunch without verification; `drop_target()` before relaunch; `refresh_target()` before deciding there is no editor; refusal for "nothing live" |
| `MCP/src/cortex_mcp/tools/standalone/editor.py` | `editor_restart` description: `ready`/`starting`, poll handle, one project per server |
| `MCP/tests/test_editor_lifecycle.py` | timeout/probe-failure starting results, success `state`, no-live-editor refusal, `drop_target` ordering |
| `MCP/tests/test_tcp_client.py` | stale-port refusal, `drop_target` semantics, explicit-port pin |
| `README.md`, `docs/plans`, `docs/verification` | contract + evidence |
| parent `docs/systems/python-mcp.md`, `docs/systems/cortex-editor.md` | discovery/restart contract |
| cortex-toolkit `skills/cortex-editor/SKILL.md`, `resources/mcp-tool-reference.md` | agent workflow for `starting` |

## Order

1. **Red.** In `test_tcp_client.py`: `connect()` raises "No running Unreal Editor found" and leaves `port == 0` when `_needs_rediscovery` is set and `_discover_port()` returns `None` (assert no socket is created); `drop_target()` clears pid/project/port and arms rediscovery, then `connect()` follows the next live port file; `drop_target()` keeps an explicit port. In `test_editor_lifecycle.py`: rewrite the timeout case to assert the `starting` result (no `_error`, `state`, `editor_pid`, `port_file`, `editor_running`, `launch_attempts`, `drop_target` called before launch); add the probe-not-answering case; assert `state: "ready"` on the verified path; assert a restart with no live editor refuses without launching (set `refresh_target.return_value = False` on the spec'd mocks).
2. **Green.** `UEConnection`: rename `_refresh_discovered_target` -> `refresh_target` (update both internal callers), add `drop_target`, set `port = 0` when the required rediscovery fails in `connect()`. `composites.py`: compute `expected_project` once, add `_starting_result`, replace the timeout failure branch, split the probe exception branch on `editor_running`, call `drop_target()` before the launch loop and `refresh_target()` when no pid is known, and add the no-live-editor refusal.
3. **Refactor.** Keep `canonical_failure` as the only failure shape; no duplicate JSON builders.
4. **Docs.** Plugin README, `editor_restart` description, parent system docs, verification report; then the toolkit skill and MCP reference, which must describe the same states.
5. **Version.** Patch bump in each shipping repository as its own commit after verification.

## Invariants

- `state` appears on both restart outcomes; failures never carry it and keep `success: false` + `_error`.
- `port_file` is derived from the launched pid, never from discovery, so it names the file the caller waits for.
- A `starting` result never retargets the connection: the next command re-discovers, and an explicit port is never silently changed.
- `drop_target` is the only place that forgets a verified target; `retarget` keeps its pin semantics.
- The refusal for "nothing live" runs before `core.shutdown` and before `psutil`/launch side effects.

## Risks

- Rediscovery is now mandatory after any recorded drop instead of falling back to the last port. An editor whose port file is unreadable is reported as not running instead of being dialed blindly; the message names `CORTEX_PROJECT_DIR` and `Saved/`.
- The harness mocks `UEConnection` with `spec`, so `refresh_target`/`drop_target` must exist on the real class before tests can pass (red step asserts the new behavior, not the attribute).
- The live `timeout: 1` restart is genuinely disruptive to the running editor; `force: false` keeps unsaved work safe (refusal instead of discard).
