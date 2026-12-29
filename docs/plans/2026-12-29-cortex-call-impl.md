# `cortex-call` implementation notes (issue #505)

Design: [2026-12-29-cortex-call-design.md](2026-12-29-cortex-call-design.md).

| File (under `MCP/`) | Role |
|---|---|
| `src/cortex_mcp/client.py` | `connect()`, `CortexClient.call`: one `UEConnection`, `send_command_once` |
| `src/cortex_mcp/cli.py` | `cortex-call`: argument and steps-file checks, JSON lines, exit codes |
| `src/cortex_mcp/timeouts.py` | `dispatch_timeout`, moved from `tools/routers.py` |
| `src/cortex_mcp/tcp_client.py` | `response_data`, moved from `tools/routers.py` |
| `tests/test_client.py` | Loopback fake editor: discovery, project check, no resend, exit codes |

A new command with a long receive window is declared in `timeouts.py` only.

## Verify

```
uv run pytest tests/test_client.py tests/test_routers.py -v
uv run cortex-call core.get_status
```
