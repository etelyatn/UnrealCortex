# Scripting client and `cortex-call` (issue #505)

## Problem

Agents that need many commands from a script write their own TCP client, including port
discovery, and have reached the wrong editor through stale or hard-coded ports.

## Accepted scope

- `from cortex_mcp import connect`: `call(command, params, timeout)` returns the command's `data`.
- `cortex-call`: one command, or `--file` with a JSON array of steps.
- Both reuse `UEConnection` for discovery and the project check.

## Decisions

- **Never resend.** Every command goes through `send_command_once`. A script loop that retried
  a write on a dropped connection could apply it twice; the exit code and exception class say
  whether anything was sent.
- **One timeout policy.** The per-command receive windows move from the router module to
  `timeouts.py`, used by both, so the client does not load the MCP SDK to know them.
- **Raw editor commands only.** No composites, pagination, size budgets or MCP-side boundaries.
- **No port option.** `CORTEX_PORT` skips the project check in the server, which is the failure
  this client exists to prevent. `CORTEX_EDITOR_PID` picks between editors of the project.
- **`--file` runs on the client**, one command at a time, and times each step. Chains that need
  input and waits close to frame time already have `core.run_steps`.
- **The shape of the whole file is validated** before the first send; command names and params are
  checked by the editor as each step runs.

## Excluded

Parallel dispatch, `--keep-going`, variables between steps, and Python-side composites.

## Steps

1. Failing tests against a loopback fake editor (`MCP/tests/test_client.py`).
2. `timeouts.py`, `client.py`, `cli.py`, script entry, package exports.
3. Wiki page `scripting`, index row, MCP README.
4. Offline suite, wiki check, live smoke against a real editor.

## Risks

- `import cortex_mcp` now loads the TCP client; it has no import-time side effects.
- Adding a script entry makes `uv` rebuild the package once; on Windows that fails while an MCP
  server holds `cortex-mcp.exe`, as after any version bump.
