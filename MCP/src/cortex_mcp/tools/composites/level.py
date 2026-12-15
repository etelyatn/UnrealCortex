"""Explicit registration for level composite tools."""

from __future__ import annotations

from tools.level.composites import register_level_composite_tools

_LEVEL_COMPOSE_DESCRIPTION = (
    "COMPOSITE tool — run spawn, modify, delete, duplicate, attach and detach actor operations in "
    "one round-trip. operations use op and per-op fields; $ops[id].name references earlier "
    "spawns/duplicates; component keys are <component>.<property>; stop_on_error defaults false; "
    "save=true calls save_level by default; dry_run previews without modifying. "
    'Specs: core_cmd capabilities {domain:"level"}.'
)


def register_level_compose_tools(mcp, connection) -> None:
    """Register level composition tools."""
    # _CaptureMCP: intercept legacy registration, re-export under consolidated names.
    captured: dict[str, callable] = {}

    class _CaptureMCP:
        def tool(self, name=None, description=None, **_kwargs):
            def decorator(fn):
                captured[name or fn.__name__] = fn
                return fn

            return decorator

    register_level_composite_tools(_CaptureMCP(), connection)

    # Build description BEFORE decoration — FastMCP reads description= at decoration time
    _level_doc = _LEVEL_COMPOSE_DESCRIPTION

    @mcp.tool(name="level_compose", description=_level_doc)
    def level_compose(
        operations: list[dict],
        stop_on_error: bool = False,
        save: bool = True,
        dry_run: bool = False,
    ) -> str:
        return captured["level_batch"](
            operations=operations,
            stop_on_error=stop_on_error,
            save=save,
            dry_run=dry_run,
        )
