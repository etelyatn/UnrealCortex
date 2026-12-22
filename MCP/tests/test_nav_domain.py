"""Navigation domain surface and router tests (no editor required)."""

from __future__ import annotations

import json
from unittest.mock import MagicMock

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, get_registered_domains, router_descriptions
from cortex_mcp.tcp_client import UECommandError
from cortex_mcp.tool_guides import TOOL_GUIDES
from cortex_mcp.tools.routers import make_router


NAV_COMMANDS = {"get_info", "project_point", "find_path", "random_point", "test_reachable"}


def _command(name: str) -> dict:
    for command in FALLBACK_COMMANDS["nav"]:
        if command["name"] == name:
            return command
    raise AssertionError(f"{name} is not in the generated fallback")


def _params(name: str) -> dict[str, dict]:
    return {param["name"]: param for param in _command(name).get("params", [])}


def test_nav_is_a_core_domain() -> None:
    assert "nav" in CORE_DOMAINS
    assert "nav" in get_registered_domains(None)


def test_nav_fallback_exposes_all_five_commands() -> None:
    assert {command["name"] for command in FALLBACK_COMMANDS["nav"]} == NAV_COMMANDS


def test_nav_parameter_contracts() -> None:
    assert set(_params("get_info")) == {"world"}

    project = _params("project_point")
    assert project["point"]["required"] is True
    assert {"extent", "agent", "query_filter", "world"} == set(project) - {"point"}

    find_path = _params("find_path")
    assert find_path["start"]["required"] is True and find_path["end"]["required"] is True
    assert {"extent", "agent", "query_filter", "world"} == set(find_path) - {"start", "end"}

    random_point = _params("random_point")
    assert random_point["origin"]["required"] is True
    assert random_point["radius"]["required"] is True
    assert random_point["radius"]["type"] == "number"
    assert random_point["navigable_radius"]["type"] == "boolean"
    assert random_point["navigable_radius"]["required"] is False

    reachable = _params("test_reachable")
    assert reachable["from"]["required"] is True and reachable["to"]["required"] is True
    assert reachable["radius"]["required"] is False
    assert {"extent", "agent", "query_filter", "world"} <= set(reachable)


def test_nav_router_summary_and_guide_cover_the_negative_answer_contract() -> None:
    summary = router_descriptions(CORE_DOMAINS)["nav"]
    assert 'More: core_cmd capabilities {domain:"nav"}.' in summary
    assert "get_info" in summary and "find_path" in summary

    guide = TOOL_GUIDES["nav_cmd"]
    for reason in (
        "no_nav_data",
        "no_navmesh_at_point",
        "partial_path",
        "search_limit_reached",
        "within_radius",
        "sampling_failed",
    ):
        assert reason in guide
    assert "512" in guide


def test_negative_answers_are_forwarded_as_successful_replies() -> None:
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {
            "reachable": False,
            "partial": True,
            "reason": "partial_path",
            "path": [[0, 0, 0], [10, 0, 0]],
            "path_length": 10.0,
            "point_count": 2,
            "is_building": False,
            "world": "editor",
        },
    }
    router = make_router("nav", connection, "docs")
    params = {"start": [0, 0, 0], "end": [500, 0, 0]}
    payload = json.loads(router("find_path", params))
    assert payload["reachable"] is False
    assert payload["reason"] == "partial_path"
    assert "_error" not in payload
    connection.send_command.assert_called_once_with("nav.find_path", params)


def test_native_errors_propagate_without_rewriting() -> None:
    connection = MagicMock()
    connection.send_command.side_effect = UECommandError(
        "nav.project_point", "INVALID_VALUE", "Unknown agent 'Nope'; supported agents: Default"
    )
    router = make_router("nav", connection, "docs")
    payload = json.loads(router("project_point", {"point": [0, 0, 0], "agent": "Nope"}))
    assert payload["_error"] == "INVALID_VALUE"
    assert "Nope" in payload["_message"]
