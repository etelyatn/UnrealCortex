"""Generic object accessor (issue 375): offline surface and live MCP routing."""

from __future__ import annotations

import json
import re
from pathlib import Path
from unittest.mock import MagicMock

import pytest

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, router_descriptions
from cortex_mcp.response import MAX_RESPONSE_CHARS
from cortex_mcp.tcp_client import UECommandNotDispatchedError
from cortex_mcp.tools.routers import make_router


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
    assert {cmd["name"] for cmd in FALLBACK_COMMANDS["object"]} == {"describe", "get", "set", "find", "call"}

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

    find = {param["name"]: param for param in _command("find")["params"]}
    assert find["class"]["required"] is True
    assert find["world"]["required"] is False
    assert find["limit"]["type"] == "integer"

    call = {param["name"]: param for param in _command("call")["params"]}
    assert call["object_path"]["required"] is True
    assert call["function"]["required"] is True
    assert call["args"]["required"] is False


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


_CALL_PARAMS = {"object_path": "pawn", "function": "Explode"}


def _object_router(connection):
    return make_router("object", connection, docstring="object")


def test_object_call_is_never_replayed_after_a_lost_reply():
    connection = MagicMock()
    connection.send_command_once.side_effect = ConnectionError("reply lost")

    payload = json.loads(_object_router(connection)(command="call", params=_CALL_PARAMS))

    assert payload["_error"] == "UNKNOWN_OUTCOME"
    assert "Do not re-run" in payload["_message"]
    assert connection.send_command_once.call_count == 1
    connection.send_command.assert_not_called()


def test_object_call_not_dispatched_is_safe_to_retry():
    connection = MagicMock()
    connection.send_command_once.side_effect = UECommandNotDispatchedError("no editor")

    payload = json.loads(_object_router(connection)(command="call", params=_CALL_PARAMS))

    assert payload["_error"] == "CONNECTION_ERROR"
    assert "safe to retry" in payload["_message"]


def test_oversized_object_call_reply_keeps_the_executed_outcome():
    connection = MagicMock()
    connection.send_command_once.return_value = {
        "success": True,
        "data": {
            "object_path": "/Game/Maps/M.M:PersistentLevel.A_0",
            "class": "A",
            "function": "Dump",
            "outputs": {"ReturnValue": "True", "OutText": "x" * MAX_RESPONSE_CHARS},
        },
    }

    text = _object_router(connection)(command="call", params=_CALL_PARAMS)

    payload = json.loads(text)
    assert len(text) <= MAX_RESPONSE_CHARS
    assert "_error" not in payload
    assert payload["function"] == "Dump"
    assert payload["outputs"] == {"ReturnValue": "True"}
    assert payload["outputs_omitted"] == ["OutText"]
    assert "already executed" in payload["_message"]


def test_oversized_object_find_reply_is_refused_not_shortened():
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {
            "count": 200,
            "total": 200,
            "truncated": False,
            "objects": [{"object_path": "x" * 400} for _ in range(200)],
        },
    }

    payload = json.loads(_object_router(connection)(command="find", params={"class": "Actor"}))

    assert payload["_error"] == "RESPONSE_TOO_LARGE"
    assert "objects" not in payload
    assert "smaller limit" in payload["_suggestion"]


def test_object_find_cursor_refusal_names_only_its_own_window():
    connection = MagicMock()

    payload = json.loads(
        _object_router(connection)(command="find", params={"class": "Actor", "cursor": "abc"})
    )

    assert payload["_error"] == "INVALID_CURSOR"
    assert "limit" in payload["_message"]
    assert "offset" not in payload["_message"]
    connection.send_command.assert_not_called()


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
