# Issue 353: start an editor when none is running

[UnrealCortex#353](https://github.com/etelyatn/UnrealCortex/issues/353): `editor_restart` refuses without a running
editor, and no other Cortex command launches one, so an agent without shell launch permission cannot get from "no
editor" to a connected editor.

## Decision: a separate `editor_start` tool

`editor_restart` deliberately refuses when no live editor resolves ("Nothing was shut down or launched ... wait for the
new editor's port file"): that refusal is what stops a second restart during boot from launching a second editor.
Turning it into "start when none is running" would erase that guard, so start is its own tool and restart is unchanged.

- **Project:** the single `*.uproject` in the resolved project directory (`CORTEX_PROJECT_DIR`). None or several is
  `INVALID_OPERATION` listing `candidates`.
- **Engine:** the `.uproject` `EngineAssociation` (the same resolver restart uses without a running process).
- **Refusals (launch nothing, `launch_attempted: false`):** an editor of the project is already alive (a port file
  whose pid is a live `UnrealEditor`, `editor_pids`; the message points at `editor_restart`), unresolvable engine, and a
  `map` that is not a map path (must not start with `-`, so it cannot inject an editor switch): `INVALID_FIELD`.
- **Launch and verification:** shared with restart (`_launch_and_verify`): launch, accept only the launched process's own
  port file, probe pinned to that port must report the project and pid, relaunch once when the process exits before
  reporting a port. `state: ready` / `state: starting` (alive, unverified, e.g. a "modules out of date, rebuild?" dialog)
  / failure with `launch_attempted`, `launch_attempts`, `editor_pid`, `editor_running`, `exit_code`.
- **Startup map:** optional `map`, passed right after the project path.

Not in scope: building out-of-date modules, dismissing editor dialogs, choosing among several projects.
