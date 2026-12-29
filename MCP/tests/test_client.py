"""The scripting client (``cortex_mcp.connect``) and the ``cortex-call`` CLI, against a fake editor."""

from __future__ import annotations

import io
import json
import os
import socket
import threading

import pytest

from cortex_mcp import (
    UECommandError,
    UECommandNotDispatchedError,
    cli,
    connect,
    tcp_client,
)

# Sent by the connect handshake, not by the caller.
_HANDSHAKE = ("get_status", "client_hello")


class FakeEditor:
    """Loopback Cortex server. ``replies[command]`` is a reply body, or None to drop the socket."""

    def __init__(self, project_path: str):
        self.project_path = project_path
        self.replies: dict[str, dict | None] = {}
        self.requests: list[dict] = []
        self._handshaken: set[socket.socket] = set()
        self._server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._server.bind(("127.0.0.1", 0))
        self._server.listen(4)
        self.port = self._server.getsockname()[1]
        threading.Thread(target=self._accept, daemon=True).start()

    @property
    def sent(self) -> list[tuple[str, dict]]:
        """Commands the caller sent, without the handshake."""
        return [(r["command"], r["params"]) for r in self.requests if not r["handshake"]]

    def _accept(self) -> None:
        while True:
            try:
                client, _ = self._server.accept()
            except OSError:
                return
            threading.Thread(target=self._serve, args=(client,), daemon=True).start()

    def _serve(self, client: socket.socket) -> None:
        with client, client.makefile("rb") as lines:
            for line in lines:
                request = json.loads(line)
                command = request["command"]
                handshake = client not in self._handshaken and command in _HANDSHAKE
                if command == "client_hello":
                    self._handshaken.add(client)
                self.requests.append({**request, "handshake": handshake})
                if not handshake and command in self.replies:
                    body = self.replies[command]
                    if body is None:
                        client.shutdown(socket.SHUT_RDWR)
                        return
                else:
                    body = {"success": True, "data": {"project_path": self.project_path, "echo": command}}
                client.sendall((json.dumps({"id": request["id"], **body}) + "\n").encode("utf-8"))

    def close(self) -> None:
        self._server.close()


@pytest.fixture
def project(tmp_path, monkeypatch):
    (tmp_path / "Game.uproject").write_text("{}", encoding="utf-8")
    (tmp_path / "Saved").mkdir()
    monkeypatch.setenv("CORTEX_PROJECT_DIR", str(tmp_path))
    monkeypatch.delenv("CORTEX_EDITOR_PID", raising=False)
    monkeypatch.setattr(tcp_client, "_is_editor_alive", lambda pid: True)
    return tmp_path


@pytest.fixture
def editor(project):
    fake = FakeEditor(str(project / "Game.uproject"))
    port_file = project / "Saved" / f"CortexPort-{os.getpid()}.txt"
    port_file.write_text(
        json.dumps({"port": fake.port, "pid": os.getpid(), "project_path": fake.project_path}),
        encoding="utf-8",
    )
    yield fake
    fake.close()


def _refusal(code: str, message: str, **details) -> dict:
    return {"success": False, "error": {"code": code, "message": message, "details": details}}


# --- Python client ----------------------------------------------------------------------------


def test_call_returns_the_command_data_and_sends_it_once(editor):
    editor.replies["data.list_datatables"] = {"success": True, "data": {"datatables": []}}

    with connect() as cortex:
        assert cortex.call("data.list_datatables", {"path": "/Game"}) == {"datatables": []}

    assert editor.sent == [("data.list_datatables", {"path": "/Game"})]


def test_call_keeps_native_warnings(editor):
    editor.replies["object.set"] = {"success": True, "data": {"set": 1}, "warnings": ["one skipped"]}

    with connect() as cortex:
        assert cortex.call("object.set") == {"set": 1, "warnings": ["one skipped"]}


@pytest.mark.parametrize(
    ("name", "native"),
    [
        ("core.get_status", "get_status"),
        ("core.get_capabilities", "get_capabilities"),
        ("core.batch_query", "batch"),
    ],
)
def test_call_accepts_the_names_agents_use_for_built_in_commands(editor, name, native):
    with connect() as cortex:
        cortex.call(name)

    assert editor.sent == [(native, {})]


