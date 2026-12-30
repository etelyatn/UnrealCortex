---
domains: core, editor
---
# Connect and start the editor

## Use it for
No editor running, a failed connection, a restart after a C++ build, or several editors.

## Example
```
core_cmd(command="get_status")
editor_start(map="/Game/Maps/Main")          # only when none is running
editor_restart()                             # relaunch the running one
core_cmd(command="switch_editor", params={"pid": 1234})
```

## Comes back
`get_status` gives `connected_editor.project_path`: check it is the project you mean.
`editor_start` and `editor_restart` answer `state: "ready"`, or `state: "starting"` when the editor
is alive but still booting. `starting` is not an error: poll any command, do not start another.

## Traps
- One MCP server talks to one project: `CORTEX_PROJECT_DIR`, else `CLAUDE_PROJECT_DIR`, else the
  folder above the plugin. The engine comes from the `.uproject` `EngineAssociation`.
- With several editors of the project, the newest wins. Pin one with `CORTEX_EDITOR_PID`.
- `editor_restart` does not build C++ and opens no particular map. After a crash use `editor_start`.
- A dialog at startup can leave `starting` for good; ask the person to look at the editor window.
- Autosaved work from a crash is not restored.
- `cortex-mcp.exe` in use (Windows, after a plugin update): a config still launches the `cortex-mcp`
  script. Change it to the setup below, then close the older sessions.
- Optional domains (`anim`, `replay`, `gen`) appear only if an editor had registered them when
  the MCP server started. Reconnect the server after the first run.

## Client setup
Put this in `.mcp.json` at the project root, with absolute paths (`<plugin>` is the plugin folder,
such as `<project>/Plugins/UnrealCortex`):
```json
{"mcpServers": {"cortex_mcp": {
  "command": "uv",
  "args": ["run", "--directory", "<plugin>/MCP", "python", "-m", "cortex_mcp"],
  "env": {"CORTEX_PROJECT_DIR": "<project>"}}}}
```
`CORTEX_TOOLSET` (`blueprint`, `data`, `fx`, `level`, `ui`) registers a smaller tool surface.
