"""Automation domain surface and router boundary tests (no editor required)."""

from __future__ import annotations

import json
from unittest.mock import MagicMock

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, get_registered_domains, router_descriptions
from cortex_mcp.response import MAX_RESPONSE_CHARS, compact_json
from cortex_mcp.tcp_client import UECommandError, UECommandNotDispatchedError
from cortex_mcp.tool_guides import TOOL_GUIDES
from cortex_mcp.tools.routers import make_router


AUTOMATION_COMMANDS = {"list_tests", "run_tests", "get_run", "cancel_run", "list_reports"}


def _command(name: str) -> dict:
    for command in FALLBACK_COMMANDS["automation"]:
        if command["name"] == name:
            return command
    raise AssertionError(f"{name} is not in the generated fallback")


def _params(name: str) -> dict[str, dict]:
    return {param["name"]: param for param in _command(name).get("params", [])}


def test_automation_is_a_core_domain() -> None:
    assert "automation" in CORE_DOMAINS
    assert "automation" in get_registered_domains(None)


def test_automation_fallback_exposes_all_five_commands() -> None:
    assert {command["name"] for command in FALLBACK_COMMANDS["automation"]} == AUTOMATION_COMMANDS


def test_automation_parameter_contracts() -> None:
    list_tests = _params("list_tests")
    assert {"prefix", "contains", "limit", "cursor"} == set(list_tests)
    assert all(not param["required"] for param in list_tests.values())

    run_tests = _params("run_tests")
    assert run_tests["filters"]["required"] is True
    assert run_tests["filters"]["type"] == "array"
    assert {"exclude", "timeout_seconds", "job_id"} == set(run_tests) - {"filters"}
    assert all(not run_tests[name]["required"] for name in ("exclude", "timeout_seconds", "job_id"))

    get_run = _params("get_run")
    assert get_run["job_id"]["required"] is True
    assert {"field", "limit", "cursor"} == set(get_run) - {"job_id"}

    assert set(_params("cancel_run")) == {"job_id"}
    assert _params("cancel_run")["job_id"]["required"] is True
    assert _command("list_reports").get("params", []) == []


def test_automation_router_summary_and_guide_cover_core_contract() -> None:
    summary = router_descriptions(CORE_DOMAINS)["automation"]
    assert 'More: core_cmd capabilities {domain:"automation"}.' in summary
    assert "run_tests" in summary and "filters" in summary
    assert "dirty_packages" in summary

    guide = TOOL_GUIDES["automation_cmd"]
    assert "StartsWith:" in guide
    assert "JOB_NOT_FOUND" in guide
    assert "dirty_packages" in guide
    assert "512" in guide


def test_list_tests_native_cursor_is_forwarded_unchanged() -> None:
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {"total": 2, "returned_count": 1, "has_more": True, "next_cursor": "1", "tests": []},
    }
    router = make_router("automation", connection, "docs")
    params = {"prefix": "Cortex", "limit": 1, "cursor": "1"}
    payload = json.loads(router("list_tests", params))
    assert payload["next_cursor"] == "1"
    connection.send_command.assert_called_once_with("automation.list_tests", params)


def test_get_run_dirty_field_cursor_is_forwarded_unchanged() -> None:
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {
            "job_id": "j1",
            "status": "succeeded",
            "field": "dirty_packages",
            "dirty_packages": [],
            "next_cursor": None,
        },
    }
    router = make_router("automation", connection, "docs")
    params = {"job_id": "j1", "field": "dirty_packages", "limit": 2, "cursor": "dirty_packages:2"}
    payload = json.loads(router("get_run", params))
    assert payload["job_id"] == "j1"
    connection.send_command.assert_called_once_with("automation.get_run", params)


