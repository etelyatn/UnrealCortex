"""Unit tests for TCP client timeout handling."""

import json
import socket
import threading
import time
from unittest.mock import MagicMock, patch, PropertyMock
from pathlib import Path

import pytest

# Ensure src is on path
import sys
import os
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "src"))

from cortex_mcp.tcp_client import (
    UEConnection,
    UECommandError,
    UECommandTimeoutError,
    _RECV_TIMEOUT,
    _discover_port,
    _discover_all_editors,
    _is_editor_alive,
    _parse_port_file,
    _find_project_root,
    _find_saved_dir,
    _get_expected_project,
    EditorConnection,
    logger as tcp_logger,
)
from cortex_mcp.cache import ResponseCache


class TestSendCommandTimeout:
    """Tests for send_command timeout parameter."""

    def test_default_timeout_is_60s(self):
        """Default recv timeout should be 60 seconds."""
        assert _RECV_TIMEOUT == 60.0

    def test_send_command_accepts_timeout_param(self):
        """send_command should accept an optional timeout parameter."""
        conn = UEConnection(port=99999)
        # Just verify the signature accepts timeout — don't actually connect
        import inspect
        sig = inspect.signature(conn.send_command)
        assert "timeout" in sig.parameters

    def test_timeout_passed_to_socket(self):
        """When timeout is specified, socket timeout should be temporarily adjusted."""
        conn = UEConnection(port=99999)
        mock_socket = MagicMock()
        mock_socket.recv.return_value = b'{"success":true,"data":{}}\n'
        conn._socket = mock_socket

        conn._send_and_receive("ping", timeout=120.0)

        # Socket timeout should be positive and bounded by the requested deadline.
        calls = mock_socket.settimeout.call_args_list
        assert any(0 < call[0][0] <= 120.0 for call in calls), \
            f"Expected a positive settimeout no greater than 120.0: {calls}"

    def test_timeout_uses_deadline_based_socket_timeout(self):
        """send_and_receive should apply per-read timeout from remaining deadline."""
        conn = UEConnection(port=99999)
        mock_socket = MagicMock()
        mock_socket.recv.return_value = b'{"success":true,"data":{}}\n'
        conn._socket = mock_socket

        conn._send_and_receive("ping", timeout=120.0)

        # Last settimeout call should be a positive deadline-based value.
        last_call = mock_socket.settimeout.call_args_list[-1]
        assert 0 < last_call[0][0] <= 120.0

    def test_repeat_read_ratio_measured_before_cache_hit(self, monkeypatch):
        """Repeat-read telemetry should still be recorded on Python cache hits."""
        conn = UEConnection(port=99999)
        conn.send_command = MagicMock(return_value={"success": True, "data": {"ok": True}})
        metrics = []
        monkeypatch.setattr(conn, "_record_metric", lambda name, payload: metrics.append((name, payload)))

        params = {"asset_path": "/Game/A"}
        key = ResponseCache.make_key("graph.trace_exec", params)
        conn._cache.set(key, {"success": True, "data": {"ok": True}}, ttl=300)
        conn._seen_read_keys.add(key)

        conn.send_command_cached("graph.trace_exec", params, ttl=300)

        assert any(name == "repeat_read_ratio" for name, _payload in metrics)
        conn.send_command.assert_not_called()

    def test_call_count_metrics_distinguish_tool_calls_tcp_calls_and_cache_hits(self, monkeypatch):
        """Logical tool calls, TCP calls, and cache hits should be tracked separately."""
        conn = UEConnection(port=99999)
        monkeypatch.setattr(conn, "connect", lambda: None)
        monkeypatch.setattr(
            conn,
            "_send_and_receive",
            lambda command, params, timeout=None: {"success": True, "data": {"command": command, "params": params or {}}},
        )

        params = {"asset_path": "/Game/A"}

        conn.record_tool_invocation("graph_cmd", "graph.trace_exec", parallel=False)
        conn.send_command_cached("graph.trace_exec", params, ttl=300)

        conn.record_tool_invocation("graph_cmd", "graph.trace_exec", parallel=True)
        conn.send_command_cached("graph.trace_exec", params, ttl=300)

        metrics = conn.get_call_metrics()
        assert metrics["logical_tool_calls"] == 2
        assert metrics["tcp_calls"] == 1
        assert metrics["python_cache_hits"] == 1
        assert metrics["parallel_sequential_ratio"] == pytest.approx(0.5)
        assert metrics["repeat_read_ratio"] == pytest.approx(0.5)

    def test_send_command_preserves_unreal_error_details(self):
        """Structured Unreal error details should survive into UECommandError."""
        conn = UEConnection(port=99999)
        mock_socket = MagicMock()
        mock_socket.recv.return_value = (
            b'{"success":false,"error":{"code":"REPORT_WRITE_FAILED","message":"Failed to write report","details":{"applied_count":1}}}\n'
        )
        conn._socket = mock_socket

        with pytest.raises(UECommandError) as exc_info:
            conn.send_command("data.apply_import_ops_json", {})

        assert exc_info.value.command == "data.apply_import_ops_json"
        assert exc_info.value.code == "REPORT_WRITE_FAILED"
        assert exc_info.value.message == "Failed to write report"
        assert exc_info.value.details == {"applied_count": 1}

def test_send_command_once_never_replays_after_request_dispatch(monkeypatch):
    conn = UEConnection(port=99999)
    sent = []
    sock = MagicMock()
    sock.sendall.side_effect = lambda payload: sent.append(payload)
    sock.recv.side_effect = socket.timeout("receive timed out after dispatch")
    conn._socket = sock
    connect_calls = []
    monkeypatch.setattr(conn, "connect", lambda: connect_calls.append(True))
    discover_calls = []
    monkeypatch.setattr("cortex_mcp.tcp_client._discover_port", lambda: discover_calls.append(True))
    attempts = []
    original = conn._send_and_receive

    def record_attempt(*args, **kwargs):
        attempts.append(args)
        return original(*args, **kwargs)

    monkeypatch.setattr(conn, "_send_and_receive", record_attempt)
    send_once = getattr(conn, "send_command_once", None)
    assert callable(send_once), "UEConnection.send_command_once must be available"

    with pytest.raises(ConnectionError):
        send_once("graph.apply_patch", {"patch_id": "patch-1"}, timeout=0.01)

    assert len(sent) == 1
    assert len(attempts) == 1
    assert len(connect_calls) == 1
    assert discover_calls == []



