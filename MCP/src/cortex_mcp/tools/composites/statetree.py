"""Explicit registration for StateTree composite tools."""

from __future__ import annotations

from typing import Optional

from tools.statetree.composites import register_statetree_composite_tools

_STATETREE_COMPOSE_DESCRIPTION = (
    "COMPOSITE tool — create or update a StateTree asset with sequential mutation steps. "
    "mode='create' requires schema_class; mode='update' requires expected_fingerprint (refreshed "
    "after each step); validate/compile/save gate trailing steps. operations and/or "
    "states/transitions/removals synthesize add_state/add_transition/remove_state/"
    "remove_transition calls. Create failures attempt delete_asset cleanup. "
    'Specs: core_cmd capabilities {domain:"statetree"}.'
)


def register_statetree_compose_tools(mcp, connection) -> None:
    """Register StateTree composition tools."""
    captured: dict[str, callable] = {}

    class _CaptureMCP:
        def tool(self, name=None, description=None, **_kwargs):
            def decorator(fn):
                captured[name or fn.__name__] = fn
                return fn

            return decorator

    register_statetree_composite_tools(_CaptureMCP(), connection)

    statetree_doc = _STATETREE_COMPOSE_DESCRIPTION

    @mcp.tool(name="statetree_compose", description=statetree_doc)
    def statetree_compose(
        asset_path: str,
        mode: str = "create",
        schema_class: str = "",
        root_name: str = "",
        validate: bool = True,
        compile: bool = True,
        save: bool = True,
        operations: Optional[list[dict]] = None,
        states: Optional[list[dict]] = None,
        transitions: Optional[list[dict]] = None,
        removals: Optional[dict | list[dict]] = None,
        expected_fingerprint: Optional[dict] = None,
    ) -> str:
        return captured["create_statetree_tree"](
            asset_path=asset_path,
            mode=mode,
            schema_class=schema_class,
            root_name=root_name,
            validate=validate,
            compile=compile,
            save=save,
            operations=operations,
            states=states,
            transitions=transitions,
            removals=removals,
            expected_fingerprint=expected_fingerprint,
        )