def test_call_raises_the_editor_refusal(editor):
    editor.replies["data.nope"] = _refusal("UNKNOWN_COMMAND", "no such command")

    with connect() as cortex, pytest.raises(UECommandError) as caught:
        cortex.call("data.nope")

    assert caught.value.code == "UNKNOWN_COMMAND"


def test_call_never_resends_after_the_connection_drops(editor):
    editor.replies["level.spawn_actor"] = None

    with connect() as cortex, pytest.raises(ConnectionError) as caught:
        cortex.call("level.spawn_actor")

    assert not isinstance(caught.value, UECommandNotDispatchedError)
    assert [command for command, _ in editor.sent] == ["level.spawn_actor"]


def test_connect_refuses_an_editor_of_another_project(editor, tmp_path_factory):
    other = tmp_path_factory.mktemp("other") / "Game.uproject"
    other.write_text("{}", encoding="utf-8")
    editor.project_path = str(other)

    with pytest.raises(UECommandNotDispatchedError):
        connect()

    assert editor.sent == []


def test_connect_without_an_editor_says_nothing_was_sent(project):
    with pytest.raises(UECommandNotDispatchedError, match="No running Unreal Editor"):
        connect()


@pytest.mark.parametrize(
    ("command", "params", "explicit", "expected"),
    [
        ("data.list_datatables", {}, None, None),
        ("blueprint.compile_all", {}, None, 1800.0),
        ("core.run_steps", {"timeout_seconds": 120}, None, 150.0),
        ("run_steps", {}, None, 90.0),
        ("blueprint.compile_all", {}, 5.0, 5.0),
    ],
)
def test_call_waits_as_long_as_the_command_can_take(editor, monkeypatch, command, params, explicit, expected):
    seen = []
    real = tcp_client.UEConnection.send_command_once

    def spy(self, name, sent_params=None, timeout=None):
        seen.append(timeout)
        return real(self, name, sent_params, timeout=timeout)

    monkeypatch.setattr(tcp_client.UEConnection, "send_command_once", spy)

    with connect() as cortex:
        cortex.call(command, params, timeout=explicit)

    assert seen == [expected]


# --- cortex-call ------------------------------------------------------------------------------


def _lines(capsys) -> list[dict]:
    return [json.loads(line) for line in capsys.readouterr().out.splitlines()]


def test_cli_prints_the_data_of_one_command(editor, capsys):
    editor.replies["editor.get_pie_state"] = {"success": True, "data": {"state": "stopped"}}

    assert cli.main(["editor.get_pie_state"]) == 0

    assert _lines(capsys) == [{"state": "stopped"}]
    assert editor.sent == [("editor.get_pie_state", {})]


@pytest.mark.parametrize("source", ["inline", "file", "stdin"])
def test_cli_reads_params_inline_from_a_file_or_from_stdin(editor, tmp_path, monkeypatch, source):
    text = json.dumps({"table_path": "/Game/T"})
    path = tmp_path / "params.json"
    path.write_text(text, encoding="utf-8-sig")
    monkeypatch.setattr("sys.stdin", io.StringIO(text))
    argument = {"inline": text, "file": f"@{path}", "stdin": "-"}[source]

    assert cli.main(["data.query_datatable", argument]) == 0

    assert editor.sent == [("data.query_datatable", {"table_path": "/Game/T"})]


@pytest.mark.parametrize(
    "argv",
    [
        [],
        ["data.list_datatables", "{not json"],
        ["data.list_datatables", "[1]"],
        ["data.list_datatables", "@missing.json"],
        ["data.list_datatables", "--file", "steps.json"],
        ["data.list_datatables", "--timeout", "0"],
    ],
)
def test_cli_refuses_bad_input_without_sending(editor, capsys, argv):
    with pytest.raises(SystemExit) as caught:
        cli.main(argv)

    assert caught.value.code == 2
    assert editor.sent == []


def test_cli_reports_a_refusal_with_exit_code_1(editor, capsys):
    editor.replies["data.nope"] = _refusal("UNKNOWN_COMMAND", "no such command", did_you_mean=["data.x"])

    assert cli.main(["data.nope"]) == 1

    assert _lines(capsys) == [{
        "success": False,
        "_error": "UNKNOWN_COMMAND",
        "_message": "no such command",
        "did_you_mean": ["data.x"],
    }]