def test_send_command_once_distinguishes_failure_before_dispatch(monkeypatch):
    conn = UEConnection(port=99999)
    connect = MagicMock(side_effect=ConnectionError("connection refused"))
    send_attempt = MagicMock()
    monkeypatch.setattr(conn, "connect", connect)
    monkeypatch.setattr(conn, "_send_and_receive", send_attempt)
    not_dispatched = getattr(
        sys.modules["cortex_mcp.tcp_client"],
        "UECommandNotDispatchedError",
        None,
    )
    assert not_dispatched is not None, "pre-dispatch failures must remain distinguishable"

    with pytest.raises(not_dispatched, match="connection refused"):
        conn.send_command_once("graph.apply_patch", {"patch_id": "patch-1"})

    connect.assert_called_once()
    send_attempt.assert_not_called()


def _fail_first_attempt(conn, monkeypatch):
    attempts = []

    def send(command, params=None, timeout=None):
        attempts.append(conn.port)
        if len(attempts) == 1:
            raise ConnectionError("connection reset")
        return {"success": True, "data": {}}

    monkeypatch.setattr(conn, "connect", lambda: None)
    monkeypatch.setattr(conn, "_send_and_receive", send)
    monkeypatch.setattr("cortex_mcp.tcp_client.time.sleep", lambda _seconds: None)
    return attempts


def test_reconnect_keeps_explicit_port(monkeypatch):
    """CORTEX_PORT pins one editor; a reconnect must not switch to another."""
    conn = UEConnection(port=8750)
    discover = MagicMock(return_value=(8742, 4321, "/Projects/Other", "Other"))
    monkeypatch.setattr("cortex_mcp.tcp_client._discover_port", discover)
    attempts = _fail_first_attempt(conn, monkeypatch)

    conn.send_command("data.list_datatables", {})

    assert attempts == [8750, 8750]
    assert conn._expected_project == ""
    discover.assert_not_called()


def test_reconnect_rediscovers_auto_discovered_port(monkeypatch):
    """Without an explicit port, a restarted editor is found on its new port."""
    monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project", lambda: "Game")
    monkeypatch.setattr(
        "cortex_mcp.tcp_client._discover_port",
        lambda: (8742, 100, "/Projects/Game", "Game"),
    )
    conn = UEConnection()
    monkeypatch.setattr(
        "cortex_mcp.tcp_client._discover_port",
        lambda: (8743, 200, "/Projects/Game", "Game"),
    )
    attempts = _fail_first_attempt(conn, monkeypatch)

    conn.send_command("data.list_datatables", {})

    assert attempts == [8742, 8743]


def _connection_with_socket(monkeypatch, sock):
    conn = UEConnection(port=99999)
    conn._socket = sock
    connect_calls = []

    def fake_connect():
        connect_calls.append(True)
        conn._socket = sock

    monkeypatch.setattr(conn, "connect", fake_connect)
    monkeypatch.setattr("cortex_mcp.tcp_client._discover_port", lambda: None)
    monkeypatch.setattr("cortex_mcp.tcp_client.time.sleep", lambda _seconds: None)
    return conn, connect_calls


@pytest.mark.parametrize("timeout", [0.01, 0.0])
def test_send_command_does_not_replay_after_response_timeout(monkeypatch, timeout):
    """A sent command that times out may still run in the editor; never send it twice."""
    sent = []
    sock = MagicMock()
    sock.sendall.side_effect = lambda payload: sent.append(payload)
    sock.recv.side_effect = socket.timeout("timed out")
    conn, connect_calls = _connection_with_socket(monkeypatch, sock)

    with pytest.raises(UECommandTimeoutError):
        conn.send_command("level.spawn_actor", {"class": "PointLight"}, timeout=timeout)

    assert len(sent) == 1
    assert len(connect_calls) == 1
    assert conn._socket is None


def test_send_command_does_not_replay_after_deferred_ack_timeout(monkeypatch):
    """A timeout after the deferred ack is still a dispatched command; never replay."""
    sent = []
    sock = MagicMock()
    sock.sendall.side_effect = lambda payload: sent.append(payload)
    acked = []

    def recv(_size):
        if not acked:
            acked.append(True)
            request_id = json.loads(sent[-1].decode("utf-8"))["id"]
            return json.dumps({"id": request_id, "status": "deferred"}).encode("utf-8") + b"\n"
        raise socket.timeout("timed out after deferred ack")

    sock.recv.side_effect = recv
    conn, connect_calls = _connection_with_socket(monkeypatch, sock)

    with pytest.raises(UECommandTimeoutError):
        conn.send_command("editor.run_python", {"code": "print(1)"}, timeout=1.0)

    assert acked == [True]
    assert len(sent) == 1
    assert len(connect_calls) == 1
    assert conn._socket is None


def test_send_command_refuses_foreign_response_when_two_responses_behind(monkeypatch):
    """A stream still out of step after one recovery read must fail, never answer with another reply."""
    sent = []
    sock = MagicMock()
    sock.sendall.side_effect = lambda payload: sent.append(payload)
    lines = []

    def recv(_size):
        if not lines:
            request_id = json.loads(sent[-1].decode("utf-8"))["id"]
            lines.extend([
                {"id": "stale001", "success": True, "data": {"foreign": 1}},
                {"id": "stale002", "success": True, "data": {"foreign": 2}},
                {"id": request_id, "success": True, "data": {"own": True}},
            ])
        return json.dumps(lines.pop(0)).encode("utf-8") + b"\n"

    sock.recv.side_effect = recv
    conn, connect_calls = _connection_with_socket(monkeypatch, sock)

    with pytest.raises(UECommandTimeoutError, match="desync"):
        conn.send_command("level.spawn_actor", {"class": "PointLight"}, timeout=1.0)

    # The command was dispatched and may still run: never replay it on a new connection.
    assert len(sent) == 1
    assert len(connect_calls) == 1
    assert conn._socket is None


def test_send_command_timeout_is_a_connection_error(monkeypatch):
    """Existing callers that catch ConnectionError keep working."""
    sock = MagicMock()
    sock.recv.side_effect = socket.timeout("timed out")
    conn, _ = _connection_with_socket(monkeypatch, sock)

    with pytest.raises(ConnectionError, match="Timed out"):
        conn.send_command("data.list_datatables", {}, timeout=0.01)


