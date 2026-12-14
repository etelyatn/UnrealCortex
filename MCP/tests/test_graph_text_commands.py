"""Offline tests for graph text MCP routing, boundaries, limits and response policies."""

from __future__ import annotations

import json
from unittest.mock import MagicMock

import pytest

from cortex_mcp.graph_text_boundary import (
    dispatch_graph_apply_text,
    reject_apply_text_pagination,
)
from cortex_mcp.operation_schema import build_profile_operation_schema
from cortex_mcp.response import MAX_RESPONSE_CHARS, format_response
from cortex_mcp.tcp_client import (
    UECommandError,
    UECommandNotDispatchedError,
    _is_read_command,
)
from cortex_mcp.tools.routers import make_router

ASSET = "/Game/Temp/BP_Text.BP_Text"


def _request(**changes):
    request = {
        "asset_path": ASSET,
        "text": "cortex-graph-text 1\n",
        "expected_revision": "cgt1-abc",
        "dry_run": True,
        "compile": True,
        "save": False,
    }
    request.update(changes)
    return request


def _payload(text: str) -> dict:
    return json.loads(text)


def test_reject_apply_text_pagination_for_every_field():
    assert reject_apply_text_pagination(_request()) is None
    for field, value in (("limit", 10), ("cursor", "abc"), ("offset", 0), ("page", 2)):
        message = reject_apply_text_pagination(_request(**{field: value}))
        assert message and "graph.apply_text" in message and field in message


def test_router_refuses_apply_text_pagination_before_dispatch():
    connection = MagicMock()
    router = make_router("graph", connection, "graph docs")
    payload = _payload(router("apply_text", _request(limit=5)))
    assert payload["success"] is False
    assert payload["_error"] == "INVALID_FIELD"
    assert "graph.apply_text" in payload["_message"]
    connection.send_command.assert_not_called()
    connection.send_command_once.assert_not_called()


def test_dry_run_uses_send_command_and_formats_response():
    connection = MagicMock()
    data = {
        "asset_path": ASSET,
        "dry_run": True,
        "preview_compile": True,
        "changed": True,
        "apply_status": "applied",
        "compile_status": "compiled",
        "readback_status": "matched",
        "rollback_status": "restored",
        "diff": {"nodes": {"added": [], "removed": []}},
        "verification": {"verified": True, "checks": {}},
    }
    connection.send_command.return_value = {"success": True, "data": data}
    router = make_router("graph", connection, "graph docs")
    request = _request()
    payload = _payload(router("apply_text", request))
    assert payload["apply_status"] == "applied"
    assert payload["verification"]["verified"] is True
    connection.send_command.assert_called_once_with("graph.apply_text", request)
    connection.send_command_once.assert_not_called()


def test_real_apply_uses_send_command_once():
    connection = MagicMock()
    connection.send_command_once.return_value = {
        "success": True,
        "data": {
            "asset_path": ASSET,
            "dry_run": False,
            "apply_status": "applied",
            "compile_status": "compiled",
            "save_status": "not_requested",
            "changed": True,
            "diff_counts": {"nodes_added": 1},
        },
    }
    router = make_router("graph", connection, "graph docs")
    request = _request(dry_run=False)
    payload = _payload(router("apply_text", request))
    assert payload["apply_status"] == "applied"
    connection.send_command_once.assert_called_once_with("graph.apply_text", request)
    connection.send_command.assert_not_called()


def test_real_apply_unknown_outcome_after_dispatch():
    connection = MagicMock()
    connection.send_command_once.side_effect = ConnectionError("Lost connection during response")
    payload = _payload(dispatch_graph_apply_text(connection, _request(dry_run=False)))
    assert payload["success"] is False
    assert payload["_error"] == "UNKNOWN_OUTCOME"
    assert payload["_command"] == "graph.apply_text"
    assert payload["asset_path"] == ASSET
    assert payload["reconciliation_required"] is True
    assert "Reconcile" in payload["_message"]


def test_real_apply_not_dispatched_is_connection_error():
    connection = MagicMock()
    connection.send_command_once.side_effect = UECommandNotDispatchedError("not connected")
    payload = _payload(dispatch_graph_apply_text(connection, _request(dry_run=False)))
    assert payload["success"] is False
    assert payload["_error"] != "UNKNOWN_OUTCOME"


