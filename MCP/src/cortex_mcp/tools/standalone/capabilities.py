"""Explicit registration for the cacheable Cortex command index resource."""

from __future__ import annotations

from cortex_mcp.tools.routers import capability_index_text

_DESCRIPTION = (
    "Compact Cortex command index: every registered domain and editor command with its required "
    "params, the data source, and whether the live editor is available. Served from the Saved "
    "capabilities cache when no editor is connected. Python-owned core facade commands "
    "(switch_editor, schema_status, get_data_catalog) are not part of the editor registration "
    "document and are not listed. Same content as "
    'core_cmd(command="capabilities", params={"format": "text"}) (full index, no domain notes); '
    "domain-scoped calls add static workflow notes and composite specs."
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
