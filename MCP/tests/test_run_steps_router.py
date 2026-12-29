"""core_cmd(run_steps): a chain that may click or mutate is dispatched once and never replayed."""

import json
from unittest.mock import MagicMock

import pytest

from cortex_mcp.tcp_client import UECommandNotDispatchedError
from cortex_mcp.tools.routers import make_router

_STEPS = [
    {"command": "umg.act", "params": {"action": "click", "ref": "w1"}},
    {"wait": {"type": "log_contains", "text": "opened"}},
]


def _router(data=None):
    connection = MagicMock()
    connection.send_command_once.return_value = {
        "success": True,
        "data": data if data is not None else {"succeeded": True, "results": []},
    }
    return connection, make_router("core", connection, "core docs")


def test_run_steps_is_dispatched_once_with_a_window_over_the_default_budget():
    connection, router = _router()

    payload = json.loads(router("run_steps", {"steps": _STEPS, "stop_on_error": False}))

    assert payload["succeeded"] is True
    connection.send_command_once.assert_called_once_with(
        "run_steps", {"steps": _STEPS, "stop_on_error": False}, timeout=90.0
    )
    connection.send_command.assert_not_called()


def test_run_steps_window_follows_timeout_seconds():
    connection, router = _router()

    router("run_steps", {"steps": _STEPS, "timeout_seconds": 200})

    assert connection.send_command_once.call_args.kwargs["timeout"] == 230.0


def test_run_steps_accepts_a_json_string():
    connection, router = _router()

    router("run_steps", {"steps": json.dumps(_STEPS)})

    assert connection.send_command_once.call_args.args[1] == {"steps": _STEPS}


@pytest.mark.parametrize("params", [{}, {"steps": []}, {"steps": "not json"}, {"steps": {"command": "a.b"}}])
def test_run_steps_without_a_step_list_is_not_dispatched(params):
    connection, router = _router()

    payload = json.loads(router("run_steps", params))

    assert payload.get("_error")
    connection.send_command_once.assert_not_called()
    connection.send_command.assert_not_called()


@pytest.mark.parametrize(
    "step",
    [
        {"command": "graph.apply_patch", "params": {}},
        {"command": "graph.apply_text", "params": {}},
        {"command": "replay.start_replay", "params": {}},
        {"command": "automation.run_tests", "params": {}},
        {"command": "core.validate_assets", "params": {"fix": True}},
    ],
)
def test_run_steps_refuses_the_one_shot_steps_a_batch_refuses(step):
    connection, router = _router()

    payload = json.loads(router("run_steps", {"steps": [step]}))

    assert payload["_error"] == "INVALID_OPERATION"
    assert "run_steps" in payload["_message"]
    connection.send_command_once.assert_not_called()


def test_run_steps_lost_reply_is_reported_and_not_replayed():
    connection, router = _router()
    connection.send_command_once.side_effect = ConnectionError("socket closed")

    payload = json.loads(router("run_steps", {"steps": _STEPS}))

    assert payload["_error"] == "UNKNOWN_OUTCOME"
    connection.send_command_once.assert_called_once()


def test_run_steps_not_dispatched_is_safe_to_retry():
    connection, router = _router()
    connection.send_command_once.side_effect = UECommandNotDispatchedError("no editor")

    payload = json.loads(router("run_steps", {"steps": _STEPS}))

    assert payload["_error"] == "CONNECTION_ERROR"


def test_run_steps_oversized_reply_pages_without_running_again():
    results = [{"index": i, "success": True, "data": {"blob": "x" * 9000}} for i in range(8)]
    connection, router = _router({"succeeded": True, "results": results})

    first = json.loads(router("run_steps", {"steps": _STEPS}))
    cursor = first["_pagination"]["next_cursor"]
    second = json.loads(router("run_steps", {"cursor": cursor}))

    assert first["succeeded"] is True
    assert first["results"][0]["index"] == 0
    assert second["results"][0]["index"] == len(first["results"])
    assert "chain already executed" in first["_note"]
    assert "batch" not in first["_note"]
    connection.send_command_once.assert_called_once()
