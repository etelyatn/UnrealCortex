"""Explicit registration for standalone editor tools."""

from __future__ import annotations

from tools.editor.composites import register_editor_composite_tools


def register_editor_standalone_tools(mcp, connection) -> None:
    """Register standalone editor tools."""
    # _CaptureMCP: intercept legacy registration, re-export under consolidated names.
    captured: dict[str, callable] = {}

    class _CaptureMCP:
        def tool(self, name=None, description=None, **_kwargs):
            def decorator(fn):
                captured[name or fn.__name__] = fn
                return fn

            return decorator

    register_editor_composite_tools(_CaptureMCP(), connection)

    @mcp.tool(
        name="editor_restart",
        description=(
            "Restart the connected Unreal Editor: shut the editor down, relaunch it with the same engine "
            "(the running editor's executable, else the .uproject EngineAssociation), and verify the "
            "MCP endpoint is reachable again. Returns `state` (`ready` or `starting`), `old_pid`, "
            "`new_pid`/`editor_pid`, `engine_path`, `launch_attempts` and the restart result. "
            "`state: ready` means the old editor exited, the relaunched process published its own port "
            "file and a probe pinned to that port reported the project. `state: starting` is a positive "
            "result, not an error: the relaunched editor is alive but was not verified within `timeout` "
            "(for example a cold boot loading shaders), and `editor_pid`/`port_file` name what to wait "
            "for — poll any Cortex command instead of starting another editor, and treat a port file that "
            "never appears as a Cortex TCP bind failure. Refuses before shutdown, leaving the editor "
            "open and launching nothing, when no live editor of this project can be resolved or when the "
            "running editor's engine cannot be resolved; relaunches once if the new editor exits before "
            "it is ready. The restart forgets the connection's target (including an explicit port pin): "
            "one MCP server instance talks to one project, so the relaunched editor is re-discovered "
            "from its own port file. Disruptive to unsaved editor state; `timeout` bounds the wait. "
            "`force` (default false) is passed to `core.shutdown`: with unsaved packages and "
            "force=false the restart is refused with UNSAVED_CHANGES listing `dirty_packages`; "
            "force=true discards them. A failure reports relaunch_attempted, launch_attempts, "
            "editor_pid and editor_running.\n"
        ),
    )
    def editor_restart(timeout: int = 120, force: bool = False) -> str:
        return captured["restart_editor"](timeout=timeout, force=force)

    @mcp.tool(
        name="editor_start",
        description=(
            "Start the Unreal Editor of this project when none is running, then verify the MCP endpoint. "
            "Project: the single .uproject in CORTEX_PROJECT_DIR; engine: its EngineAssociation. Refuses "
            "and launches nothing when an editor of the project is already running (use `editor_restart` "
            "to replace it), when there is no or more than one .uproject, or when the engine does not "
            "resolve. `map` is an optional startup map path such as /Game/Maps/Main. Returns the same "
            "`state` contract as `editor_restart`: `ready` means the launched process published its own "
            "port file and a probe pinned to that port reported the project (`new_pid`, `port`, "
            "`engine_path`, `domains`); `starting` is a positive result, not an error: the editor is "
            "alive but not verified within `timeout` (a cold boot, or a dialog such as \"modules out of "
            "date, rebuild?\" waiting for a person), and `editor_pid`/`port_file` name what to poll. A "
            "failure reports `launch_attempted`, `launch_attempts`, `editor_pid` and `editor_running`."
        ),
    )
    def editor_start(timeout: int = 120, map: str | None = None) -> str:
        return captured["start_editor"](timeout=timeout, map=map)