def test_send_command_still_retries_after_connection_drop(monkeypatch):
    """A stale socket (editor restarted) is still retried once."""
    sent = []
    sock = MagicMock()
    sock.sendall.side_effect = lambda payload: sent.append(payload)
    responses = [b"", None]

    def recv(_size):
        value = responses.pop(0)
        if value is None:
            request_id = json.loads(sent[-1].decode("utf-8"))["id"]
            return json.dumps({"id": request_id, "success": True, "data": {}}).encode("utf-8") + b"\n"
        return value

    sock.recv.side_effect = recv
    conn, connect_calls = _connection_with_socket(monkeypatch, sock)

    result = conn.send_command("data.list_datatables", {})

    assert result["success"] is True
    assert len(sent) == 2
    assert len(connect_calls) == 2


class TestPortFileParsing:
    """Tests for JSON and plain-text port file backward compatibility."""

    def test_parse_json_port_file(self, tmp_path):
        """JSON port file should return port, pid, and project_path."""
        port_file = tmp_path / "Saved" / "CortexPort-1234.txt"
        port_file.parent.mkdir(parents=True)
        port_file.write_text(
            '{"port":8742,"pid":1234,"project":"Test","project_path":"C:/test.uproject","started_at":"2026-01-01T00:00:00Z"}'
        )

        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": str(tmp_path)}), patch(
            "cortex_mcp.tcp_client._is_editor_alive", return_value=True
        ):
            result = _discover_port()
            assert result is not None
            port, pid, project_path, project_name = result
            assert port == 8742
            assert pid == 1234
            assert project_path == "C:/test.uproject"
            assert project_name == "Test"

    def test_parse_plain_text_port_file(self, tmp_path):
        """Plain integer port file should still work; PID extracted from filename."""
        port_file = tmp_path / "Saved" / "CortexPort-4321.txt"
        port_file.parent.mkdir(parents=True)
        port_file.write_text("8742")

        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": str(tmp_path)}), patch(
            "cortex_mcp.tcp_client._is_editor_alive", return_value=True
        ):
            result = _discover_port()
            assert result is not None
            port, pid, project_path, project_name = result
            assert port == 8742
            assert pid == 4321
            assert project_path is None
            assert project_name == ""

    def test_parse_json_port_file_without_pid_uses_filename(self, tmp_path):
        """JSON port file without 'pid' field should extract PID from filename."""
        port_file = tmp_path / "Saved" / "CortexPort-9876.txt"
        port_file.parent.mkdir(parents=True)
        port_file.write_text(
            '{"port":8742,"project_path":"C:/test.uproject","started_at":"2026-01-01T00:00:00Z"}'
        )

        result = _parse_port_file(port_file)
        assert result is not None
        assert result.port == 8742
        assert result.pid == 9876  # from filename, not JSON

    def test_parse_corrupt_port_file(self, tmp_path):
        """Corrupt port file should return None."""
        port_file = tmp_path / "Saved" / "CortexPort-9999.txt"
        port_file.parent.mkdir(parents=True)
        port_file.write_text("{corrupt json")

        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": str(tmp_path)}):
            result = _discover_port()
            assert result is None


class TestMultiEditorDiscovery:
    """Tests for per-PID port file discovery."""

    def test_discovers_single_pid_file(self, tmp_path):
        """Single CortexPort-{PID}.txt should be discovered."""
        saved = tmp_path / "Saved"
        saved.mkdir()
        port_file = saved / "CortexPort-1234.txt"
        port_file.write_text(
            '{"port":8742,"pid":1234,"project":"Test",'
            '"project_path":"C:/test.uproject","started_at":"2026-01-01T00:00:00Z"}'
        )
        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": str(tmp_path)}), patch(
            "cortex_mcp.tcp_client._is_editor_alive", return_value=True
        ):
            result = _discover_port()
            assert result is not None
            port, pid, project_path, project_name = result
            assert port == 8742
            assert pid == 1234
            assert project_path == "C:/test.uproject"
            assert project_name == "Test"

    def test_skips_dead_pid(self, tmp_path):
        """Port files with dead PIDs should be skipped."""
        saved = tmp_path / "Saved"
        saved.mkdir()
        (saved / "CortexPort-9999.txt").write_text(
            '{"port":8742,"pid":9999,"project":"Test",'
            '"project_path":"C:/test.uproject","started_at":"2026-01-01T00:00:00Z"}'
        )
        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": str(tmp_path)}), patch(
            "cortex_mcp.tcp_client._is_editor_alive", return_value=False
        ):
            result = _discover_port()
            assert result is None

    def test_selects_by_env_var(self, tmp_path):
        """CORTEX_EDITOR_PID selects matching port file."""
        saved = tmp_path / "Saved"
        saved.mkdir()
        (saved / "CortexPort-1000.txt").write_text(
            '{"port":8742,"pid":1000,"project":"Test",'
            '"project_path":"C:/test.uproject","started_at":"2026-01-01T00:00:00Z"}'
        )
        (saved / "CortexPort-2000.txt").write_text(
            '{"port":8743,"pid":2000,"project":"Test",'
            '"project_path":"C:/test.uproject","started_at":"2026-01-01T01:00:00Z"}'
        )
        with patch.dict(
            os.environ,
            {"CORTEX_PROJECT_DIR": str(tmp_path), "CORTEX_EDITOR_PID": "1000"},
        ), patch("cortex_mcp.tcp_client._is_editor_alive", return_value=True):
            result = _discover_port()
            assert result is not None
            assert result[0] == 8742
            assert result[1] == 1000
            assert result[3] == "Test"

    def test_selects_most_recent_without_env_var(self, tmp_path):
        """Without CORTEX_EDITOR_PID, selects most recent by started_at."""
        saved = tmp_path / "Saved"
        saved.mkdir()
        (saved / "CortexPort-1000.txt").write_text(
            '{"port":8742,"pid":1000,"project":"Test",'
            '"project_path":"C:/test.uproject","started_at":"2026-01-01T00:00:00Z"}'
        )
        (saved / "CortexPort-2000.txt").write_text(
            '{"port":8743,"pid":2000,"project":"Test",'
            '"project_path":"C:/test.uproject","started_at":"2026-01-01T01:00:00Z"}'
        )
        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": str(tmp_path)}, clear=True), patch(
            "cortex_mcp.tcp_client._is_editor_alive", return_value=True
        ):
            result = _discover_port()
            assert result is not None
            assert result[0] == 8743
            assert result[1] == 2000
            assert result[3] == "Test"

    def test_discover_all_editors(self, tmp_path):
        """_discover_all_editors returns all live editors."""
        saved = tmp_path / "Saved"
        saved.mkdir()
        (saved / "CortexPort-1000.txt").write_text(
            '{"port":8742,"pid":1000,"project":"Test",'
            '"project_path":"C:/test.uproject","started_at":"2026-01-01T00:00:00Z"}'
        )
        (saved / "CortexPort-2000.txt").write_text(
            '{"port":8743,"pid":2000,"project":"Test",'
            '"project_path":"C:/test.uproject","started_at":"2026-01-01T01:00:00Z"}'
        )
        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": str(tmp_path)}), patch(
            "cortex_mcp.tcp_client._is_editor_alive", return_value=True
        ):
            editors = _discover_all_editors()
            assert len(editors) == 2
            assert all(isinstance(e, EditorConnection) for e in editors)


