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
            "Restart the connected Unreal Editor with the same engine. Disruptive to unsaved state: "
            "force=false refuses with UNSAVED_CHANGES listing dirty_packages; force=true discards "
            "them. state='starting' is success (poll Cortex, never relaunch). Refuses before shutdown "
            'when no live editor or engine resolves; timeout bounds the wait. Specs: core_cmd capabilities {domain:"editor"}.'
        ),
    )
    def editor_restart(timeout: int = 120, force: bool = False) -> str:
        return captured["restart_editor"](timeout=timeout, force=force)

    @mcp.tool(
        name="editor_start",
        description=(
            "Start this project's Unreal Editor if none runs, then verify MCP. Refuses and launches "
            "nothing if an editor already runs (use editor_restart), if the .uproject is "
            "missing/ambiguous, or the engine does not resolve; map sets startup map. "
            "state='starting' is success (poll Cortex, never start another); ready reports "
            'new_pid/port/engine_path/domains. Specs: core_cmd capabilities {domain:"editor"}.'
        ),
    )
    def editor_start(timeout: int = 120, map: str | None = None) -> str:
        return captured["start_editor"](timeout=timeout, map=map)
