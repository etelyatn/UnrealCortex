"""Explicit registration for widget composite tools."""

from __future__ import annotations

from typing import Optional

from tools.umg.composites import register_umg_composite_tools

_WIDGET_COMPOSE_DESCRIPTION = (
    "COMPOSITE tool — create a complete Widget Blueprint screen with nested widgets, styling and "
    "optional animations in one batch; a partial asset is cleaned up on failure. widgets support "
    "class/name/children plus text, color, font, brush, padding, anchor, alignment, size, "
    "visibility and generic properties; dry_run returns planned operations without editing. "
    'Specs: core_cmd capabilities {domain:"umg"}.'
)


def register_widget_compose_tools(mcp, connection) -> None:
    """Register widget composition tools."""
    # _CaptureMCP: intercept legacy registration, re-export under consolidated names.
    captured: dict[str, callable] = {}

    class _CaptureMCP:
        def tool(self, name=None, description=None, **_kwargs):
            def decorator(fn):
                captured[name or fn.__name__] = fn
                return fn

            return decorator

    register_umg_composite_tools(_CaptureMCP(), connection)

    # Build description BEFORE decoration — FastMCP reads description= at decoration time
    _widget_doc = _WIDGET_COMPOSE_DESCRIPTION

    @mcp.tool(name="widget_compose", description=_widget_doc)
    def widget_compose(
        name: str,
        path: str,
        widgets: list[dict],
        animations: Optional[list[dict]] = None,
        dry_run: bool = False,
    ) -> str:
        return captured["create_widget_screen"](
            name=name,
            path=path,
            widgets=widgets,
            animations=animations,
            dry_run=dry_run,
        )