class TestProjectValidation:
    """Tests for post-connect project name validation."""

    def test_project_field_in_editor_connection(self):
        """EditorConnection should carry project name."""
        ec = EditorConnection(
            port=8742, pid=1234, started_at="", port_file=Path("test.txt"), project="MyProject"
        )
        assert ec.project == "MyProject"

    def test_project_field_defaults_to_empty(self):
        """EditorConnection project should default to empty string."""
        ec = EditorConnection(
            port=8742, pid=1234, started_at="", port_file=Path("test.txt")
        )
        assert ec.project == ""

    def test_parse_port_file_reads_project(self, tmp_path):
        """_parse_port_file should read project field from JSON."""
        port_file = tmp_path / "CortexPort-1234.txt"
        port_file.write_text(
            '{"port":8742,"pid":1234,"project":"CortexSandbox",'
            '"project_path":"C:/test.uproject","started_at":"2026-01-01T00:00:00Z"}'
        )
        result = _parse_port_file(port_file)
        assert result is not None
        assert result.project == "CortexSandbox"
        assert result.project_path == "C:/test.uproject"

    def test_parse_port_file_without_project_path_defaults_empty(self, tmp_path):
        port_file = tmp_path / "CortexPort-1234.txt"
        port_file.write_text('{"port":8742,"pid":1234,"started_at":""}')
        result = _parse_port_file(port_file)
        assert result is not None
        assert result.project_path == ""

    def test_discover_port_populates_expected_project(self, tmp_path):
        """_discover_port should return project name from port file."""
        saved = tmp_path / "Saved"
        saved.mkdir()
        (saved / "CortexPort-1234.txt").write_text(
            '{"port":8742,"pid":1234,"project":"CortexSandbox",'
            '"project_path":"C:/test.uproject","started_at":"2026-01-01T00:00:00Z"}'
        )
        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": str(tmp_path)}), patch(
            "cortex_mcp.tcp_client._is_editor_alive", return_value=True
        ):
            result = _discover_port()
            assert result is not None
            port, pid, project_path, project_name = result
            assert project_name == "CortexSandbox"

    def test_validate_project_raises_on_mismatch(self):
        """_validate_project should raise ConnectionError and disconnect on mismatch."""
        conn = UEConnection(port=99999)
        conn._expected_project = "CortexSandbox"

        mock_socket = MagicMock()
        mock_socket.recv.return_value = (
            b'{"success":true,"data":{"project_name":"Ripper","plugin_version":"1.0.0"}}\n'
        )
        conn._socket = mock_socket

        with pytest.raises(ConnectionError, match="Ripper.*CortexSandbox") as excinfo:
            conn._validate_project()
        assert "Another editor is listening on this port" in str(excinfo.value)
        assert conn._socket is None  # disconnected

    def test_validate_project_no_warning_on_match(self):
        """_validate_project should not warn when projects match."""
        conn = UEConnection(port=99999)
        conn._expected_project = "CortexSandbox"

        mock_socket = MagicMock()
        mock_socket.recv.return_value = (
            b'{"success":true,"data":{"project_name":"CortexSandbox","plugin_version":"1.0.0"}}\n'
        )
        conn._socket = mock_socket

        with patch.object(tcp_logger, "warning") as mock_warn:
            conn._validate_project()
            mock_warn.assert_not_called()

    def test_validate_project_skipped_when_no_expected_project(self):
        """_validate_project should no-op if expected project is empty."""
        conn = UEConnection(port=99999)
        conn._expected_project = ""
        conn._socket = MagicMock()

        conn._validate_project()
        conn._socket.sendall.assert_not_called()

    def test_connect_flow_calls_validate_with_expected_project(self):
        """Full connect() flow should call _validate_project when expected_project is set."""
        conn = UEConnection(port=99999)
        conn._expected_project = "CortexSandbox"

        with patch.object(conn, "_validate_project") as mock_validate, patch.object(
            conn, "_send_and_receive", return_value={"success": True, "data": {}}
        ) as mock_send, patch(
            "socket.socket"
        ) as mock_sock_cls, patch.object(conn, "load_file_caches"):
            mock_sock = MagicMock()
            mock_sock_cls.return_value = mock_sock
            conn.connect()
            mock_validate.assert_called_once()
            mock_send.assert_called_once()
            assert mock_send.call_args.args[0] == "client_hello"

    def test_connect_flow_calls_validate_even_without_expected_project(self):
        """Full connect() flow should always call _validate_project (it no-ops internally)."""
        conn = UEConnection(port=99999)
        conn._expected_project = ""

        with patch.object(conn, "_validate_project") as mock_validate, patch.object(
            conn, "_send_and_receive", return_value={"success": True, "data": {}}
        ) as mock_send, patch(
            "socket.socket"
        ) as mock_sock_cls, patch.object(conn, "load_file_caches"):
            mock_sock = MagicMock()
            mock_sock_cls.return_value = mock_sock
            conn.connect()
            mock_validate.assert_called_once()
            mock_send.assert_called_once()
            assert mock_send.call_args.args[0] == "client_hello"

    def test_validate_project_raises_when_project_path_differs(self):
        """Instances share a project name; a different .uproject path is the wrong editor."""
        conn = UEConnection(port=99999)
        conn._expected_project = "CortexSandbox"
        conn._expected_project_path = "C:/Root/CortexSandbox/CortexSandbox.uproject"
        conn._socket = MagicMock()
        conn._socket.recv.return_value = (
            b'{"success":true,"data":{"project_name":"CortexSandbox",'
            b'"project_path":"C:/Root/CortexSandboxMirror/CortexSandbox.uproject"}}\n'
        )

        with pytest.raises(ConnectionError, match="CortexSandboxMirror") as excinfo:
            conn._validate_project()
        assert "Another Unreal Editor instance" in str(excinfo.value)
        assert conn._socket is None

    def test_validate_project_accepts_same_path_in_other_spelling(self):
        conn = UEConnection(port=99999)
        conn._expected_project = "CortexSandbox"
        conn._expected_project_path = "c:\\Root\\CortexSandbox\\CortexSandbox.uproject"
        conn._socket = MagicMock()
        conn._socket.recv.return_value = (
            b'{"success":true,"data":{"project_name":"CortexSandbox",'
            b'"project_path":"C:/Root/CortexSandbox/CortexSandbox.uproject"}}\n'
        )

        conn._validate_project()
        assert conn._socket is not None

    def test_validate_project_tolerates_editor_without_project_path(self):
        """Older plugin builds do not report project_path; the name check still applies."""
        conn = UEConnection(port=99999)
        conn._expected_project = "CortexSandbox"
        conn._expected_project_path = "C:/Root/CortexSandbox/CortexSandbox.uproject"
        conn._socket = MagicMock()
        conn._socket.recv.return_value = (
            b'{"success":true,"data":{"project_name":"CortexSandbox"}}\n'
        )

        conn._validate_project()
        assert conn._socket is not None

    def test_validate_project_checks_path_even_without_project_name(self):
        """A port file without a project name must not switch off the instance check."""
        conn = UEConnection(port=99999)
        conn._expected_project = ""
        conn._expected_project_path = "C:/Root/CortexSandbox/CortexSandbox.uproject"
        conn._socket = MagicMock()
        conn._socket.recv.return_value = (
            b'{"success":true,"data":{"project_name":"CortexSandbox",'
            b'"project_path":"C:/Root/CortexSandboxMirror/CortexSandbox.uproject"}}\n'
        )

        with pytest.raises(ConnectionError, match="CortexSandboxMirror"):
            conn._validate_project()

    def test_client_hello_reports_resolved_path(self, tmp_path):
        """The editor compares spellings only, so send the resolved path (junctions, subst drives)."""
        from cortex_mcp.tcp_client import _client_hello_params

        (tmp_path / "CortexSandbox.uproject").write_text("{}", encoding="utf-8")
        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": str(tmp_path)}), patch(
            "cortex_mcp.tcp_client.os.path.realpath", side_effect=lambda p: p + ".resolved"
        ):
            params = _client_hello_params()

        assert params["project_path"].endswith("CortexSandbox.uproject.resolved")

    def test_client_hello_params_identify_this_server(self):
        from cortex_mcp.tcp_client import _client_hello_params

        with patch.dict(
            os.environ, {"CORTEX_PROJECT_DIR": "C:/Root/CortexSandboxMirror", "CLAUDECODE": "1"}
        ):
            params = _client_hello_params()

        assert params["client"] == "cortex_mcp"
        assert params["pid"] == os.getpid()
        assert params["harness"] == "Claude Code"
        assert "project_dir" not in params
        assert params["project_path"] == ""  # no .uproject under the fake root

    def test_client_hello_params_harness_empty_when_unknown(self):
        from cortex_mcp.tcp_client import _client_hello_params

        env = {k: v for k, v in os.environ.items() if k not in ("CLAUDECODE", "OPENCODE")}
        with patch.dict(os.environ, env, clear=True):
            assert _client_hello_params()["harness"] == ""

    def test_client_hello_reports_uproject_path_of_configured_instance(self, tmp_path):
        from cortex_mcp.tcp_client import _client_hello_params

        (tmp_path / "CortexSandbox.uproject").write_text("{}", encoding="utf-8")
        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": str(tmp_path)}):
            params = _client_hello_params()

        assert Path(params["project_path"]) == tmp_path / "CortexSandbox.uproject"

    def test_discovery_ignores_port_file_of_another_instance(self, tmp_path):
        """A port file copied from another instance must not win 'most recent editor'."""
        mine = tmp_path / "Mine"
        other = tmp_path / "Other"
        for root in (mine, other):
            (root / "Saved").mkdir(parents=True)
            (root / "CortexSandbox.uproject").write_text("{}", encoding="utf-8")
        (mine / "Saved" / "CortexPort-1111.txt").write_text(
            json.dumps(
                {
                    "port": 8742,
                    "pid": 1111,
                    "project": "CortexSandbox",
                    "project_path": str(mine / "CortexSandbox.uproject"),
                    "started_at": "2026-01-01T00:00:00Z",
                }
            )
        )
        (mine / "Saved" / "CortexPort-2222.txt").write_text(
            json.dumps(
                {
                    "port": 8743,
                    "pid": 2222,
                    "project": "CortexSandbox",
                    "project_path": str(other / "CortexSandbox.uproject"),
                    "started_at": "2026-02-01T00:00:00Z",
                }
            )
        )
        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": str(mine)}), patch(
            "cortex_mcp.tcp_client._is_editor_alive", return_value=True
        ):
            editors = _discover_all_editors()

        assert [e.pid for e in editors] == [1111]

    def test_same_path_accepts_equivalent_spellings(self, tmp_path):
        from cortex_mcp.tcp_client import _same_path

        target = tmp_path / "A" / "CortexSandbox.uproject"
        target.parent.mkdir()
        target.write_text("{}", encoding="utf-8")
        assert _same_path(str(target), str(target.parent / ".." / "A" / "CortexSandbox.uproject"))
        assert _same_path(str(target).upper(), str(target).lower())
        assert not _same_path(str(target), str(tmp_path / "B" / "CortexSandbox.uproject"))

    def test_connect_handshake_logs_warning_when_hello_fails(self):
        """Handshake client_hello failure should not block connection establishment."""
        conn = UEConnection(port=99999)

        with patch.object(conn, "_validate_project"), patch.object(
            conn, "_send_and_receive", side_effect=RuntimeError("boom")
        ), patch("socket.socket") as mock_sock_cls, patch.object(
            conn, "load_file_caches"
        ) as mock_load, patch.object(tcp_logger, "warning") as mock_warn:
            mock_sock_cls.return_value = MagicMock()
            conn.connect()

        assert conn.connected is True
        mock_load.assert_called_once()
        mock_warn.assert_called_once()