def test_cli_reports_nothing_sent_with_exit_code_3(project, capsys):
    assert cli.main(["core.get_status"]) == 3

    assert _lines(capsys)[0]["_error"] == "CONNECTION_ERROR"


def test_cli_reports_an_unknown_outcome_with_exit_code_4(editor, capsys):
    editor.replies["level.spawn_actor"] = None

    assert cli.main(["level.spawn_actor"]) == 4

    assert _lines(capsys)[0]["_error"] == "UNKNOWN_OUTCOME"


def _steps_file(tmp_path, steps) -> str:
    path = tmp_path / "steps.json"
    path.write_text(json.dumps(steps), encoding="utf-8")
    return str(path)


def test_cli_file_runs_steps_in_order_and_times_them(editor, tmp_path, capsys):
    path = _steps_file(tmp_path, [
        {"command": "editor.get_pie_state"},
        {"command": "data.list_datatables", "params": {"path": "/Game"}},
    ])

    assert cli.main(["--file", path]) == 0

    lines = _lines(capsys)
    assert [(line["command"], line["success"]) for line in lines] == [
        ("editor.get_pie_state", True),
        ("data.list_datatables", True),
    ]
    assert all(line["ms"] >= 0 and line["data"]["echo"] == line["command"] for line in lines)
    assert editor.sent == [("editor.get_pie_state", {}), ("data.list_datatables", {"path": "/Game"})]


def test_cli_file_stops_at_the_first_failed_step(editor, tmp_path, capsys):
    editor.replies["data.nope"] = _refusal("UNKNOWN_COMMAND", "no such command")
    path = _steps_file(tmp_path, [{"command": "data.nope"}, {"command": "editor.get_pie_state"}])

    assert cli.main(["--file", path]) == 1

    [line] = _lines(capsys)
    assert (line["command"], line["success"], line["_error"]) == ("data.nope", False, "UNKNOWN_COMMAND")
    assert [command for command, _ in editor.sent] == ["data.nope"]


def test_cli_file_does_not_time_the_formatting_of_a_failure(editor, tmp_path, capsys, monkeypatch):
    # Formatting the first failure loads the MCP SDK, which takes over a second.
    real = cli._failure
    clock = [0.0]
    monkeypatch.setattr(cli.time, "perf_counter", lambda: clock[0])

    def slow(exc):
        clock[0] += 5.0
        return real(exc)

    monkeypatch.setattr(cli, "_failure", slow)
    editor.replies["data.nope"] = _refusal("UNKNOWN_COMMAND", "no such command")

    assert cli.main(["--file", _steps_file(tmp_path, [{"command": "data.nope"}])]) == 1

    assert _lines(capsys)[0]["ms"] == 0


def test_cli_file_reads_stdin_and_applies_the_step_timeout(editor, monkeypatch, capsys):
    seen = []
    real = tcp_client.UEConnection.send_command_once

    def spy(self, name, sent_params=None, timeout=None):
        seen.append(timeout)
        return real(self, name, sent_params, timeout=timeout)

    monkeypatch.setattr(tcp_client.UEConnection, "send_command_once", spy)
    steps = [{"command": "editor.get_pie_state", "timeout": 7}, {"command": "editor.get_pie_state"}]
    monkeypatch.setattr("sys.stdin", io.StringIO(json.dumps(steps)))

    assert cli.main(["--file", "-", "--timeout", "3"]) == 0

    assert seen == [7.0, 3.0]


@pytest.mark.parametrize(
    "steps",
    [
        {"command": "editor.get_pie_state"},
        [],
        [{"command": "editor.get_pie_state"}, {"wait": {"seconds": 1}}],
        [{"command": "editor.get_pie_state"}, {"command": "data.x", "param": {}}],
        [{"command": "editor.get_pie_state"}, {"command": "data.x", "params": []}],
        [{"command": "editor.get_pie_state"}, {"command": "data.x", "timeout": "9"}],
    ],
)
def test_cli_file_checks_every_step_before_sending_any(editor, tmp_path, capsys, steps):
    with pytest.raises(SystemExit) as caught:
        cli.main(["--file", _steps_file(tmp_path, steps)])

    assert caught.value.code == 2
    assert editor.sent == []
