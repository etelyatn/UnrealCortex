"""core.import_files and core.reimport through the router: sent once, long window, outcome kept."""

import json
from unittest.mock import MagicMock

import pytest

from cortex_mcp.response import MAX_RESPONSE_CHARS
from cortex_mcp.tcp_client import UECommandError, UECommandNotDispatchedError
from cortex_mcp.timeouts import dispatch_timeout
from cortex_mcp.tools.routers import make_router

_CALLS = [
    ("import_files", {"files": ["C:/art/T_Red.png"], "destination": "/Game/Textures"}),
    ("reimport", {"asset_path": "/Game/Textures/T_Red"}),
]


def _core_router(connection):
    return make_router("core", connection, docstring="core")


@pytest.mark.parametrize("command,params", _CALLS)
def test_import_is_never_replayed_after_a_lost_reply(command, params):
    connection = MagicMock()
    connection.send_command_once.side_effect = ConnectionError("reply lost")

    payload = json.loads(_core_router(connection)(command=command, params=params))

    assert payload["_error"] == "UNKNOWN_OUTCOME"
    assert "Do not re-run" in payload["_message"]
    assert connection.send_command_once.call_count == 1
    connection.send_command.assert_not_called()


@pytest.mark.parametrize("command,params", _CALLS)
def test_import_not_dispatched_is_safe_to_retry(command, params):
    connection = MagicMock()
    connection.send_command_once.side_effect = UECommandNotDispatchedError("no editor")

    payload = json.loads(_core_router(connection)(command=command, params=params))

    assert payload["_error"] == "CONNECTION_ERROR"
    assert "safe to retry" in payload["_message"]


@pytest.mark.parametrize("command,params", _CALLS)
def test_import_waits_as_long_as_a_large_file_needs(command, params):
    connection = MagicMock()
    connection.send_command_once.return_value = {"success": True, "data": {"dry_run": False}}

    _core_router(connection)(command=command, params=params)

    window = dispatch_timeout(f"core.{command}", params)
    assert window >= 600
    assert connection.send_command_once.call_args.kwargs["timeout"] == window


def test_oversized_import_reply_keeps_what_was_imported():
    files = [
        {
            "source": f"C:/art/T_{index}.png",
            "ok": True,
            "assets": [{"asset_path": f"/Game/T/T_{index}.T_{index}", "class": "Texture2D", "width": 4}],
            "warnings": ["w" * 2000],
        }
        for index in range(200)
    ]
    connection = MagicMock()
    connection.send_command_once.return_value = {
        "success": True,
        "data": {"dry_run": False, "imported": 200, "failed": 0, "files": files},
    }

    text = _core_router(connection)(command="import_files", params=_CALLS[0][1])

    payload = json.loads(text)
    assert len(text) <= MAX_RESPONSE_CHARS
    assert "_error" not in payload
    assert payload["imported"] == 200
    assert "already ran" in payload["_message"]
    assert payload["files"][0]["assets"] == ["/Game/T/T_0.T_0"]


def test_lost_reply_of_a_dry_run_is_safe_to_retry():
    connection = MagicMock()
    connection.send_command_once.side_effect = ConnectionError("reply lost")

    payload = json.loads(_core_router(connection)(command="import_files", params={**_CALLS[0][1], "dry_run": True}))

    assert payload["_error"] == "CONNECTION_ERROR"
    assert "safe to retry" in payload["_message"]


def test_oversized_dry_run_says_that_nothing_changed():
    files = [{"source": "C:/art/" + "n" * 400, "asset_path": f"/Game/T/T_{index}"} for index in range(200)]
    connection = MagicMock()
    connection.send_command_once.return_value = {"success": True, "data": {"dry_run": True, "files": files}}

    payload = json.loads(_core_router(connection)(command="import_files", params=_CALLS[0][1]))

    assert "Nothing changed" in payload["_message"]


def test_oversized_failure_keeps_its_code_and_every_file():
    files = [{"source": f"C:/art/T_{index}.png", "ok": False, "assets": [], "errors": ["e" * 3000] * 20} for index in range(3)]
    connection = MagicMock()
    connection.send_command_once.side_effect = UECommandError(
        "core.import_files", "IMPORT_FAILED", "No file was imported", {"files": files}
    )

    text = _core_router(connection)(command="import_files", params=_CALLS[0][1])

    payload = json.loads(text)
    assert len(text) <= MAX_RESPONSE_CHARS
    assert payload["_error"] == "IMPORT_FAILED"
    assert payload["_message"] == "No file was imported"
    assert [entry["source"] for entry in payload["files"]] == [entry["source"] for entry in files]