class TestProjectRootDiscovery:
    """Tests for _find_project_root() and _find_saved_dir() path resolution."""

    @pytest.fixture(autouse=True)
    def project_layout(self, tmp_path, monkeypatch):
        from cortex_mcp import project

        root = tmp_path / "DiscoveryProject"
        package = root / "Plugins/UnrealCortex/MCP/src/cortex_mcp"
        package.mkdir(parents=True)
        (root / "DiscoveryProject.uproject").write_text("{}", encoding="utf-8")
        (root / "Saved").mkdir()
        module = package / "project.py"
        module.touch()
        monkeypatch.setattr(project, "__file__", str(module))
        monkeypatch.delenv("CORTEX_PROJECT_DIR", raising=False)
        monkeypatch.delenv("CLAUDE_PROJECT_DIR", raising=False)
        project._walk_up_for_uproject.cache_clear()
        try:
            yield root
        finally:
            project._walk_up_for_uproject.cache_clear()

    def test_find_project_root_from_file_walk(self, project_layout):
        """_find_project_root should find the project root by walking up from __file__."""
        root = _find_project_root()
        assert root == project_layout

    def test_find_saved_dir_with_absolute_env(self, tmp_path):
        """Absolute CORTEX_PROJECT_DIR should be used directly."""
        saved = tmp_path / "Saved"
        saved.mkdir()
        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": str(tmp_path)}):
            result = _find_saved_dir()
            assert result is not None
            assert result == saved

    def test_find_saved_dir_with_relative_env_resolves_against_project_root(self, project_layout, tmp_path, monkeypatch):
        """Relative CORTEX_PROJECT_DIR='.' should resolve against project root, not CWD."""
        monkeypatch.chdir(tmp_path)
        with patch.dict(os.environ, {"CORTEX_PROJECT_DIR": "."}):
            result = _find_saved_dir()
            assert result == project_layout / "Saved"

    def test_find_saved_dir_without_env_uses_file_walk(self, project_layout):
        """Without CORTEX_PROJECT_DIR, should walk up from __file__."""
        with patch.dict(os.environ, {}, clear=True):
            os.environ.pop("CORTEX_PROJECT_DIR", None)
            result = _find_saved_dir()
            assert result == project_layout / "Saved"

    def test_get_expected_project_from_uproject(self):
        """_get_expected_project should return project name from .uproject filename."""
        project = _get_expected_project()
        assert project == "DiscoveryProject"


