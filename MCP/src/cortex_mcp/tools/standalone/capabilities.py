"""Explicit registration for the cacheable Cortex command index resource."""

from __future__ import annotations

from cortex_mcp.tools.routers import capability_index_text

_DESCRIPTION = (
    "Compact Cortex command index: every registered domain and command with its required params, "
    "the data source, and whether the live editor is available. Served from the Saved capabilities "
    "cache when no editor is connected. Same content as "
    'core_cmd(command="capabilities", params={"format": "text"}).'
)


def register_capability_resource(mcp, connection) -> None:
    @mcp.resource(
        "cortex://capabilities",
        name="capabilities",
        description=_DESCRIPTION,
        mime_type="text/plain",
    )
    def cortex_capabilities() -> str:
        return capability_index_text(connection)