def test_native_error_details_are_preserved():
    connection = MagicMock()
    connection.send_command.side_effect = UECommandError(
        "graph.apply_text",
        "INVALID_OPERATION",
        "node identity changed",
        {"reason": "node_retyped", "refusals": [{"reason": "node_retyped"}]},
    )
    payload = _payload(dispatch_graph_apply_text(connection, _request()))
    assert payload["success"] is False
    assert payload["_error"] == "INVALID_OPERATION"
    assert payload["_command"] == "graph.apply_text"
    assert payload["reason"] == "node_retyped"
    assert payload["refusals"][0]["reason"] == "node_retyped"


def test_export_and_diff_text_are_read_commands():
    assert _is_read_command("graph.export_text") is True
    assert _is_read_command("graph.diff_text") is True
    assert _is_read_command("graph.apply_text") is False


@pytest.mark.parametrize("command", ["batch", "batch_query"])
def test_apply_text_refused_inside_core_batch(command):
    connection = MagicMock()
    router = make_router("core", connection, "core docs")
    payload = _payload(
        router(command, {"commands": [{"command": "graph.apply_text", "params": _request(dry_run=False)}]})
    )
    assert payload["success"] is False
    assert payload["_error"] == "INVALID_OPERATION"
    assert "graph.apply_text" in payload["_message"]
    connection.send_command.assert_not_called()


def test_apply_text_refused_inside_core_batch_json_commands():
    connection = MagicMock()
    router = make_router("core", connection, "core docs")
    payload = _payload(
        router(
            "batch_query",
            {"commands": json.dumps([{"command": "graph.apply_text", "params": {}}])},
        )
    )
    assert payload["success"] is False
    assert payload["_error"] == "INVALID_OPERATION"
    connection.send_command.assert_not_called()


@pytest.mark.parametrize(
    ("command", "limit_keys"),
    [
        ("export_text", {"max_text_bytes", "max_document_nodes"}),
        ("diff_text", {"max_text_bytes", "max_document_nodes"}),
        ("apply_text", {"max_nodes", "max_edges", "max_request_size_bytes", "max_scanned_nodes"}),
    ],
)
def test_operation_schema_publishes_mcp_limits(command, limit_keys):
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {"source": "live_editor", "editor_available": True, "params": []},
    }
    payload = _payload(build_profile_operation_schema(connection, "UMGAuthoring", "graph", command))
    assert payload["policy_allowed"] is True
    assert payload["mcp_limits"]["max_response_chars"] == MAX_RESPONSE_CHARS
    assert limit_keys <= set(payload["mcp_limits"])


def test_oversized_export_text_policy_points_to_out_path():
    oversized = {"asset_path": ASSET, "text": "x" * (MAX_RESPONSE_CHARS + 100)}
    payload = _payload(
        format_response(
            oversized,
            "graph_cmd",
            qualified_command="graph.export_text",
            request_params={"asset_path": ASSET},
        )
    )
    assert payload["success"] is False
    assert payload["_error"] == "RESPONSE_TOO_LARGE"
    assert "out_path" in payload["_suggestion"]


def test_oversized_diff_text_policy_points_to_out_path():
    oversized = {"asset_path": ASSET, "diff": {"nodes": {"added": ["x"] * 10000}}}
    payload = _payload(
        format_response(
            oversized,
            "graph_cmd",
            qualified_command="graph.diff_text",
            request_params={"asset_path": ASSET},
        )
    )
    assert payload["success"] is False
    assert payload["_error"] == "RESPONSE_TOO_LARGE"
    assert "out_path" in payload["_suggestion"]
    assert "refusal_count" in payload["_suggestion"]


def test_diff_text_out_path_summary_shape_is_preserved_under_policy():
    summary = {
        "asset_path": ASSET,
        "graph_guid": "00000001000000020000000300000004",
        "graph_path": "EventGraph",
        "mutable": True,
        "revision": "cgt1-abc",
        "fingerprint": {"graph_authoring_hash": "hash"},
        "canonical": True,
        "applicable": True,
        "counts": {"nodes_added": 1, "nodes_removed": 0, "edges_added": 0},
        "refusal_count": 0,
        "out_path": "Saved/report.json",
        "bytes": 1234,
    }
    payload = _payload(
        format_response(
            summary,
            "graph_cmd",
            qualified_command="graph.diff_text",
            request_params={"asset_path": ASSET, "out_path": "Saved/report.json"},
        )
    )
    assert payload["out_path"] == "Saved/report.json"
    assert payload["counts"]["nodes_added"] == 1
    assert payload["refusal_count"] == 0
    assert "diff" not in payload
    assert "refusals" not in payload