class TestNoEditorFallback:
    """Tests for port=0 sentinel when no editor is found."""

    def test_no_discovery_sets_port_zero(self):
        """When no port file is found, port should be 0 (not default 8742)."""
        with patch("cortex_mcp.tcp_client._discover_port", return_value=None), \
             patch("cortex_mcp.tcp_client._get_expected_project", return_value="Test"):
            conn = UEConnection()
            assert conn.port == 0

    def test_connect_raises_when_port_zero(self):
        """connect() should raise ConnectionError with diagnostic info when port is 0."""
        with patch("cortex_mcp.tcp_client._discover_port", return_value=None), \
             patch("cortex_mcp.tcp_client._get_expected_project", return_value="Test"):
            conn = UEConnection()
            with pytest.raises(ConnectionError, match="No running Unreal Editor found"):
                conn.connect()

    def test_connect_error_includes_searched_path(self):
        """ConnectionError should include the path that was searched."""
        with patch("cortex_mcp.tcp_client._discover_port", return_value=None), \
             patch("cortex_mcp.tcp_client._get_expected_project", return_value="Test"):
            conn = UEConnection()
            with pytest.raises(ConnectionError, match="CORTEX_PROJECT_DIR"):
                conn.connect()

    def test_explicit_port_bypasses_discovery(self):
        """Passing port= explicitly should skip discovery entirely."""
        conn = UEConnection(port=9999)
        assert conn.port == 9999


class TestTargetResolution:
    """A recorded drop re-resolves the target instead of dialling a port that may now be foreign."""

    def test_connect_refuses_instead_of_dialling_a_rejected_stale_port(self, monkeypatch):
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project", lambda: "Game")
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project_path", lambda: "")
        monkeypatch.setattr("cortex_mcp.tcp_client._discover_port", lambda: (8742, 100, "", "Game"))
        conn = UEConnection()
        conn._needs_rediscovery = True
        monkeypatch.setattr("cortex_mcp.tcp_client._discover_port", lambda: None)
        sock_cls = MagicMock()
        monkeypatch.setattr("cortex_mcp.tcp_client.socket.socket", sock_cls)

        with pytest.raises(ConnectionError, match="No running Unreal Editor found") as excinfo:
            conn.connect()

        sock_cls.assert_not_called()
        assert conn.port == 8742  # kept for diagnostics
        assert conn._needs_rediscovery is True
        assert "CORTEX_PROJECT_DIR" in str(excinfo.value)
        assert "may still be starting" in str(excinfo.value)

    def test_drop_target_forgets_the_shut_down_editor_and_its_pin(self, monkeypatch):
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project", lambda: "Game")
        monkeypatch.setattr(
            "cortex_mcp.tcp_client._get_expected_project_path", lambda: "C:/Game/Game.uproject"
        )
        conn = UEConnection(port=8742)
        conn._pid = 1234
        conn._project_path = "C:/Game/Game.uproject"
        generation = conn._target_generation

        conn.drop_target()

        assert conn.connected is False
        assert conn.port == 8742  # kept as a diagnostic
        assert conn._pid is None
        assert conn._project_path is None
        assert conn._explicit_port is False  # the pin named the editor this call shut down
        assert conn._needs_rediscovery is True
        assert conn._target_generation == generation + 1
        assert conn._expected_project == "Game"
        assert conn._expected_project_path == "C:/Game/Game.uproject"

    def test_drop_target_connect_follows_the_relaunched_editor(self, monkeypatch):
        server = _LoopbackEditorStub("Game")
        conn = None
        try:
            monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project", lambda: "Game")
            monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project_path", lambda: "")
            monkeypatch.setattr("cortex_mcp.tcp_client._discover_port", lambda: (8742, 100, "", "Game"))
            conn = UEConnection()
            monkeypatch.setattr(
                "cortex_mcp.tcp_client._discover_port", lambda: (server.port, 200, "", "Game")
            )

            conn.drop_target()
            conn.connect()

            assert conn.port == server.port
            assert conn._pid == 200
            assert conn.connected is True
            assert "get_status" in server.commands_received
        finally:
            if conn is not None:
                conn.disconnect()
            server.stop()


