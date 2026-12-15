"""Generic object accessor (issue 375): offline surface and live MCP routing."""

from __future__ import annotations

import json
import re
from pathlib import Path

import pytest

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, router_descriptions


FIXTURES_DIR = Path(__file__).parent / "fixtures"


def _command(name: str) -> dict:
    return next(cmd for cmd in FALLBACK_COMMANDS["object"] if cmd["name"] == name)


def _fixture_command(name: str) -> dict:
    fixture = json.loads(
        (FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8")
    )
    return next(cmd for cmd in fixture["domains"]["object"]["commands"] if cmd["name"] == name)


def test_object_is_a_core_router_domain():
    assert "object" in CORE_DOMAINS
    assert "object" in FALLBACK_COMMANDS


def test_object_fallback_commands_and_parameters():
    assert {cmd["name"] for cmd in FALLBACK_COMMANDS["object"]} == {"describe", "get", "set"}

    describe = {param["name"]: param for param in _command("describe")["params"]}
    assert describe["object_path"]["required"] is True
    assert describe["depth"]["type"] == "integer"
    assert describe["max_properties"]["type"] == "integer"
    assert describe["filter"]["type"] == "string"

    get = {param["name"]: param for param in _command("get")["params"]}
    assert get["object_path"]["required"] is True
    assert get["property_path"]["required"] is True

    set_params = {param["name"]: param for param in _command("set")["params"]}
    assert set_params["object_path"]["required"] is True
    assert set_params["property_path"]["required"] is True
    assert set_params["value"]["required"] is True
    assert set_params["dry_run"]["type"] == "boolean"
    assert set_params["force"]["type"] == "boolean"


def test_object_router_docstring_routes_the_long_tail():
    docstring = router_descriptions(CORE_DOMAINS)["object"]
    assert "object_cmd" in docstring
    assert 'More: core_cmd capabilities {domain:"object"}.' in docstring
    assert "describe" in docstring
    assert "get" in docstring
    assert "set" in docstring
    assert "run_python" in docstring


def test_object_path_description_includes_actor_and_cdo_examples():
    actor_example = re.compile(r"/[A-Za-z0-9_/]+\.[A-Za-z0-9_]+:PersistentLevel\.[A-Za-z0-9_]+")
    cdo_example = re.compile(r"/[A-Za-z0-9_/]+\.Default__[A-Za-z0-9_]+")

    for name in ("describe", "get", "set"):
        params = {param["name"]: param for param in _fixture_command(name)["params"]}
        description = params["object_path"]["description"]
        assert actor_example.search(description), f"{name}: {description}"
        assert cdo_example.search(description), f"{name}: {description}"


@pytest.mark.anyio
@pytest.mark.e2e
async def test_object_router_describe_get_set(mcp_client):
    object_path = "/Script/CortexCore.Default__CortexSettings"

    describe = await mcp_client.call_tool(
        "object_cmd",
        {
            "command": "describe",
            "params": {"object_path": object_path, "filter": "Port"},
        },
    )
    describe_data = json.loads(describe.content[0].text)
    rows = {row["path"]: row for row in describe_data["properties"]}
    assert "Port" in rows
    assert rows["Port"]["editable"] is True
    assert rows["Port"]["category"] == "Connection"

    before = await mcp_client.call_tool(
        "object_cmd",
        {"command": "get", "params": {"object_path": object_path, "property_path": "Port"}},
    )
    before_data = json.loads(before.content[0].text)
    old_port = int(float(before_data["value"]))
    new_port = old_port + 1

    dry_run = await mcp_client.call_tool(
        "object_cmd",
        {
            "command": "set",
            "params": {
                "object_path": object_path,
                "property_path": "Port",
                "value": new_port,
                "dry_run": True,
            },
        },
    )
    dry_data = json.loads(dry_run.content[0].text)
    assert dry_data["applied"] is False
    assert dry_data["dry_run"] is True
    assert int(float(dry_data["old"])) == old_port
    assert int(float(dry_data["new"])) == new_port

    applied = await mcp_client.call_tool(
        "object_cmd",
        {
            "command": "set",
            "params": {
                "object_path": object_path,
                "property_path": "Port",
                "value": new_port,
            },
        },
    )
    applied_data = json.loads(applied.content[0].text)
    assert applied_data["applied"] is True

    try:
        after = await mcp_client.call_tool(
            "object_cmd",
            {"command": "get", "params": {"object_path": object_path, "property_path": "Port"}},
        )
        after_data = json.loads(after.content[0].text)
        assert int(float(after_data["value"])) == new_port
    finally:
        await mcp_client.call_tool(
            "object_cmd",
            {
                "command": "set",
                "params": {
                    "object_path": object_path,
                    "property_path": "Port",
                    "value": old_port,
                },
            },
        )
