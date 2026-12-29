"""Explicit registration for the cacheable Cortex wiki index resource."""

from __future__ import annotations

from cortex_mcp import wiki

_DESCRIPTION = (
    "Cortex wiki index: which command serves which goal, the safety rules, the task pages and what "
    'is not supported. Same text as core_cmd(command="capabilities"); open a page with '
    'params={"page": "<name>"}, and list every command with params={"page": "commands"}.'
)


def register_capability_resource(mcp) -> None:
    @mcp.resource(
        "cortex://capabilities",
        name="capabilities",
        description=_DESCRIPTION,
        mime_type="text/plain",
    )
    def cortex_capabilities() -> str:
        return wiki.render_page("index")
