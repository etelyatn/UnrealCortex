"""MCP server exposing Unreal Engine systems to AI tools via UnrealCortex."""

import logging
import os
import sys
import json
from mcp.server.fastmcp import FastMCP
from .capabilities import (
    get_registered_domains,
    load_capabilities_cache,
    resolve_toolset,
    router_descriptions,
)
from .project import resolve_project_dir as _resolve_project_dir
from .response import format_response
from .schema_generator import _decode_data
from .tcp_client import UEConnection
from .tool_output import RESPONSE_MODES, ToolOutputRegistrar
from .tools.composites.blueprint import register_blueprint_compose_tools
from .tools.composites.level import register_level_compose_tools
from .tools.composites.material import register_material_compose_tools
from .tools.composites.scenario import register_scenario_compose_tools
from .tools.composites.statetree import register_statetree_compose_tools
from .tools.composites.widget import register_widget_compose_tools
from .tools.routers import register_router_tools
from .tools.standalone.capabilities import register_capability_resource
from .tools.standalone.editor import register_editor_standalone_tools
from .tools.standalone.profile import register_profile_standalone_tools
from .tools.standalone.qa import register_qa_standalone_tools
from .tools.standalone.schema import register_schema_standalone_tools
from tools.data.import_queues import register_import_queue_tools
from tools.reflect import register_reflect_tools

_log_level = getattr(logging, os.environ.get("CORTEX_LOG_LEVEL", "INFO").upper(), logging.INFO)
logging.basicConfig(
    level=_log_level,
    stream=sys.stderr,
    format="%(levelname)s:%(name)s:%(message)s",
)
logger = logging.getLogger(__name__)

_INSTRUCTIONS = (
    "Cortex drives the Unreal Editor through <domain>_cmd tools. Before a task, read the wiki: "
    'core_cmd(command="capabilities") returns the index (which command for which goal, safety '
    'rules, pages), and params={"page": "<name>"} opens a task page with copy-ready examples and '
    "traps. A failed call may carry `help`: the call that opens the page with the way out."
)

mcp = FastMCP("cortex", instructions=_INSTRUCTIONS)

# Build connection: CORTEX_PORT env var overrides port file discovery
_port_override = os.environ.get("CORTEX_PORT")
_connection = UEConnection(
    host=os.environ.get("CORTEX_HOST", "127.0.0.1"),
    port=int(_port_override) if _port_override else None,
)

_TTL_CATALOG = 600  # 10 min


def _resolve_response_mode() -> str:
    """Resolve the startup result representation; unknown settings refuse startup."""
    mode = os.environ.get("CORTEX_RESPONSE_MODE", "text").strip().lower() or "text"
    if mode not in RESPONSE_MODES:
        raise ValueError(
            f"CORTEX_RESPONSE_MODE={mode!r} is invalid; choose one of {', '.join(RESPONSE_MODES)}."
        )
    return mode


def _resolve_response_metrics() -> bool:
    """Resolve the opt-in `_meta.cortex` size telemetry flag (default off)."""
    return os.environ.get("CORTEX_RESPONSE_METRICS", "0").strip().lower() in {"1", "true", "yes", "on"}


def _resolve_toolset(registered_domains) -> frozenset[str] | None:
    """Resolve the startup toolset allowlist; unknown settings refuse server startup."""
    return resolve_toolset(os.environ.get("CORTEX_TOOLSET", "all"), registered_domains)


def _register_explicit_tools(mcp_server, connection) -> None:
    """Register the consolidated MCP tool surface through the public output adapter."""
    capabilities = load_capabilities_cache()
    registered = get_registered_domains(capabilities)
    registrar = ToolOutputRegistrar(
        mcp_server,
        connection,
        response_mode=_resolve_response_mode(),
        allowed_tools=_resolve_toolset(registered),
        metrics=_resolve_response_metrics(),
    )
    descriptions = router_descriptions(registered)
    register_router_tools(registrar, connection, descriptions, registered)
    register_blueprint_compose_tools(registrar, connection)
    register_material_compose_tools(registrar, connection)
    register_widget_compose_tools(registrar, connection)
    register_level_compose_tools(registrar, connection)
    register_scenario_compose_tools(registrar, connection)
    register_statetree_compose_tools(registrar, connection)
    if "gen" in registered:
        from .tools.composites.gen import register_gen_compose_tools
        register_gen_compose_tools(registrar, connection)
    register_editor_standalone_tools(registrar, connection)
    register_schema_standalone_tools(registrar, connection)
    register_profile_standalone_tools(registrar, connection)
    register_qa_standalone_tools(registrar, connection)
    register_import_queue_tools(registrar, connection)
    register_reflect_tools(registrar, connection)


def _register_capability_resource(mcp_server) -> None:
    """Register the cacheable wiki index resource for the full tool surface.

    Resources sit outside the tool allowlist, so a narrowed ``CORTEX_TOOLSET`` surface (which exists
    to keep a task's token budget small) does not get a resource it never asked for. The default ``all`` toolset registers it.
    """
    capabilities = load_capabilities_cache()
    if _resolve_toolset(get_registered_domains(capabilities)) is not None:
        return
    register_capability_resource(mcp_server)


def get_status() -> str:
    """Compatibility helper for tests; not MCP-registered."""
    from cortex_mcp.tcp_client import _discover_all_editors, connected_editor_info

    try:
        response = _connection.send_command("get_status")
        data = _decode_data(response)
        editors = _discover_all_editors()
        data["connected_editor"] = connected_editor_info(
            editors, _connection.port, _connection._pid
        )
        data["available_editors"] = [
            {"pid": editor.pid, "port": editor.port, "started_at": editor.started_at}
            for editor in editors
        ]
        return format_response(data, "get_status")
    except ConnectionError as e:
        return f"Not connected to Unreal Editor: {e}"


def get_data_catalog() -> str:
    """Compatibility helper for tests; not MCP-registered."""
    try:
        response = _connection.send_command_cached(
            "data.get_data_catalog", {}, ttl=_TTL_CATALOG
        )
        return format_response(response.get("data", {}), "get_data_catalog")
    except ConnectionError as e:
        return f"Error: {e}"


def refresh_cache() -> str:
    """Compatibility helper for tests; not MCP-registered."""
    _connection.invalidate_cache(None)
    return '{"cleared": true}'


def get_call_count_metrics() -> str:
    """Compatibility helper for tests; not MCP-registered."""
    return json.dumps(_connection.get_call_metrics())


# Register explicit consolidated tools only.
_register_explicit_tools(mcp, _connection)
_register_capability_resource(mcp)

_project_root = _resolve_project_dir()
if _project_root:
    logger.info("Project root resolved to: %s", _project_root)
else:
    logger.warning(
        "Project root not resolved. CORTEX_PROJECT_DIR=%s, CLAUDE_PROJECT_DIR=%s",
        os.environ.get("CORTEX_PROJECT_DIR", "(not set)"),
        os.environ.get("CLAUDE_PROJECT_DIR", "(not set)"),
    )


def main():
    mcp.run(transport="stdio")


if __name__ == "__main__":
    main()
