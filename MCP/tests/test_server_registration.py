"""Tests for explicit server registration during dual-stack migration."""

from unittest.mock import MagicMock
import importlib

from cortex_mcp.capabilities import CORE_DOMAINS, router_descriptions
from cortex_mcp.tools.routers import register_router_tools
from cortex_mcp.tools.composites.blueprint import register_blueprint_compose_tools
from cortex_mcp.tools.composites.material import register_material_compose_tools
from cortex_mcp.tools.composites.widget import register_widget_compose_tools
from cortex_mcp.tools.composites.level import register_level_compose_tools
from cortex_mcp.tools.composites.scenario import register_scenario_compose_tools
from cortex_mcp.tools.composites.statetree import register_statetree_compose_tools
from cortex_mcp.tools.standalone.editor import register_editor_standalone_tools
from cortex_mcp.tools.standalone.schema import register_schema_standalone_tools
from cortex_mcp.tools.standalone.qa import register_qa_standalone_tools


class MockMCP:
    def __init__(self):
        self.tools = {}

    def tool(self, name=None, description=None, **_kwargs):
        def decorator(fn):
            self.tools[name or fn.__name__] = {"fn": fn, "description": description}
            return fn

        return decorator


def test_explicit_registration_adds_router_composite_and_standalone_tools():
    mcp = MockMCP()
    connection = MagicMock()

    register_router_tools(mcp, connection, router_descriptions(CORE_DOMAINS))
    register_blueprint_compose_tools(mcp, connection)
    register_material_compose_tools(mcp, connection)
    register_widget_compose_tools(mcp, connection)
    register_level_compose_tools(mcp, connection)
    register_scenario_compose_tools(mcp, connection)
    register_statetree_compose_tools(mcp, connection)
    register_editor_standalone_tools(mcp, connection)
    register_schema_standalone_tools(mcp, connection)
    register_qa_standalone_tools(mcp, connection)

    for domain in CORE_DOMAINS:
        assert f"{domain}_cmd" in mcp.tools

    assert "remove_graph" not in mcp.tools
    assert "blueprint_cmd" in mcp.tools
    assert "blueprint_compose" in mcp.tools
    assert "material_compose" in mcp.tools
    assert "material_instance_compose" in mcp.tools
    assert "widget_compose" in mcp.tools
    assert "level_compose" in mcp.tools
    assert "scenario_compose" in mcp.tools
    assert "statetree_compose" in mcp.tools
    assert "qa_test_step" in mcp.tools
    assert "editor_restart" in mcp.tools
    assert "editor_start" in mcp.tools
    assert "schema_generate" in mcp.tools


def test_register_explicit_tools_includes_apply_import_ops_json(monkeypatch):
    server = importlib.import_module("cortex_mcp.server")

    class LocalMockMCP:
        def __init__(self):
            self.tools = {}

        def tool(self, name=None, description=None, **_kwargs):
            def decorator(func):
                self.tools[name or func.__name__] = func
                return func

            return decorator

    monkeypatch.setattr(server, "load_capabilities_cache", lambda: {"domains": {"data": {"commands": []}}})
    monkeypatch.setattr(server, "get_registered_domains", lambda capabilities: ("data",))
    monkeypatch.setattr(server, "router_descriptions", lambda domains: {"data": "data docs"})

    mcp = LocalMockMCP()
    connection = MagicMock()
    server._register_explicit_tools(mcp, connection)

    assert "apply_import_ops_json" in mcp.tools


class ResourceMockMCP:
    def __init__(self):
        self.resources = {}

    def resource(self, uri, **kwargs):
        def decorator(func):
            self.resources[uri] = {"fn": func, "options": kwargs}
            return func

        return decorator


def _resource_server(monkeypatch):
    server = importlib.import_module("cortex_mcp.server")
    monkeypatch.setattr(server, "load_capabilities_cache", lambda: None)
    monkeypatch.setattr(server, "get_registered_domains", lambda capabilities: CORE_DOMAINS)
    return server


def test_capability_resource_registers_for_the_default_toolset(monkeypatch):
    server = _resource_server(monkeypatch)
    monkeypatch.setenv("CORTEX_TOOLSET", "all")
    mcp = ResourceMockMCP()

    server._register_capability_resource(mcp)

    assert "cortex://capabilities" in mcp.resources


def test_capability_resource_is_skipped_for_a_narrowed_toolset(monkeypatch):
    server = _resource_server(monkeypatch)
    monkeypatch.setenv("CORTEX_TOOLSET", "data")
    mcp = ResourceMockMCP()

    server._register_capability_resource(mcp)

    assert mcp.resources == {}


def test_server_instructions_send_the_agent_to_the_wiki():
    """Issue #528: a client that reads only the instructions still learns where the pages are."""
    server = importlib.import_module("cortex_mcp.server")

    instructions = server.mcp.instructions or ""

    assert 'core_cmd(command="capabilities")' in instructions
    assert '"page"' in instructions
    assert len(instructions) <= 600