class TestFragmentedResponseReassembly:
    """Tests for reassembling a large response delivered across several reads."""

    def test_read_response_line_reassembles_large_fragmented_line_and_preserves_remainder(self):
        """A >40,000 character line split over three reads must be reassembled and the next line kept queued."""
        conn = UEConnection(port=99999)
        payload = json.dumps({"success": True, "data": {"payload": "x" * 50_000}}).encode()
        second = b'{"success":true,"data":{"second":true}}\n'
        chunks = [payload[:10_000], payload[10_000:35_000], payload[35_000:] + b"\n" + second]
        sock = MagicMock()
        sock.recv.side_effect = chunks
        conn._socket = sock

        first = json.loads(conn._read_response_line(time.monotonic() + 5))
        assert len(first["data"]["payload"]) == 50_000
        second_result = json.loads(conn._read_response_line(time.monotonic() + 5))
        assert second_result["data"]["second"] is True

        # The second line was already buffered behind the first line's delimiter.
        assert sock.recv.call_count == 3


def test_cached_read_racing_a_write_is_not_cached(monkeypatch):
    """A read whose response predates a completed write must not repopulate the cache."""
    conn = UEConnection(port=99999)
    monkeypatch.setattr(conn, "connect", lambda: None)
    calls = []

    def send_and_receive(command, params=None, timeout=None):
        calls.append(command)
        if len(calls) == 1:
            # A concurrent write completes before this read's response is cached.
            conn.invalidate_cache("blueprint.list_scs_components:")
        return {"success": True, "data": {"components": []}}

    monkeypatch.setattr(conn, "_send_and_receive", send_and_receive)
    params = {"asset_path": "/Game/BP_Door"}

    conn.send_command_cached("blueprint.list_scs_components", params)
    conn.send_command_cached("blueprint.list_scs_components", params)

    assert calls == ["blueprint.list_scs_components", "blueprint.list_scs_components"]


class _LoopbackEditorStub:
    """Minimal loopback TCP server speaking Cortex get_status/client_hello/ping."""

    def __init__(self, project_name: str = "Game"):
        self.project_name = project_name
        self._srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._srv.bind(("127.0.0.1", 0))
        self._srv.listen(4)
        self._srv.settimeout(0.2)
        self.port = self._srv.getsockname()[1]
        self._stop = threading.Event()
        self._accepted: list[socket.socket] = []
        self.commands_received: list[str] = []
        self._lock = threading.Lock()
        self._thread = threading.Thread(target=self._serve, daemon=True)
        self._thread.start()

    def _serve(self) -> None:
        while not self._stop.is_set():
            try:
                client, _ = self._srv.accept()
            except TimeoutError:
                continue
            except OSError:
                break
            with self._lock:
                self._accepted.append(client)
            threading.Thread(target=self._handle_client, args=(client,), daemon=True).start()

    def _handle_client(self, client: socket.socket) -> None:
        buf = b""
        client.settimeout(0.2)
        try:
            while not self._stop.is_set():
                try:
                    chunk = client.recv(4096)
                except TimeoutError:
                    continue
                except OSError:
                    break
                if not chunk:
                    break
                buf += chunk
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    req = json.loads(line.decode("utf-8"))
                    cmd = req.get("command", "")
                    with self._lock:
                        self.commands_received.append(cmd)
                    data = (
                        {"project_name": self.project_name, "plugin_version": "0.4.47"}
                        if cmd == "get_status"
                        else {"ok": True}
                    )
                    resp = json.dumps({"id": req.get("id", ""), "success": True, "data": data}) + "\n"
                    client.sendall(resp.encode("utf-8"))
        finally:
            try:
                client.close()
            except OSError:
                pass

    def close_accepted(self) -> None:
        with self._lock:
            clients = list(self._accepted)
            self._accepted.clear()
        for client in clients:
            try:
                client.close()
            except OSError:
                pass

    def stop(self) -> None:
        self._stop.set()
        self.close_accepted()
        try:
            self._srv.close()
        except OSError:
            pass
        self._thread.join(timeout=2.0)


def test_idle_socket_closed_promptly_when_peer_drops(monkeypatch):
    """When the editor closes its socket while MCP is idle, the client closes its end promptly (no lingering CLOSE_WAIT)."""
    server = _LoopbackEditorStub("Game")
    conn = None
    try:
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project", lambda: "Game")
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project_path", lambda: "")
        monkeypatch.setattr(
            "cortex_mcp.tcp_client._discover_port",
            lambda: (server.port, 100, "", "Game"),
        )
        conn = UEConnection()
        conn.connect()
        assert conn.connected is True
        conn._cache.set("data.list_datatables:{}", {"success": True, "data": {}}, ttl=60)

        server.close_accepted()

        deadline = time.monotonic() + 2.0
        while conn.connected and time.monotonic() < deadline:
            time.sleep(0.05)

        assert conn.connected is False
        assert conn._socket is None
        assert conn._cache.get("data.list_datatables:{}") is None
    finally:
        if conn is not None:
            conn.disconnect()
        server.stop()


def test_send_command_once_follows_newest_port_when_idle_socket_in_close_wait(monkeypatch):
    """If the old editor closed its socket and a new editor bound a fallback port, send_command_once follows it."""
    old_server = _LoopbackEditorStub("Game")
    new_server = _LoopbackEditorStub("Game")
    conn = None
    try:
        current = [(old_server.port, 100, "", "Game")]
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project", lambda: "Game")
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project_path", lambda: "")
        monkeypatch.setattr("cortex_mcp.tcp_client._discover_port", lambda: current[0])

        conn = UEConnection()
        # Simulate command arriving before background watcher runs.
        monkeypatch.setattr(conn, "_start_drop_watcher", lambda: None)
        conn.connect()
        assert conn.port == old_server.port

        # Old editor exits (socket enters CLOSE_WAIT on client) and new editor starts on fallback port.
        old_server.stop()
        current[0] = (new_server.port, 200, "", "Game")
        from cortex_mcp.tcp_client import _is_socket_closed

        deadline = time.monotonic() + 2.0
        while not _is_socket_closed(conn._socket) and time.monotonic() < deadline:
            time.sleep(0.02)
        assert _is_socket_closed(conn._socket)

        res = conn.send_command_once("graph.apply_patch", {"dry_run": True})
        assert res["success"] is True
        assert conn.port == new_server.port
        assert "graph.apply_patch" in new_server.commands_received
    finally:
        if conn is not None:
            conn.disconnect()
        old_server.stop()
        new_server.stop()