def test_native_page_complete_or_refuse_has_no_advancing_cursor() -> None:
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {
            "job_id": "j1",
            "status": "failed",
            "field": "tests",
            "tests": [{"full_name": "x" * (MAX_RESPONSE_CHARS + 1000)}],
            "next_cursor": "tests:1",
        },
    }
    router = make_router("automation", connection, "docs")
    payload = json.loads(router("get_run", {"job_id": "j1", "limit": 1}))
    assert payload["_error"] == "RESPONSE_TOO_LARGE"
    assert payload["_native_page_omitted"] is True
    assert "next_cursor" not in payload
    assert len(compact_json(payload)) <= MAX_RESPONSE_CHARS


def test_native_errors_propagate_without_rewriting() -> None:
    connection = MagicMock()
    connection.send_command.side_effect = UECommandError(
        "automation.get_run", "JOB_NOT_FOUND", "Automation job was not found: nope"
    )
    router = make_router("automation", connection, "docs")
    payload = json.loads(router("get_run", {"job_id": "nope"}))
    assert payload["_error"] == "JOB_NOT_FOUND"
    assert "nope" in payload["_message"]


def test_run_tests_is_dispatched_once_without_replay() -> None:
    connection = MagicMock()
    connection.send_command_once.return_value = {
        "success": True,
        "data": {"job_id": "j1", "status": "running", "test_count": 2},
    }
    router = make_router("automation", connection, "docs")
    payload = json.loads(router("run_tests", {"filters": ["Cortex"]}))
    assert payload["job_id"] == "j1"
    connection.send_command_once.assert_called_once_with("automation.run_tests", {"filters": ["Cortex"]})
    connection.send_command.assert_not_called()


def test_run_tests_lost_reply_reports_unknown_outcome_with_recovery_hints() -> None:
    connection = MagicMock()
    connection.send_command_once.side_effect = ConnectionError("socket dropped")
    router = make_router("automation", connection, "docs")
    payload = json.loads(router("run_tests", {"filters": ["Cortex"], "job_id": "j-recover"}))
    assert payload["_error"] == "UNKNOWN_OUTCOME"
    assert "get_run" in payload["_message"]
    assert "list_reports" in payload["_message"]
    assert connection.send_command_once.call_count == 1
    connection.send_command.assert_not_called()


def test_run_tests_not_dispatched_is_safe_to_retry() -> None:
    connection = MagicMock()
    connection.send_command_once.side_effect = UECommandNotDispatchedError("not connected")
    router = make_router("automation", connection, "docs")
    payload = json.loads(router("run_tests", {"filters": ["Cortex"]}))
    assert payload["_error"] == "CONNECTION_ERROR"
    assert "safe to retry" in payload["_message"]


def test_run_tests_native_busy_error_propagates() -> None:
    connection = MagicMock()
    connection.send_command_once.side_effect = UECommandError(
        "automation.run_tests", "AUTOMATION_BUSY", "Automation tests are already running"
    )
    router = make_router("automation", connection, "docs")
    payload = json.loads(router("run_tests", {"filters": ["Cortex"]}))
    assert payload["_error"] == "AUTOMATION_BUSY"


def test_run_tests_is_refused_inside_core_batch_before_dispatch() -> None:
    connection = MagicMock()
    router = make_router("core", connection, "core docs")
    for command in ("batch", "batch_query"):
        payload = json.loads(router(command, {
            "commands": [{"command": "automation.run_tests", "params": {"filters": ["Cortex"]}}],
        }))
        assert payload["_error"] == "INVALID_OPERATION"
        assert "automation.run_tests" in payload["_message"]
    connection.send_command.assert_not_called()
    connection.send_command_once.assert_not_called()


def test_cancel_and_reports_do_not_enter_python_cache_cursor_handling() -> None:
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {"ok": True}}
    router = make_router("automation", connection, "docs")
    params = {"job_id": "j1", "cursor": "stray"}
    json.loads(router("cancel_run", params))
    connection.send_command.assert_called_once_with("automation.cancel_run", params)

    connection.reset_mock()
    reports_params = {"cursor": "stray"}
    json.loads(router("list_reports", reports_params))
    connection.send_command.assert_called_once_with("automation.list_reports", reports_params)
