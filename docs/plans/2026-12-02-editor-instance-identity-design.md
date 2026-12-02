# Editor instance identity (design + implementation)

## Problem
Workspace instances (full clones of one repo) share the project file name, so every editor reports
`project_name: CortexSandbox`. Ports are assigned by start order. An MCP session could not tell, and the
editor could not show, which instance a client works on.

## Decision
Identity is the full `.uproject` path (canonical, not port, not PID, not a generated id; an id would be
copied together with a copied clone).

- **Editor:** `get_status.project_path`; built-in `client_hello {client, harness, project_path, pid}` handled in
  `FCortexTcpServer` (per-socket state, cleared on disconnect, display only, strings clamped to 260 chars);
  `CortexProjectPathsMatch()` for comparisons; status-bar widget shows instance, folder and one row per
  client, flags clients on another instance (orange dot, `[OTHER WORKSPACE FOLDER]`).
- **MCP server:** discovery drops port files whose `project_path` is not this instance's `.uproject`
  (`_same_path`: `samefile`, falling back to normalised compare); `_validate_project` re-checks after connect;
  `client_hello` replaces the `ping` liveness handshake (an older editor answers with an error, which still
  proves liveness); `get_status.connected_editor.project_path`.

## Not done (deliberately)
- Harness name comes from env (`CLAUDECODE`, `OPENCODE`); taking it from the MCP `initialize` `clientInfo` is
  better and harness-neutral, but needs FastMCP session plumbing. Checked 2026-12-02: a real MCP server
  launched by Claude Code (`claude.exe` -> `uv` -> `cortex-mcp.exe` -> `python.exe`) has `CLAUDECODE=1` at every
  step. Not checked: whether OpenCode sets `OPENCODE` for its MCP subprocesses; if it does not, that client
  shows no harness name (client and folder still show).
- A pinned `CORTEX_PORT` still skips validation. `switch_editor` keeps validation (and only offers this instance's editors), but both pin the connection and do not follow an editor restart.
- The editor's `CortexProjectPathsMatch` compares spelling only (slashes, case, `..`, trailing slash); it cannot
  follow junctions or subst drives like Python's `samefile`. The MCP server therefore sends the resolved path
  (`os.path.realpath`) in `client_hello`, so a client reaching the workspace through a junction is not flagged.
- Fixed per-instance port ranges: rejected, tracked config is shared by clones and goes stale.

## Tests
C++: `Cortex.Core.TcpServer.ClientHelloRecordsClientInfo`, `.ProjectPathsMatch`, `Cortex.Core.Status.ProjectPath`.
Python: `tests/test_tcp_client.py` (hello params, discovery filter, path mismatch, `_same_path`),
`tests/test_routers.py` (`connected_editor.project_path`).
