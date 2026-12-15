"""Explicit registration for material composite tools."""

from __future__ import annotations

from typing import Optional

from tools.material.composites import register_material_composite_tools

_MATERIAL_COMPOSE_DESCRIPTION = (
    "COMPOSITE tool — create a full UMaterial graph from expression nodes and connections in one "
    "stop-on-error batch; a partial asset is cleaned up on failure. nodes=[{name, class, params?}], "
    "connections=[{from, to}], plus optional material_properties and instances; dry_run returns the "
    "planned operations without editing; compile compiles shaders when true (otherwise "
    'compile_status="deferred"). Specs: core_cmd capabilities {domain:"material"}.'
)
_MATERIAL_INSTANCE_COMPOSE_DESCRIPTION = (
    "COMPOSITE tool — create a UMaterialInstanceConstant with parameter overrides in one batch; a "
    "partial instance is cleaned up on failure. parameters=[{name, type, value}] are validated "
    "against the parent's global parameters; unknown names are refused. dry_run previews; compile "
    'compiles shaders when true. Specs: core_cmd capabilities {domain:"material"}.'
)


def register_material_compose_tools(mcp, connection) -> None:
    """Register material composition tools."""
    # _CaptureMCP: intercept legacy registration, re-export under consolidated names.
    captured: dict[str, callable] = {}

    class _CaptureMCP:
        def tool(self, name=None, description=None, **_kwargs):
            def decorator(fn):
                captured[name or fn.__name__] = fn
                return fn

            return decorator

    register_material_composite_tools(_CaptureMCP(), connection)

    # Build descriptions BEFORE decoration — FastMCP reads description= at decoration time
    _mat_doc = _MATERIAL_COMPOSE_DESCRIPTION
    _mat_inst_doc = _MATERIAL_INSTANCE_COMPOSE_DESCRIPTION

    @mcp.tool(name="material_compose", description=_mat_doc)
    def material_compose(
        name: str,
        path: str,
        nodes: list[dict],
        connections: list[dict],
        material_properties: Optional[dict] = None,
        instances: Optional[list[dict]] = None,
        dry_run: bool = False,
        compile: bool = False,
    ) -> str:
        return captured["create_material_graph"](
            name=name,
            path=path,
            nodes=nodes,
            connections=connections,
            material_properties=material_properties,
            instances=instances,
            dry_run=dry_run,
            compile=compile,
        )

    @mcp.tool(name="material_instance_compose", description=_mat_inst_doc)
    def material_instance_compose(
        name: str,
        path: str,
        parent: str,
        parameters: Optional[list] = None,
        dry_run: bool = False,
        compile: bool = False,
    ) -> str:
        return captured["create_material_instance"](
            name=name,
            path=path,
            parent=parent,
            parameters=parameters,
            dry_run=dry_run,
            compile=compile,
        )
