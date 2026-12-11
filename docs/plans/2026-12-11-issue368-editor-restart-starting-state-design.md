# Issue 368 design: `editor_restart` reports a starting editor and never dials a dead port

**Request:** [UnrealCortex#368](https://github.com/etelyatn/UnrealCortex/issues/368). Three symptoms of one restart on a cold boot with a large shader cache:

1. The refusal path is correct (`UNSAVED_CHANGES` before shutdown, full `dirty_packages`).
2. The success path reports a false negative: `editor_restart {"force": true, "timeout": 240}` returned `success: false` / `INVALID_OPERATION` / `launch: "timeout"` / `editor_running: true` while the relaunched editor became healthy 1-2 minutes later. The caller got no handle to poll.
3. During that boot window an `editor_cmd` call failed with `CONNECTION_ERROR: Connected to the editor of '<other project>.uproject' but this server is configured for '<configured project>'`, and it self-corrected once boot finished.

Environment: Cortex MCP 0.4.64, UE 5.9.

## Root causes

**1. The restart deadline is spent as "failure".** `do_restart_editor` waits for the launched process's own `Saved/CortexPort-{pid}.txt` until the whole-restart `timeout` expires. A cold boot that compiles shaders publishes the port file after that budget. The code then falls into its failure branch even though the launched process is alive, and the result (`INVALID_OPERATION`) carries no poll handle.

**2. The shared connection keeps the dead editor's port.** Phase 1 calls `connection.disconnect()`, which closes the socket but leaves `port` at the old editor's port and `_needs_rediscovery` false (`UEConnection.disconnect` touches neither). The next command therefore dials the old port *blind*, before any discovery runs. After the restart frees that port, another Cortex editor of a different workspace instance can already own it; `_validate_project` answers with a project swap that has nothing to do with the caller's project. `connect()` compounds it: after a required rediscovery returns `None` it deliberately keeps the target (`_refresh_discovered_target`), so the same stale non-explicit port is dialled again.

**3. Two editors are not documented.** One MCP server instance talks to exactly one project; nothing says so, so the swap reads as a client defect.

**4. A stale pid is trusted.** `_locate_running_editor` returns `connection._pid` without checking that the process exists. If the editor died outside Cortex, phase 1 skips shutdown (`psutil.pid_exists` false) and the launch loop starts a second editor beside a live one of the same project.

## Decision

1. **A still-running relaunch is a positive `starting` result, not a failure.** When the deadline expires and the launched process is alive, `do_restart_editor` returns a result without `_error`:

   ```
   {state: "starting", message, old_pid, editor_pid, editor_running: true, project,
    engine_path, port_file, launch_attempts, restart_time_seconds}
   ```

   `port_file` is the exact file the caller waits for (`Saved/CortexPort-{editor_pid}.txt`), and `message` names it, says to poll any Cortex command instead of starting another editor, and says that a port file that never appears means the plugin failed to bind (check the editor log / `Saved/`). The verified success path gains `state: "ready"`; every other outcome keeps the canonical failure shape. A `starting` result carries no `launch` key: how the wait ended is not a failure classification.
2. **A probe that cannot answer yet is the same state.** If the launched process published its port file but the pinned verification probe raises a *transport* error (`ConnectionError`, including a response timeout) while that process is still alive, the result is `state: "starting"` with `port`. The process is polled again *after* the probe (the pre-probe sample can be 60 s stale): an editor that exited during the probe stays a failure with its `exit_code`, and a structured `UECommandError` (a `RuntimeError`) is answered and stays a failure. A probe that answers with another project or another pid is a genuine mismatch and stays a failure.
3. **`UEConnection.drop_target()` forgets the editor this restart shut down.** Under `_socket_lock`, it disconnects, clears `_pid`/`_project_path`, drops the explicit pin (`CORTEX_PORT`, `switch_editor`), arms `_needs_rediscovery`, bumps `_target_generation` (so an in-flight `send_command` retry cannot replay on the discovered editor), and fills the expected-project fields when empty so the discovered editor is validated. It keeps `port` as a diagnostic. The pin cannot survive: it names a port and pid this call killed; keeping it would make every poll dial the dead port, and for `CORTEX_PORT` sessions — which never validate the project — possibly run against a foreign editor. `do_restart_editor` calls it before relaunching.
4. **`connect()` never dials a port rediscovery rejected.** When a *required* rediscovery (`port == 0` or a recorded drop) finds no live port file of this project, `connect()` raises the existing "No running Unreal Editor found" error naming `CORTEX_PROJECT_DIR` and the searched directory, plus a note that a just-relaunched editor may still be starting. It keeps `port`/`_pid` for diagnostics and leaves `_needs_rediscovery` armed, so the next call retries discovery. `_refresh_discovered_target` becomes the public `refresh_target()` (same behavior) so composites can re-resolve a target without connecting. A verified target (`_needs_rediscovery` false) is dialled as before — the retarget/blind-dial behavior of a *live* verified connection is out of scope.
5. **A poll that interrupts a boot does not start a second editor.** `do_restart_editor` treats a pid whose process no longer exists as unknown, re-resolves the target from port files (`refresh_target()`), and with nothing live refuses *before* shutdown or launch, naming the saved directory and saying a just-initiated relaunch may still be starting. The no-live refusal is the first branch; the live-pid-without-`.uproject` refusal (legacy port file) stays second. Previously the memory of the dead pid let a second `editor_restart` launch a second editor — both during a boot and after an external restart.
6. **The mismatch error names the real mismatch.** `_validate_project` keeps both compared values and now says another Unreal Editor instance (for example another workspace copy of the project) is listening on that port, and that this server only talks to its own project.
7. **Document the ownership.** `editor_restart`'s description/docstring, the plugin README, `docs/systems/python-mcp.md`/`cortex-editor.md`, and the toolkit's `cortex-editor` skill and `mcp-tool-reference.md` state one project per MCP server instance, the `ready`/`starting` restart states, and that the restart drops the connection's pin.

**Rejected:** retrying the whole restart inside the MCP call (the caller's budget is the budget); keeping the failure shape with an extra poll field (`isError` on a success path is exactly the false negative reported); pinning the connection to the launched pid across the boot (the port is unknown until the port file exists); a one-shot "rediscovery required" override that survives the pin (the pinned target is dead, so the pin has no meaning left).

## Response contract

- Verified: `{message: "Editor restarted successfully", state: "ready", port, old_pid, new_pid, engine_path, project, domains, launch_attempts, restart_time_seconds}`.
- Starting, no port file yet: `state: "starting"`, `editor_pid`, `editor_running: true`, `port_file`, `old_pid`, `project`, `engine_path`, `launch_attempts`, `restart_time_seconds`, `message`.
- Starting, port file but no answer yet: the same plus `port`; `message` names the probe error.
- Failures are unchanged (`_error`, `_message`, details incl. `relaunch_attempted`, `launch_attempts`, `editor_running`, `editor_pid`, `exit_code`, `launch`).
- Nothing live to restart: `INVALID_OPERATION` before shutdown/launch, with `shutdown: "not_attempted"`, `relaunch_attempted: false` and `saved_dir`.

## Verification

- Python `tests/test_editor_lifecycle.py`: the timeout-with-live-process result is positive and carries the poll handle (and never retargets); the probe-not-answering result is `starting`; a probe that answers another project, a reported pid mismatch, a `UECommandError`, and a launched process that exited during the probe stay failures; the success path reports `state: "ready"`; two sequential restarts (starting then refusal) launch exactly one editor; a stale dead pid never launches beside a live editor; an explicit-port connection that returns `starting` follows the launched editor's port file on the next call.
- Python `tests/test_tcp_client.py`: `connect()` after a required rediscovery that finds nothing raises "No running Unreal Editor found", keeps the old port, and creates no socket; `drop_target()` clears pid/project/pin, arms rediscovery and bumps the retarget generation; an explicit port is re-resolved through discovery after `drop_target()`; `_validate_project` messages name the second editor instance.
- Live: `editor_restart {"timeout": 1, "force": false}` against the running sandbox editor must return `state: "starting"` (the relaunch is alive, no port file within 1 s), and the next `get_status` must re-discover the new editor once it publishes its port file — exercising both the starting result and the no-stale-port reconnect. If the editor has unsaved packages the restart refuses and only the suites apply.

## Excluded

- No new command, no new parameter, no change to `force` semantics, no attempt to make a cold boot faster.
- `editor_restart` still cannot start an editor when none is running — that is [UnrealCortex#353](https://github.com/etelyatn/UnrealCortex/issues/353); this change only makes the refusal truthful and keeps a poll from starting a duplicate.
- The C++ port-file writer, `FTcpListener`, and the deferred transport are untouched.
- `CORTEX_PORT` sessions remain unvalidated by project path until a restart drops the pin (a pre-existing explicit-port property, documented rather than changed).

## Plan review

Independent review (2026-12-11) verified the root cause against `tcp_client.py`/`composites.py` and raised F1-F9; all are incorporated:

| Finding | Resolution |
|---|---|
| F1 explicit pin stranded on the dead port | `drop_target()` drops the pin and fills the expected project; tested end to end |
| F2 probe split used a stale process sample | process re-polled after the probe; exited → failure |
| F3 duplicate launch keyed on "no pid", not "no live pid" | dead pid re-resolved via `refresh_target()`, otherwise refused |
| F4 `drop_target` without lock/generation | lock + `_target_generation` bump, like `retarget` |
| F5 harness mock cannot observe the target change | harness `drop_target` side effect models the real mutation; two-restart and stale-pid tests |
| F6 refusal order hides the boot message | no-live refusal first, with `shutdown`/`relaunch_attempted` details |
| F7 zeroing `port` is redundant/destructive | `connect()` raises on a required rediscovery failure; port kept |
| F8 blind dial after `retarget(pin=False)` | out of scope by decision: a verified live target is dialled as before; documented |
| F9 permanent `starting` hides a bind failure | message names the port file and the bind-failure interpretation; `UECommandError` stays a failure |
