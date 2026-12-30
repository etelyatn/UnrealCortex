---
domains: core
---
# Script Cortex commands

## Use it for
Loops, timing and comparisons from a shell or a Python script. Never write your own TCP client.

## Example
Run from the project root; adjust the plugin folder to yours:
```
uv run --project Plugins/UnrealCortex/MCP cortex-call editor.get_pie_state
uv run --project Plugins/UnrealCortex/MCP cortex-call data.query_datatable '@params.json'
uv run --project Plugins/UnrealCortex/MCP cortex-call --file steps.json
```
`steps.json`, run in order over one connection; `timeout` (seconds) is optional:
```
[{"command": "editor.get_pie_state"},
 {"command": "core.list_dirty_packages", "timeout": 30}]
```
In Python, run with `uv run --project Plugins/UnrealCortex/MCP python script.py`:
```python
from cortex_mcp import connect

with connect() as cortex:
    for _ in range(10):
        print(cortex.call("editor.get_pie_state"))
```

## Comes back
- One command: its `data` as one JSON line.
- `--file`: a line per step with `command`, `success`, `ms`, `data`; it stops at the first failed step.
- A failure: `success: false`, `_error`, `_message`. Exit code 1 refused, 3 nothing sent, 4 sent but
  the reply was lost; 2 is bad input, explained on stderr.
- Python raises `UECommandError` (refused), `UECommandNotDispatchedError` (nothing sent), or another
  `ConnectionError` (read back before repeating).

## Traps
- Nothing is resent, not even after a dropped connection.
- A key or mouse button held by `press` is let go when its connection closes: press and release in one
  `--file` run or one `with` block.
- Replies are whole, with no paging or size cap: print only what you need.
- A wait that timed out or a batch with failed steps is still a success, so `--file` runs on. Read
  `data`; [index](index.md) names the commands that report failure in a field.
- Editor commands and their own params only: no `*_compose` tools, `core.capabilities`,
  `core.switch_editor` or `core.schema_status`; `core.get_capabilities` ignores `detail` and `domain`,
  and the data catalog is `data.get_data_catalog`.
- PowerShell strips the quotes from inline JSON and rejects a bare `@`: pass `'@params.json'` with the
  quotes, or `-` to read stdin.
- The editor is this project's, found as in [connect](connect.md). Pick one of several with
  `CORTEX_EDITOR_PID`; `CORTEX_PORT` is not read.

## Instead of
A short chain with input and waits inside one call: `core.run_steps` ([playtest](playtest.md)).