def test_retarget_unpinned_keeps_port_when_discovery_returns_none(monkeypatch):
    """If discovery returns None (e.g. stale CORTEX_EDITOR_PID), unpinned retarget keeps its target."""
    server = _LoopbackEditorStub("Game")
    conn = None
    try:
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project", lambda: "Game")
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project_path", lambda: "")
        monkeypatch.setattr(
            "cortex_mcp.tcp_client._discover_port",
            lambda: (server.port, 100, "", "Game"),
        )
        conn = UEConnection()
        monkeypatch.setattr("cortex_mcp.tcp_client._discover_port", lambda: None)

        conn.retarget(server.port, 200, "Game", pin=False)
        res = conn.send_command("ping", {})
        assert res["success"] is True
        assert conn.port == server.port
        assert "ping" in server.commands_received
    finally:
        if conn is not None:
            conn.disconnect()
        server.stop()


def test_retarget_unpinned_connects_to_verified_target_without_rediscovery(monkeypatch):
    """After retarget(..., pin=False), connect() reaches the verified target rather than overwriting it."""
    verified_server = _LoopbackEditorStub("Game")
    rival_server = _LoopbackEditorStub("Game")
    conn = None
    try:
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project", lambda: "Game")
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project_path", lambda: "")
        monkeypatch.setattr(
            "cortex_mcp.tcp_client._discover_port",
            lambda: (rival_server.port, 100, "", "Game"),
        )
        conn = UEConnection()
        conn.retarget(verified_server.port, 200, "Game", pin=False)

        res = conn.send_command("ping", {})
        assert res["success"] is True
        assert conn.port == verified_server.port
        assert "ping" in verified_server.commands_received
        assert "ping" not in rival_server.commands_received
    finally:
        if conn is not None:
            conn.disconnect()
        verified_server.stop()
        rival_server.stop()


def test_send_command_once_recovers_when_new_editor_appears_later(monkeypatch):
    """If a drop happens before the new editor writes its port file, a failed send_command_once keeps rediscovery armed."""
    old_server = _LoopbackEditorStub("Game")
    new_server = _LoopbackEditorStub("Game")
    conn = None
    try:
        current = [(old_server.port, 100, "", "Game")]
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project", lambda: "Game")
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project_path", lambda: "")
        monkeypatch.setattr("cortex_mcp.tcp_client._discover_port", lambda: current[0])

        conn = UEConnection()
        monkeypatch.setattr(conn, "_start_drop_watcher", lambda: None)
        conn.connect()

        old_server.stop()
        current[0] = None
        from cortex_mcp.tcp_client import UECommandNotDispatchedError, _is_socket_closed

        deadline = time.monotonic() + 2.0
        while not _is_socket_closed(conn._socket) and time.monotonic() < deadline:
            time.sleep(0.02)

        with pytest.raises(UECommandNotDispatchedError):
            conn.send_command_once("graph.apply_patch", {"dry_run": True})
        assert conn._needs_rediscovery is True

        current[0] = (new_server.port, 200, "", "Game")
        res = conn.send_command_once("graph.apply_patch", {"dry_run": True})
        assert res["success"] is True
        assert conn.port == new_server.port
        assert "graph.apply_patch" in new_server.commands_received
    finally:
        if conn is not None:
            conn.disconnect()
        old_server.stop()
        new_server.stop()


def test_timeout_disconnect_does_not_hop_to_another_editor(monkeypatch):
    """A response timeout disconnects without hopping to a rival editor on the next call."""
    server1 = _LoopbackEditorStub("Game")
    rival_server = _LoopbackEditorStub("Game")
    conn = None
    try:
        current = [(server1.port, 100, "", "Game")]
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project", lambda: "Game")
        monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project_path", lambda: "")
        monkeypatch.setattr("cortex_mcp.tcp_client._discover_port", lambda: current[0])
        conn = UEConnection()
        conn.connect()

        # Simulate a response timeout on server1 while a rival editor advertises a different port.
        current[0] = (rival_server.port, 200, "", "Game")
        with patch.object(
            conn, "_send_and_receive", side_effect=UECommandTimeoutError("timed out")
        ):
            with pytest.raises(UECommandTimeoutError):
                conn.send_command("level.spawn_actor", {}, timeout=0.01)

        assert conn._needs_rediscovery is False
        res = conn.send_command("ping", {})
        assert res["success"] is True
        assert conn.port == server1.port
        assert "ping" in server1.commands_received
        assert "ping" not in rival_server.commands_received
    finally:
        if conn is not None:
            conn.disconnect()
        server1.stop()
        rival_server.stop()


def test_retarget_unpinned_preserves_auto_discovery_on_later_restart(monkeypatch):
    """retarget(..., pin=False) updates target without disabling port rediscovery on later drops."""
    monkeypatch.setattr("cortex_mcp.tcp_client._get_expected_project", lambda: "Game")
    monkeypatch.setattr(
        "cortex_mcp.tcp_client._discover_port",
        lambda: (8742, 100, "/Projects/Game", "Game"),
    )
    conn = UEConnection()
    assert conn._explicit_port is False

    conn.retarget(8743, 200, "Game", pin=False)
    assert conn.port == 8743
    assert conn._pid == 200
    assert conn._explicit_port is False

    monkeypatch.setattr(
        "cortex_mcp.tcp_client._discover_port",
        lambda: (8744, 300, "/Projects/Game", "Game"),
    )
    attempts = _fail_first_attempt(conn, monkeypatch)
    conn.send_command("data.list_datatables", {})
    assert attempts == [8743, 8744]


def test_explicit_port_stays_pinned_when_connect_rediscovers(monkeypatch):
    """An explicit UEConnection(port=...) stays pinned even when disconnected and _discover_port returns another port."""
    server1 = _LoopbackEditorStub("Game")
    server2 = _LoopbackEditorStub("Game")
    conn = None
    try:
        monkeypatch.setattr(
            "cortex_mcp.tcp_client._discover_port",
            lambda: (server2.port, 200, "", "Game"),
        )
        conn = UEConnection(port=server1.port)
        conn.connect()
        assert conn.port == server1.port
        conn.disconnect()

        res = conn.send_command("ping", {})
        assert res["success"] is True
        assert conn.port == server1.port
        assert "ping" in server1.commands_received
        assert "ping" not in server2.commands_received
    finally:
        if conn is not None:
            conn.disconnect()
        server1.stop()
        server2.stop()
