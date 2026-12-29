"""Unit tests for consolidated domain routers."""

import asyncio
import dataclasses
import json
import re
from copy import deepcopy
from pathlib import Path
from unittest.mock import MagicMock, patch

import pytest

from cortex_mcp.capabilities import CORE_DOMAINS
from cortex_mcp.tools.routers import make_router, register_router_tools, strict_router_tool
from cortex_mcp.tcp_client import EditorConnection, UECommandError, UEConnection
from cortex_mcp import server


class MockMCP:
    """Captures tools registered via @mcp.tool()."""

    def __init__(self):
        self.tools = {}

    def tool(self, name=None, description=None, **kwargs):
        def decorator(fn):
            self.tools[name or fn.__name__] = {
                "fn": fn,
                "description": description,
                "options": kwargs,
            }
            return fn

        return decorator


def _editor(port: int, pid: int, started_at: str) -> EditorConnection:
    return EditorConnection(
        port=port,
        pid=pid,
        started_at=started_at,
        port_file=Path(f"CortexPort-{pid}.txt"),
    )


def _call_tool_payload(mcp, name: str, arguments: dict) -> dict:
    content = asyncio.run(mcp.call_tool(name, arguments))
    if isinstance(content, tuple):
        content = content[0]
    if isinstance(content, list):
        content = content[0]
    return json.loads(content.text)


def test_make_router_dispatches_domain_command():
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {"ok": True}}

    router = make_router("data", connection, "data docs")
    result = json.loads(router("query_datatable", {"table_path": "/Game/Data/DT_Test"}))

    assert result["ok"] is True
    connection.send_command.assert_called_once_with(
        "data.query_datatable",
        {"table_path": "/Game/Data/DT_Test"},
    )



def test_blueprint_remove_graph_forwards_guarded_envelope_unchanged():
    connection = MagicMock()
    connection.send_command.return_value = {
        "data": {
            "changed": True,
            "apply_status": "applied",
            "compile_status": "not_requested",
            "readback_status": "matched",
            "rollback_status": "not_requested",
            "save_status": "not_requested",
            "post_save_status": "not_requested",
        }
    }
    router = make_router("blueprint", connection, "blueprint docs")
    params = {
        "asset_path": "/Game/BP_Test.BP_Test",
        "name": "DeleteMe",
        "dry_run": False,
        "compile": False,
        "save": False,
        "cascade_exec_chain": False,
        "expected_fingerprint": {
            "package_saved_hash": "abc",
            "is_dirty": True,
            "dirty_epoch": "0",
            "not_ready": False,
            "graph_authoring_version": 1,
            "graph_authoring_hash": "def",
        },
        "expected_validation_hash": "token",
    }

    expected_params = deepcopy(params)
    payload = json.loads(router("remove_graph", params))
    assert payload["readback_status"] == "matched"
    connection.send_command.assert_called_once_with("blueprint.remove_graph", expected_params)
    assert params == expected_params


def test_blueprint_remove_graph_preserves_structured_phase_errors():
    connection = MagicMock()
    connection.send_command.side_effect = UECommandError(
        "blueprint.remove_graph",
        "VERIFICATION_FAILED",
        "remove_graph readback failed",
        {
            "apply_status": "failed",
            "readback_status": "mismatched",
            "rollback_status": "restored",
            "save_status": "not_requested",
        },
    )
    router = make_router("blueprint", connection, "blueprint docs")

    payload = json.loads(
        router(
            "remove_graph",
            {
                "asset_path": "/Game/BP_Test.BP_Test",
                "name": "DeleteMe",
                "dry_run": False,
                "compile": False,
                "save": False,
            },
        )
    )

    assert payload["success"] is False
    assert payload["_error"] == "VERIFICATION_FAILED"
    assert payload["_message"] == "remove_graph readback failed"
    assert payload["_command"] == "blueprint.remove_graph"
    assert payload["apply_status"] == "failed"
    assert payload["readback_status"] == "mismatched"
    assert payload["rollback_status"] == "restored"
    assert payload["save_status"] == "not_requested"
def _graph_prune_request(**changes):
    request = {
        "asset_path": "/Game/Temp/BP_Test.BP_Test",
        "patch_id": "prune-patch",
        "expected_fingerprint": {"graph_authoring_hash": "fingerprint"},
        "migration": {
            "op": "prune_island",
            "source": {
                "graph_ref": {"graph_guid": "00000000-0000-0000-0000-000000000001"},
                "entry_node_guid": "00000000-0000-0000-0000-000000000002",
            },
            "approved_node_guids": [],
        },
        "dry_run": True,
        "compile": True,
        "save": False,
    }
    request.update(changes)
    return request


def _graph_prune_preview(approved, token="approved-token"):
    return {
        "complete": True,
        "validation_hash": token,
        "removable": approved,
        "approved_guids": approved,
    }


@pytest.mark.parametrize(
    ("field", "value"),
    [("limit", 10), ("cursor", "opaque"), ("offset", 0)],
)
def test_graph_prune_apply_patch_rejects_pagination_before_dispatch(field, value):
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {}}
    router = make_router("graph", connection, "graph docs")
    params = _graph_prune_request()
    params[field] = value

    payload = json.loads(router("apply_patch", params))

    assert payload.get("_error") == "INVALID_FIELD"
    connection.send_command.assert_not_called()
    connection.send_command_once.assert_not_called()


@pytest.mark.parametrize(
    ("field", "value"),
    [("limit", 10), ("cursor", "opaque"), ("offset", 0)],
)
def test_registered_graph_cmd_rejects_non_prune_apply_pagination_before_dispatch(field, value):
    from mcp.server.fastmcp import FastMCP

    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {}}
    mcp = FastMCP("graph-apply-pagination-test")
    register_router_tools(mcp, connection, {"graph": "graph docs"}, domains=("graph",))
    params = {
        "asset_path": "/Game/Temp/BP_Test.BP_Test",
        "patch_id": "update-patch",
        "nodes": [],
    }
    params[field] = value

    payload = _call_tool_payload(
        mcp, "graph_cmd", {"command": "apply_patch", "params": params},
    )

    assert payload.get("_error") == "INVALID_FIELD"
    connection.send_command.assert_not_called()
    connection.send_command_once.assert_not_called()


def test_graph_prune_preview_uses_one_native_call_through_router():
    connection = MagicMock()
    params = _graph_prune_request()
    preview = _graph_prune_preview([])
    connection.send_command.return_value = {"success": True, "data": preview}
    router = make_router("graph", connection, "graph docs")

    payload = json.loads(router("apply_patch", params))

    assert payload == preview
    connection.send_command.assert_called_once_with("graph.apply_patch", params)
    connection.send_command_once.assert_not_called()


def test_graph_prune_accepted_apply_routes_preview_then_one_shot_apply():
    connection = MagicMock()
    approved = ["00000000-0000-0000-0000-000000000003"]
    params = _graph_prune_request(
        migration={
            "op": "prune_island",
            "source": {
                "graph_ref": {"graph_guid": "00000000-0000-0000-0000-000000000001"},
                "entry_node_guid": "00000000-0000-0000-0000-000000000002",
            },
            "approved_node_guids": approved,
        },
        dry_run=False,
        expected_validation_hash="approved-token",
        save=True,
    )
    connection.send_command.return_value = {
        "success": True,
        "data": _graph_prune_preview(approved),
    }
    connection.send_command_once.return_value = {
        "success": True,
        "data": {"patch_id": params["patch_id"], "changed": True},
    }
    router = make_router("graph", connection, "graph docs")
    expected_preview = dict(params)
    expected_preview.pop("expected_validation_hash")
    expected_preview["dry_run"] = True
    expected_preview["save"] = False

    payload = json.loads(router("apply_patch", params))

    assert payload.get("changed") is True
    connection.send_command.assert_called_once_with("graph.apply_patch", expected_preview)
    connection.send_command_once.assert_called_once_with("graph.apply_patch", params)


def test_graph_prune_stale_apply_routes_preview_without_apply():
    connection = MagicMock()
    approved = ["00000000-0000-0000-0000-000000000003"]
    params = _graph_prune_request(
        migration={
            "op": "prune_island",
            "source": {
                "graph_ref": {"graph_guid": "00000000-0000-0000-0000-000000000001"},
                "entry_node_guid": "00000000-0000-0000-0000-000000000002",
            },
            "approved_node_guids": approved,
        },
        dry_run=False,
        expected_validation_hash="old-token",
        save=True,
    )
    connection.send_command.return_value = {
        "success": True,
        "data": _graph_prune_preview(approved, token="new-token"),
    }
    router = make_router("graph", connection, "graph docs")

    payload = json.loads(router("apply_patch", params))

    assert payload.get("_error") == "STALE_PRECONDITION"
    connection.send_command.assert_called_once()
    connection.send_command_once.assert_not_called()


def test_graph_prune_oversized_apply_routes_preview_without_apply():
    connection = MagicMock()
    approved = ["00000000-0000-0000-0000-000000000003"]
    params = _graph_prune_request(
        patch_id="p" * 50_000,
        migration={
            "op": "prune_island",
            "source": {
                "graph_ref": {"graph_guid": "00000000-0000-0000-0000-000000000001"},
                "entry_node_guid": "00000000-0000-0000-0000-000000000002",
            },
            "approved_node_guids": approved,
        },
        dry_run=False,
        expected_validation_hash="approved-token",
        save=True,
    )
    connection.send_command.return_value = {
        "success": True,
        "data": _graph_prune_preview(approved),
    }
    router = make_router("graph", connection, "graph docs")

    payload = json.loads(router("apply_patch", params))

    assert payload.get("_error") == "LIMIT_EXCEEDED"
    assert payload.get("prospective_apply_size_chars", 0) > 40_000
    connection.send_command.assert_called_once()
    connection.send_command_once.assert_not_called()

def test_core_router_handles_batch_query_without_controls():
    """batch_query must still work with commands only."""
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {"ok": True}}

    router = make_router("core", connection, "core docs")
    commands = [{"command": "data.list_datatables", "params": {}}]
    payload = json.loads(router("batch_query", {"commands": commands}))

    assert payload["ok"] is True
    connection.send_command.assert_called_once_with("batch", {"commands": commands})


def test_core_router_batch_query_forwards_rollback_controls():
    """The failure-atomic batch contract must survive the Python facade: stop_on_error,
    rollback_on_error, and verify_rollback are forwarded to the editor unchanged."""
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {"ok": True}}

    router = make_router("core", connection, "core docs")
    commands = [{"command": "graph.add_node", "params": {"asset_path": "/Game/Test"}}]
    payload = json.loads(router("batch_query", {
        "commands": commands,
        "stop_on_error": True,
        "rollback_on_error": True,
        "verify_rollback": True,
    }))

    assert payload["ok"] is True
    connection.send_command.assert_called_once_with(
        "batch",
        {
            "commands": commands,
            "stop_on_error": True,
            "rollback_on_error": True,
            "verify_rollback": True,
        },
    )


def test_core_router_batch_query_forwards_transaction_label():
    """A batch label becomes the editor's undo entry title and must survive the facade."""
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {"ok": True}}

    router = make_router("core", connection, "core docs")
    commands = [{"command": "object.set", "params": {}}]
    payload = json.loads(router("batch_query", {
        "commands": commands,
        "label": 'Cortex: Compose Material "M_Test"',
    }))

    assert payload["ok"] is True
    connection.send_command.assert_called_once_with(
        "batch",
        {
            "commands": commands,
            "label": 'Cortex: Compose Material "M_Test"',
        },
    )


def test_core_router_batch_query_accepts_steps_alias_and_json_string():
    """steps is a first-class alias for commands, and string commands are parsed."""
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {"ok": True}}

    router = make_router("core", connection, "core docs")
    commands = [{"command": "data.list_datatables", "params": {}}]
    commands_json = json.dumps(commands)
    router("batch_query", {"steps": commands_json, "rollback_on_error": True})

    connection.send_command.assert_called_once_with(
        "batch",
        {"commands": commands, "rollback_on_error": True},
    )


_BATCH_WITH_GRAPH_PATCH = [
    {"command": "data.list_datatables", "params": {}},
    {"command": "graph.apply_patch", "params": {"asset_path": "/Game/Test/BP_Test"}},
]


@pytest.mark.parametrize("batch_options", [{}, {"rollback_on_error": True}])
def test_batch_query_rejects_graph_apply_patch_before_batch_dispatch(batch_options):
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {"count": 2}}
    router = make_router("core", connection, "core docs")

    payload = json.loads(router("batch_query", {
        "commands": _BATCH_WITH_GRAPH_PATCH,
        **batch_options,
    }))

    assert payload.get("_error") == "INVALID_OPERATION"
    connection.send_command.assert_not_called()


@pytest.mark.parametrize(
    ("field", "commands"),
    [
        ("steps", _BATCH_WITH_GRAPH_PATCH),
        ("commands", json.dumps(_BATCH_WITH_GRAPH_PATCH)),
    ],
)
def test_batch_query_rejects_graph_apply_patch_from_steps_alias_and_json_string(field, commands):
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {"count": 2}}
    router = make_router("core", connection, "core docs")

    payload = json.loads(router("batch_query", {field: commands}))

    assert payload.get("_error") == "INVALID_OPERATION"
    connection.send_command.assert_not_called()


def test_core_router_handles_switch_editor_locally():
    connection = MagicMock()
    connection.port = 8742
    connection._pid = 1000

    router = make_router("core", connection, "core docs")
    editors = [
        _editor(8742, 1000, "2026-01-01T00:00:00Z"),
        _editor(8743, 2000, "2026-01-01T01:00:00Z"),
    ]
    with patch("cortex_mcp.tools.routers._discover_all_editors", return_value=editors), patch(
        "cortex_mcp.tools.routers._is_editor_alive", return_value=True
    ):
        payload = json.loads(router("switch_editor", {"pid": 2000}))

    connection.retarget.assert_called_once_with(8743, 2000, "")
    connection.send_command.assert_not_called()
    assert payload["pid"] == 2000


def test_core_router_handles_schema_status_locally(tmp_path):
    from cortex_mcp.schema_generator import _render_meta

    schema_dir = tmp_path / ".cortex" / "schema"
    data_dir = schema_dir / "data"
    data_dir.mkdir(parents=True)
    (schema_dir / "_catalog.md").write_text(
        f"# Catalog\n\n{_render_meta('catalog')}\n",
        encoding="utf-8",
    )
    (schema_dir / "blueprints.md").write_text(
        f"# Blueprints\n\n{_render_meta('blueprints')}\n",
        encoding="utf-8",
    )
    (data_dir / "_index.md").write_text(
        f"# Data\n\n{_render_meta('data-index')}\n",
        encoding="utf-8",
    )
    (data_dir / "structs.md").write_text(
        f"# Structs\n\n{_render_meta('data-structs')}\n",
        encoding="utf-8",
    )
    (schema_dir / ".meta.json").write_text(
        json.dumps({
            "files": {
                "_catalog.md": "2026-03-14T12:00:00Z",
                "blueprints.md": "2026-03-14T12:01:00Z",
                "data/_index.md": "2026-03-14T12:02:00Z",
                "data/structs.md": "2026-03-14T12:03:00Z",
            }
        }),
        encoding="utf-8",
    )

    router = make_router("core", MagicMock(), "core docs")
    with patch("cortex_mcp.tools.routers.get_schema_dir", return_value=schema_dir):
        payload = json.loads(router("schema_status"))

    assert payload["exists"] is True
    assert payload["schema_dir"] == str(schema_dir)
    assert payload["catalog"]["generated"] == "2026-03-14T12:00:00Z"
    assert payload["current_schema_version"] == 3
    assert payload["domains"]["blueprints"] == {
        "file": "blueprints.md",
        "generated": "2026-03-14T12:01:00Z",
        "schema_version": 3,
        "version_current": True,
    }
    assert payload["domains"]["data"]["files"] == {
        "_index.md": "2026-03-14T12:02:00Z",
        "structs.md": "2026-03-14T12:03:00Z",
    }


@pytest.mark.parametrize("sidecar_content", [None, "{not valid json"])
def test_schema_status_reports_unknown_for_missing_or_corrupt_sidecar(tmp_path, sidecar_content):
    from cortex_mcp.schema_generator import _render_meta

    schema_dir = tmp_path / ".cortex" / "schema"
    schema_dir.mkdir(parents=True)
    data_dir = schema_dir / "data"
    data_dir.mkdir()
    (schema_dir / "_catalog.md").write_text(_render_meta("catalog"), encoding="utf-8")
    (schema_dir / "blueprints.md").write_text(_render_meta("blueprints"), encoding="utf-8")
    (data_dir / "_index.md").write_text(_render_meta("data-index"), encoding="utf-8")
    if sidecar_content is not None:
        (schema_dir / ".meta.json").write_text(sidecar_content, encoding="utf-8")

    router = make_router("core", MagicMock(), "core docs")
    with patch("cortex_mcp.tools.routers.get_schema_dir", return_value=schema_dir):
        payload = json.loads(router("schema_status"))

    assert payload["catalog"]["generated"] == "unknown"
    assert payload["domains"]["blueprints"]["generated"] == "unknown"
    assert payload["domains"]["blueprints"]["schema_version"] == 3
    assert payload["domains"]["blueprints"]["version_current"] is True
    assert payload["domains"]["data"]["generated"] == "unknown"
    assert payload["domains"]["data"]["files"] == {"_index.md": "unknown"}


def test_core_router_enriches_get_status_with_editor_discovery():
    connection = MagicMock()
    connection.port = 8743
    connection._pid = 2000
    connection.send_command.return_value = {
        "data": {
            "plugin_version": "1.0.0",
            "engine_version": "5.6",
            "project_name": "CortexSandbox",
        }
    }
    router = make_router("core", connection, "core docs")
    editors = [
        _editor(8742, 1000, "2026-01-01T00:00:00Z"),
        _editor(8743, 2000, "2026-01-01T01:00:00Z"),
    ]

    with patch("cortex_mcp.tools.routers._discover_all_editors", return_value=editors):
        payload = json.loads(router("get_status"))

    assert payload["connected_editor"] == {"pid": 2000, "port": 8743}
    assert len(payload["available_editors"]) == 2
    connection.send_command.assert_called_once_with("get_status")


def test_core_router_prefers_live_discovered_editor_for_connected_editor():
    connection = MagicMock()
    connection.port = 8742
    connection._pid = 99180
    connection.send_command.return_value = {
        "data": {
            "plugin_version": "1.0.0",
            "engine_version": "5.6",
            "project_name": "CortexSandbox",
        }
    }
    router = make_router("core", connection, "core docs")
    editors = [
        _editor(8742, 93488, "2026-04-30T16:00:35Z"),
    ]

    with patch("cortex_mcp.tools.routers._discover_all_editors", return_value=editors):
        payload = json.loads(router("get_status"))

    assert payload["connected_editor"] == {"pid": 93488, "port": 8742}
    assert payload["available_editors"] == [
        {"pid": 93488, "port": 8742, "started_at": "2026-04-30T16:00:35Z"}
    ]


def test_core_router_get_status_reports_project_path_of_connected_editor():
    """Two instances share project_name; project_path tells them apart."""
    connection = MagicMock()
    connection.port = 8742
    connection._pid = 1000
    connection.send_command.return_value = {"data": {"project_name": "CortexSandbox"}}
    router = make_router("core", connection, "core docs")
    editors = [
        dataclasses.replace(
            _editor(8742, 1000, "2026-01-01T00:00:00Z"),
            project_path="C:/Root/CortexSandboxMirror/CortexSandbox.uproject",
        )
    ]

    with patch("cortex_mcp.tools.routers._discover_all_editors", return_value=editors):
        payload = json.loads(router("get_status"))

    assert payload["connected_editor"] == {
        "pid": 1000,
        "port": 8742,
        "project_path": "C:/Root/CortexSandboxMirror/CortexSandbox.uproject",
    }


def test_core_router_uses_cached_send_for_get_data_catalog():
    connection = MagicMock()
    connection.send_command_cached.return_value = {"success": True, "data": {"datatables": []}}

    router = make_router("core", connection, "core docs")
    payload = json.loads(router("get_data_catalog"))

    assert payload["datatables"] == []
    connection.send_command_cached.assert_called_once_with(
        "data.get_data_catalog",
        {},
        ttl=600,
    )
    connection.send_command.assert_not_called()


def test_core_router_uses_cached_send_for_get_operation_schema():
    """Router descriptions tell the model to fetch core.get_operation_schema before unfamiliar
    commands, so the response is a cached read (issue #224 item 11): identical consecutive calls
    are one round trip, invalidated on the next write like every other cached read."""
    connection = UEConnection(port=99999)
    connection.connect = lambda: None
    dispatched = []

    def send_and_receive(command, params=None, timeout=None):
        dispatched.append((command, dict(params or {})))
        if command == "core.get_operation_schema":
            return {"success": True, "data": {"domain": "core", "command": "get_operation_schema", "params": []}}
        return {"success": True, "data": {"saved": True}}

    connection._send_and_receive = send_and_receive
    router = make_router("core", connection, "core docs")
    schema_params = {"domain": "core", "command": "save_asset"}

    first = json.loads(router("get_operation_schema", schema_params))
    second = json.loads(router("get_operation_schema", schema_params))

    assert first["command"] == "get_operation_schema"
    assert second["command"] == "get_operation_schema"
    assert [command for command, _ in dispatched] == ["core.get_operation_schema"]

    # A write through the same connection drops the cached schema.
    router("save_asset", {"asset_path": "/Game/Data/DT_TestSimple"})
    router("get_operation_schema", schema_params)

    assert [command for command, _ in dispatched] == [
        "core.get_operation_schema",
        "core.save_asset",
        "core.get_operation_schema",
    ]


# --- agent-facing capability inventory and catalog selections (Task 8) ---

CAPABILITIES_FIXTURE = Path(__file__).parent / "fixtures" / "capabilities_cache_full.json"


def _capability_document() -> dict:
    """Fixture-derived capability document that fits the MCP response budget.

    The complete live document (~118k compact characters) exceeds MAX_RESPONSE_CHARS, so the
    facade regressions use the fixture's real records for two domains: that exercises the names
    projection and the full inventory instead of the size refusal.
    """
    full = json.loads(CAPABILITIES_FIXTURE.read_text(encoding="utf-8"))
    return {
        "plugin_version": full["plugin_version"],
        "domains": {name: full["domains"][name] for name in ("core", "reflect")},
    }


def _command_names(document: dict) -> dict:
    return {
        domain: [command["name"] for command in body["commands"]]
        for domain, body in document["domains"].items()
    }


def _dispatched_commands(connection) -> list:
    """Every recorded dispatch, whichever send path the facade uses."""
    return list(connection.send_command.call_args_list) + list(
        connection.send_command_cached.call_args_list
    )


def _command_call(connection, command: str):
    """The single recorded dispatch of one native command."""
    calls = [call for call in _dispatched_commands(connection) if call.args[0] == command]
    assert len(calls) == 1, calls
    return calls[0]


def _native_params(call) -> dict:
    return call.args[1] if len(call.args) > 1 and call.args[1] is not None else {}


def test_core_router_names_detail_projects_command_names_only():
    """core_cmd(get_capabilities, detail=names) is a Python-owned names-only projection."""
    capabilities = _capability_document()
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": capabilities}
    connection.send_command_cached.return_value = {"success": True, "data": capabilities}

    router = make_router("core", connection, "core docs")
    payload = json.loads(router("get_capabilities", {"detail": "names"}))

    assert payload.get("_error") is None, payload
    assert sorted(payload["domains"]) == sorted(capabilities["domains"])
    assert {
        domain: body["commands"] for domain, body in payload["domains"].items()
    } == _command_names(capabilities)

    # The Python-owned selector never reaches the editor: native get_capabilities has no detail
    # parameter, and the facade makes exactly one native call.
    calls = _dispatched_commands(connection)
    assert len(calls) == 1, calls
    assert calls[0].args[0].endswith("get_capabilities"), calls[0].args
    assert "detail" not in _native_params(calls[0])


def test_core_router_capabilities_default_view_is_names_only():
    """The agent-facing default is detail=names (design §3.4)."""
    capabilities = _capability_document()
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": capabilities}
    connection.send_command_cached.return_value = {"success": True, "data": capabilities}

    router = make_router("core", connection, "core docs")
    payload = json.loads(router("get_capabilities"))

    assert payload.get("_error") is None, payload
    assert sorted(payload["domains"]) == sorted(capabilities["domains"])
    assert all(
        isinstance(command, str)
        for domain in payload["domains"].values()
        for command in domain["commands"]
    )


def test_core_router_names_view_keeps_full_signatures_available():
    """A projected read never truncates the authoritative capabilities.

    detail=full still exposes the complete signature inventory, and a subsequent live
    operation-schema read still carries its params.
    """
    capabilities = _capability_document()

    def _dispatch(command, params=None, **_kwargs):
        if command.endswith("get_capabilities"):
            return {"success": True, "data": capabilities}
        if command == "core.get_operation_schema":
            return {
                "success": True,
                "data": {
                    "source": "live_editor",
                    "domain": params.get("domain"),
                    "command": params.get("command"),
                    "params": [{"name": "items", "type": "array", "required": True}],
                },
            }
        raise AssertionError(f"unexpected native command: {command}")

    connection = MagicMock()
    connection.send_command.side_effect = _dispatch
    connection.send_command_cached.side_effect = _dispatch
    router = make_router("core", connection, "core docs")

    names_view = json.loads(router("get_capabilities", {"detail": "names"}))
    assert names_view.get("_error") is None, names_view
    assert all(
        isinstance(command, str)
        for domain in names_view["domains"].values()
        for command in domain["commands"]
    )

    full_view = json.loads(router("get_capabilities", {"detail": "full"}))
    assert full_view.get("_error") is None, full_view
    core_commands = {
        command["name"]: command for command in full_view["domains"]["core"]["commands"]
    }
    assert core_commands["save_asset"]["params"], "detail=full must keep the signature inventory"

    schema = json.loads(router("get_operation_schema", {"domain": "core", "command": "save_asset"}))
    assert schema["source"] == "live_editor"
    assert schema["params"] == [{"name": "items", "type": "array", "required": True}]


def test_catalog_selection_params_are_forwarded_by_data_and_core_facades():
    """Both facades forward sections/include_asset_paths so the cache key includes them."""
    selection = {"sections": ["datatables"], "include_asset_paths": True}

    data_connection = MagicMock()
    data_connection.send_command.return_value = {"success": True, "data": {"datatables": []}}
    data_router = make_router("data", data_connection, "data docs")
    assert json.loads(data_router("get_data_catalog", dict(selection)))["datatables"] == []
    data_call = _command_call(data_connection, "data.get_data_catalog")
    assert data_call.args[1] == selection

    core_connection = MagicMock()
    core_connection.send_command_cached.return_value = {"success": True, "data": {"datatables": []}}
    core_router = make_router("core", core_connection, "core docs")
    assert json.loads(core_router("get_data_catalog", dict(selection)))["datatables"] == []
    core_call = _command_call(core_connection, "data.get_data_catalog")
    assert core_call.args[1] == selection


def test_core_router_dispatches_normal_commands_via_tcp():
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {"saved": True}}

    router = make_router("core", connection, "core docs")
    payload = json.loads(router("save_asset", {"asset_path": "/Game/Test"}))

    assert payload["saved"] is True
    connection.send_command.assert_called_once_with(
        "core.save_asset",
        {"asset_path": "/Game/Test"},
    )


@pytest.mark.parametrize("bad", [float("nan"), float("inf"), float("-inf")])
@pytest.mark.parametrize("name", ["timeout", "timeout_s"])
def test_wait_ready_non_finite_timeout_falls_back_to_default_window(bad, name):
    from cortex_mcp.tools.routers import _dispatch_timeout

    assert _dispatch_timeout("editor.wait_ready", {name: bad}) == 150.0


@pytest.mark.parametrize(
    ("command", "params", "expected_timeout"),
    [
        ("wait_ready", {}, 150.0),
        ("wait_ready", {"timeout": 300}, 330.0),
        ("wait_ready", {"timeout_s": 300}, 330.0),
        ("live_coding_compile", {}, 1830.0),
    ],
)
def test_editor_router_widens_receive_window_for_deferred_turnaround_commands(command, params, expected_timeout):
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {"ready": True}}

    router = make_router("editor", connection, "editor docs")
    payload = json.loads(router(command, params))

    assert payload["ready"] is True
    connection.send_command.assert_called_once_with(
        f"editor.{command}",
        params,
        timeout=expected_timeout,
    )


@pytest.mark.parametrize(
    ("domain", "command", "params"),
    [
        ("data", "plan_type_replacement", {"user_type": "/Game/Ripper/UDS_A", "native_type": "/Script/Ripper.RipA"}),
        ("data", "verify_type_replacement", {"plan_path": "Saved/CortexTypeReplacement/UDS_A.plan.json", "save": False}),
        ("blueprint", "compile_all", {"path_prefix": "/Game/Ripper", "out_path": "x.json"}),
        ("blueprint", "export_migration_analysis", {"path_prefix": "/Game/Ripper", "out_path": "x.jsonl"}),
        ("level", "export_class_instances", {"class": "A", "maps": ["/Game/M"], "out_path": "x.json"}),
        ("reflect", "export_dependency_graph", {"path_prefixes": ["/Game/Ripper"], "out_path": "x.json"}),
        ("reflect", "find_duplicate_graphs", {"path_prefixes": ["/Game/Ripper"]}),
        ("reflect", "find_interface_implementers", {"interface": "/Game/Ripper/BPI_A", "path_prefixes": ["/Game/Ripper"]}),
        ("reflect", "find_name_lookups", {"path_prefixes": ["/Game/Ripper"]}),
        ("reflect", "find_type_usages", {"user_type": "/Game/Ripper/UDS_A", "path_prefixes": ["/Game/Ripper"]}),
        ("statetree", "replace_node", {"asset_path": "/Game/ST_A", "node_id": "N", "expected_fingerprint": {"hash": "h"}}),
        ("statetree", "get_runtime_state", {"asset_path": "/Game/ST_A"}),
        ("anim", "rebind_function", {"asset_path": "/Game/ABP_A", "from": "F", "to": "G", "expected_fingerprint": {"hash": "h"}}),
    ],
)
def test_router_widens_receive_window_for_long_synchronous_commands(domain, command, params):
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {"ok": True}}

    router = make_router(domain, connection, f"{domain} docs")
    payload = json.loads(router(command, params))

    assert payload["ok"] is True
    connection.send_command.assert_called_once_with(f"{domain}.{command}", params, timeout=1800.0)


@pytest.mark.parametrize(
    "qualified",
    [
        "data.plan_type_replacement",
        "data.verify_type_replacement",
        "blueprint.export_migration_analysis",
        "reflect.export_dependency_graph",
        "reflect.find_duplicate_graphs",
        "reflect.find_interface_implementers",
        "reflect.find_name_lookups",
        "reflect.find_type_usages",
        "statetree.replace_node",
        "statetree.get_runtime_state",
        "anim.rebind_function",
    ],
)
def test_dispatch_timeout_is_the_long_window_for_whole_project_scans(qualified):
    from cortex_mcp.tools.routers import _dispatch_timeout

    assert _dispatch_timeout(qualified, {}) == 1800.0


def test_material_get_statistics_compile_gets_the_long_window():
    from cortex_mcp.tools.routers import _dispatch_timeout

    assert _dispatch_timeout("material.get_statistics", {}) is None
    assert _dispatch_timeout("material.get_statistics", {"compile": False}) is None
    assert _dispatch_timeout("material.get_statistics", {"compile": "true"}) is None
    assert _dispatch_timeout("material.get_statistics", {"compile": True}) == 1800.0


def test_material_compile_gets_the_long_window():
    from cortex_mcp.tools.routers import _dispatch_timeout

    assert _dispatch_timeout("material.compile", {"asset_path": "/Game/M_A"}) == 1800.0


@pytest.mark.parametrize(
    ("params", "expected_timeout"),
    [
        ({}, 90.0),
        ({"timeout_seconds": 600}, 630.0),
        ({"timeout_seconds": float("nan")}, 90.0),
        ({"timeout_seconds": True}, 90.0),
        ({"timeout_seconds": "600"}, 90.0),
        ({"timeout_seconds": -100}, 90.0),
    ],
)
def test_sample_runtime_pose_receive_window_covers_its_real_time_budget(params, expected_timeout):
    from cortex_mcp.tools.routers import _dispatch_timeout

    assert _dispatch_timeout("anim.sample_runtime_pose", params) == expected_timeout


@pytest.mark.parametrize(
    ("params", "expected_timeout"),
    [
        ({}, 60.0),
        ({"timeout_seconds": 300}, 330.0),
        ({"timeout_seconds": "300"}, 60.0),
    ],
)
def test_capture_stats_receive_window_covers_its_capture_deadline(params, expected_timeout):
    from cortex_mcp.tools.routers import _dispatch_timeout

    assert _dispatch_timeout("editor.capture_stats", params) == expected_timeout


@pytest.mark.parametrize(
    "qualified",
    ["editor.get_frame_timing", "editor.capture_gpu", "editor.csv_profile"],
)
@pytest.mark.parametrize(
    ("params", "expected_timeout"),
    [
        ({}, 60.0),
        ({"timeout_seconds": 300}, 330.0),
        ({"timeout_seconds": "300"}, 60.0),
        ({"timeout_seconds": True}, 60.0),
        ({"timeout_seconds": float("nan")}, 60.0),
    ],
)
def test_perf_capture_receive_window_covers_its_deadline(qualified, params, expected_timeout):
    from cortex_mcp.tools.routers import _dispatch_timeout

    assert _dispatch_timeout(qualified, params) == expected_timeout


@pytest.mark.parametrize(
    ("params", "expected_timeout"),
    [
        ({}, 45.0),
        ({"timeout_seconds": 120}, 150.0),
        ({"timeout_seconds": "120"}, 45.0),
        ({"timeout_seconds": -1}, 45.0),
    ],
)
def test_trace_stop_receive_window_covers_its_flush_deadline(params, expected_timeout):
    from cortex_mcp.tools.routers import _dispatch_timeout

    assert _dispatch_timeout("editor.trace_stop", params) == expected_timeout


def test_synchronous_perf_commands_keep_the_default_window():
    from cortex_mcp.tools.routers import _dispatch_timeout

    assert _dispatch_timeout("editor.memory", {}) is None
    assert _dispatch_timeout("editor.trace_start", {}) is None


def test_blueprint_router_uses_cached_send_for_discovery_reads():
    connection = MagicMock()
    connection.send_command_cached.return_value = {
        "success": True,
        "data": {"properties": {"OpenSeq": {"accepted_formats": ["Bare component name"]}}},
    }

    router = make_router("blueprint", connection, "blueprint docs")
    payload = json.loads(router("list_settable_defaults", {"asset_path": "/Game/Test/BP_Discovery"}))

    assert "OpenSeq" in payload["properties"]
    connection.send_command_cached.assert_called_once_with(
        "blueprint.list_settable_defaults",
        {"asset_path": "/Game/Test/BP_Discovery"},
        ttl=300,
    )
    connection.send_command.assert_not_called()


def test_register_router_tools_registers_all_domains():
    mcp = MockMCP()
    connection = MagicMock()
    docstrings = {domain: f"{domain} docs" for domain in CORE_DOMAINS}

    register_router_tools(mcp, connection, docstrings)

    assert set(mcp.tools) == {f"{domain}_cmd" for domain in CORE_DOMAINS}
    assert mcp.tools["core_cmd"]["description"] == "core docs"


def test_register_router_tools_includes_gen_when_passed():
    """When gen is in the domains tuple, gen_cmd should be registered."""
    mcp = MockMCP()
    connection = MagicMock()
    domains = CORE_DOMAINS + ("gen",)
    docstrings = {domain: f"{domain} docs" for domain in domains}

    register_router_tools(mcp, connection, docstrings, domains)

    assert "gen_cmd" in mcp.tools
    assert set(mcp.tools) == {f"{domain}_cmd" for domain in domains}


def test_register_router_tools_excludes_gen_by_default():
    """Default registration should not include gen_cmd."""
    mcp = MockMCP()
    connection = MagicMock()
    docstrings = {domain: f"{domain} docs" for domain in CORE_DOMAINS}

    register_router_tools(mcp, connection, docstrings)

    assert "gen_cmd" not in mcp.tools


def test_register_router_tools_excludes_anim_by_default():
    mcp = MockMCP()
    connection = MagicMock()
    docstrings = {domain: f"{domain} docs" for domain in CORE_DOMAINS}

    register_router_tools(mcp, connection, docstrings)

    assert "anim_cmd" not in mcp.tools


def test_register_router_tools_includes_anim_when_passed():
    mcp = MockMCP()
    connection = MagicMock()
    domains = CORE_DOMAINS + ("anim",)
    docstrings = {domain: f"{domain} docs" for domain in domains}

    register_router_tools(mcp, connection, docstrings, domains)

    assert "anim_cmd" in mcp.tools


def test_register_explicit_tools_includes_anim_from_live_cache(monkeypatch):
    monkeypatch.setattr(
        server,
        "load_capabilities_cache",
        lambda: {"domains": {"anim": {"commands": []}}},
    )

    mcp = MockMCP()
    connection = MagicMock()

    server._register_explicit_tools(mcp, connection)

    assert "anim_cmd" in mcp.tools


def test_register_router_tools_includes_statetree_cmd():
    """Default registration should include the StateTree router."""
    mcp = MockMCP()
    connection = MagicMock()
    docstrings = {domain: f"{domain} docs" for domain in CORE_DOMAINS}

    register_router_tools(mcp, connection, docstrings)

    assert "statetree_cmd" in mcp.tools


def test_data_router_forwards_update_string_table_payload():
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {
            "string_table_path": "/Game/Data/ST_CodexEntries",
            "dry_run": True,
            "before": {"key_count": 2},
            "after": {"key_count": 2},
            "renamed": [],
            "collisions": [],
            "missing_keys": [],
            "invalid_operations": [],
            "operation_results": [],
        },
    }

    router = make_router("data", connection, "data docs")
    payload = json.loads(router("update_string_table", {
        "string_table_path": "/Game/Data/ST_CodexEntries",
        "operations": [{"type": "replace_all", "old_prefix": "entry.", "new_prefix": ""}],
        "dry_run": True,
    }))

    assert payload["dry_run"] is True
    connection.send_command.assert_called_once_with(
        "data.update_string_table",
        {
            "string_table_path": "/Game/Data/ST_CodexEntries",
            "operations": [{"type": "replace_all", "old_prefix": "entry.", "new_prefix": ""}],
            "dry_run": True,
        },
    )


def test_data_router_forwards_apply_import_ops_json_payload():
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {
            "status": "dry_run_ok",
            "success": True,
            "partial": False,
            "dry_run": True,
            "applied": False,
            "schema_version": 1,
            "queue_id": "quest-import",
            "ops_sha256": "0123456789abcdef",
            "warnings": [],
            "errors": [],
            "files_written": ["Saved/CortexImports/report.json"],
            "targets_touched": [],
            "counts": {
                "operations": 1,
                "validated": 1,
                "previewed": 1,
                "attempted": 0,
                "applied": 0,
                "changed": 0,
                "no_op": 0,
                "failed": 0,
                "skipped": 0,
                "warnings": 0,
                "errors": 0,
                "save_requested": 0,
                "saved": 0,
                "save_failed": 0,
                "dirty_packages": 0,
            },
            "report_path": "Saved/CortexImports/report.json",
            "canonical_report_path": "D:/Project/Saved/CortexImports/report.json",
        },
    }

    router = make_router("data", connection, "data docs")
    payload = json.loads(router("apply_import_ops_json", {
        "ops_path": "Saved/CortexImports/ops.json",
        "report_path": "Saved/CortexImports/report.json",
    }))

    assert payload["status"] == "dry_run_ok"
    assert "operations" not in payload
    assert payload["counts"]["operations"] == 1
    assert payload["files_written"] == ["Saved/CortexImports/report.json"]
    connection.send_command.assert_called_once_with(
        "data.apply_import_ops_json",
        {
            "ops_path": "Saved/CortexImports/ops.json",
            "report_path": "Saved/CortexImports/report.json",
        },
    )


def test_data_router_preserves_structured_unreal_error_details():
    connection = MagicMock()
    connection.send_command.side_effect = UECommandError(
        "data.apply_import_ops_json",
        "REPORT_WRITE_FAILED",
        "Failed to write report",
        {
            "status": "report_write_failed",
            "applied_count": 1,
            "first_error": "Failed to write report",
        },
    )

    router = make_router("data", connection, "data docs")
    payload = json.loads(router("apply_import_ops_json", {
        "ops_path": "Saved/CortexImports/ops.json",
        "report_path": "Saved/CortexImports/report.json",
    }))

    assert payload["success"] is False
    assert payload["_error"] == "REPORT_WRITE_FAILED"
    assert payload["_message"] == "Failed to write report"
    assert payload["_command"] == "data.apply_import_ops_json"
    assert payload["status"] == "report_write_failed"
    assert payload["applied_count"] == 1


def test_data_router_does_not_let_error_details_override_reserved_fields():
    connection = MagicMock()
    connection.send_command.side_effect = UECommandError(
        "data.apply_import_ops_json",
        "REPORT_WRITE_FAILED",
        "Failed to write report",
        {
            "success": True,
            "_error": "OVERRIDE",
            "_message": "override",
            "_command": "override.command",
            "status": "report_write_failed",
        },
    )

    router = make_router("data", connection, "data docs")
    payload = json.loads(router("apply_import_ops_json", {
        "ops_path": "Saved/CortexImports/ops.json",
        "report_path": "Saved/CortexImports/report.json",
    }))

    assert payload["success"] is False
    assert payload["_error"] == "REPORT_WRITE_FAILED"
    assert payload["_message"] == "Failed to write report"
    assert payload["_command"] == "data.apply_import_ops_json"
    assert payload["status"] == "report_write_failed"


def test_data_router_forwards_export_bulk_payload():
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {
            "success": True,
            "partial": False,
            "out_dir": "D:/Project/Saved/CortexExports",
            "files_written": ["Saved/CortexExports/quests.json"],
            "targets_touched": ["/Game/Data/DT_Quests"],
            "counts": {
                "items": 1,
                "succeeded": 1,
                "failed": 0,
                "skipped": 0,
            },
            "items": [{"name": "quests", "type": "datatable", "status": "written"}],
            "warnings": [],
            "errors": [],
        },
    }

    router = make_router("data", connection, "data docs")
    payload = json.loads(
        router(
            "export_bulk_json",
            {
                "out_dir": "Saved/CortexExports",
                "items": [
                    {
                        "type": "datatable",
                        "name": "quests",
                        "table_path": "/Game/Data/DT_Quests",
                        "out_path": "quests.json",
                    }
                ],
            },
        )
    )

    assert payload["counts"]["succeeded"] == 1
    assert payload["files_written"] == ["Saved/CortexExports/quests.json"]
    connection.send_command.assert_called_once_with(
        "data.export_bulk_json",
        {
            "out_dir": "Saved/CortexExports",
            "items": [
                {
                    "type": "datatable",
                    "name": "quests",
                    "table_path": "/Game/Data/DT_Quests",
                    "out_path": "quests.json",
                }
            ],
        },
    )


def test_data_router_forwards_compare_data_json_payload():
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {
            "success": True,
            "partial": False,
            "warnings": [],
            "errors": [],
            "files_written": ["Saved/CortexReports/report.json"],
            "targets_touched": [],
            "counts": {"added": 0, "removed": 0, "changed": 1},
            "mode": "datatable_rows",
            "report_path": "Saved/CortexReports/report.json",
            "canonical_report_path": "D:/Project/Saved/CortexReports/report.json",
            "report_bytes": 512,
        },
    }

    router = make_router("data", connection, "data docs")
    payload = json.loads(
        router(
            "compare_data_json",
            {
                "left_path": "Saved/CortexExports/left.json",
                "right_path": "Saved/CortexExports/right.json",
                "report_path": "Saved/CortexReports/report.json",
                "mode": "datatable_rows",
            },
        )
    )

    assert payload["counts"]["changed"] == 1
    connection.send_command.assert_called_once_with(
        "data.compare_data_json",
        {
            "left_path": "Saved/CortexExports/left.json",
            "right_path": "Saved/CortexExports/right.json",
            "report_path": "Saved/CortexReports/report.json",
            "mode": "datatable_rows",
        },
    )


def test_data_router_forwards_export_schema_json_payload():
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {
            "success": True,
            "partial": False,
            "warnings": [],
            "errors": [],
            "files_written": ["Saved/CortexExports/schema.json"],
            "targets_touched": [],
            "counts": {"datatables": 1, "structs": 3, "data_asset_classes": 1, "string_tables": 1},
            "out_path": "Saved/CortexExports/schema.json",
            "canonical_out_path": "D:/Project/Saved/CortexExports/schema.json",
            "bytes_written": 1024,
        },
    }

    router = make_router("data", connection, "data docs")
    payload = json.loads(router("export_schema_json", {"out_path": "Saved/CortexExports/schema.json"}))

    assert payload["counts"]["structs"] == 3
    connection.send_command.assert_called_once_with(
        "data.export_schema_json",
        {"out_path": "Saved/CortexExports/schema.json"},
    )


def test_router_rejects_top_level_operation_fields():
    connection = MagicMock()
    router = make_router("graph", connection, "graph docs")
    strict = strict_router_tool(router, "graph")
    payload = json.loads(strict("add_node", None, node_class="UK2Node_VariableGet", asset_path="/Game/BP_X"))
    assert payload["_error"] == "INVALID_INVOCATION_SHAPE"
    assert payload["canonical_shape"] == {"command": "string", "params": "object"}
    connection.send_command.assert_not_called()


def test_registered_router_rejects_top_level_operation_fields_locally():
    from mcp.server.fastmcp import FastMCP

    connection = MagicMock()
    mcp = FastMCP("router-contract-test")
    register_router_tools(mcp, connection, {"graph": "graph docs"}, domains=("graph",))

    payload = _call_tool_payload(mcp, "graph_cmd", {
        "command": "add_node",
        "node_class": "UK2Node_VariableGet",
        "asset_path": "/Game/BP_X",
    })

    assert payload["_error"] == "INVALID_INVOCATION_SHAPE"
    assert payload["canonical_shape"] == {"command": "string", "params": "object"}
    connection.send_command.assert_not_called()


def test_registered_router_rejects_non_object_params_locally():
    from mcp.server.fastmcp import FastMCP

    connection = MagicMock()
    mcp = FastMCP("router-contract-test")
    register_router_tools(mcp, connection, {"graph": "graph docs"}, domains=("graph",))

    payload = _call_tool_payload(mcp, "graph_cmd", {
        "command": "add_node",
        "params": ["not", "an", "object"],
    })

    assert payload["_error"] == "INVALID_INVOCATION_SHAPE"
    assert payload["canonical_shape"] == {"command": "string", "params": "object"}
    connection.send_command.assert_not_called()


def test_batch_query_rejects_empty_commands_locally():
    connection = MagicMock()
    router = make_router("core", connection, "core docs")
    strict = strict_router_tool(router, "core")
    payload = json.loads(strict("batch_query", {"commands": []}))
    assert payload["_error"] == "INVALID_INVOCATION_SHAPE"
    connection.send_command.assert_not_called()


def test_batch_query_rejects_missing_commands_locally():
    connection = MagicMock()
    router = make_router("core", connection, "core docs")
    strict = strict_router_tool(router, "core")
    payload = json.loads(strict("batch_query", {}))
    assert payload["_error"] == "INVALID_INVOCATION_SHAPE"
    connection.send_command.assert_not_called()


def test_registered_batch_query_rejects_missing_commands_locally():
    from mcp.server.fastmcp import FastMCP

    connection = MagicMock()
    mcp = FastMCP("router-contract-test")
    register_router_tools(mcp, connection, {"core": "core docs"}, domains=("core",))

    payload = _call_tool_payload(mcp, "core_cmd", {"command": "batch_query", "params": {}})

    assert payload["_error"] == "INVALID_INVOCATION_SHAPE"
    assert payload["canonical_shape"] == {"command": "string", "params": "object"}
    connection.send_command.assert_not_called()


def test_batch_query_rejects_empty_steps_alias_locally():
    connection = MagicMock()
    router = make_router("core", connection, "core docs")
    strict = strict_router_tool(router, "core")
    payload = json.loads(strict("batch_query", {"steps": []}))
    assert payload["_error"] == "INVALID_INVOCATION_SHAPE"
    connection.send_command.assert_not_called()


def test_batch_query_forwards_steps_alias_as_commands():
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {"results": [{"index": 0, "success": True}], "count": 1},
    }
    router = make_router("core", connection, "core docs")
    strict = strict_router_tool(router, "core")
    payload = json.loads(strict("batch_query", {
        "steps": [{"command": "graph.add_node", "params": {"asset_path": "/Game/BP_X"}}],
        "stop_on_error": True,
        "rollback_on_error": True,
        "verify_rollback": True,
    }))
    assert payload["count"] == 1
    connection.send_command.assert_called_once_with(
        "batch",
        {
            "commands": [{"command": "graph.add_node", "params": {"asset_path": "/Game/BP_X"}}],
            "stop_on_error": True,
            "rollback_on_error": True,
            "verify_rollback": True,
        },
    )


def test_batch_query_forwards_rollback_params():
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {"results": [{"index": 0, "success": True}], "count": 1},
    }
    router = make_router("core", connection, "core docs")
    strict = strict_router_tool(router, "core")
    payload = json.loads(strict("batch_query", {
        "commands": [{"command": "graph.add_node", "params": {"asset_path": "/Game/BP_X"}}],
        "stop_on_error": True,
        "rollback_on_error": True,
        "verify_rollback": True,
    }))
    assert payload["count"] == 1
    connection.send_command.assert_called_once_with(
        "batch",
        {
            "commands": [{"command": "graph.add_node", "params": {"asset_path": "/Game/BP_X"}}],
            "stop_on_error": True,
            "rollback_on_error": True,
            "verify_rollback": True,
        },
    )


def test_register_router_tools_disables_structured_output_for_replay_only():
    """A Replay reply is budgeted as one encoded envelope, so its tool opts out of the SDK's
    duplicate text plus structuredContent wrapping while every other domain keeps auto-detection."""
    mcp = MockMCP()
    connection = MagicMock()
    domains = tuple(CORE_DOMAINS) + ("replay",)
    docstrings = {domain: f"{domain} docs" for domain in domains}

    register_router_tools(mcp, connection, docstrings, domains)

    assert mcp.tools["replay_cmd"]["options"]["structured_output"] is False
    for domain in CORE_DOMAINS:
        assert mcp.tools[f"{domain}_cmd"]["options"]["structured_output"] is None


def _counting_connection():
    from cortex_mcp.tcp_client import UEConnection

    conn = UEConnection(port=99999)
    conn.connect = lambda: None
    sent = []
    state = {"components": ["Root"]}

    def send(command, params=None, timeout=None):
        sent.append(command)
        if command == "blueprint.add_scs_component":
            state["components"].append(params["name"])
        if command == "blueprint.rename_scs_component":
            raise UECommandError(command, "COMPILE_FAILED", "compile failed after rename")
        return {"success": True, "data": {"components": list(state["components"])}}

    conn._send_and_receive = send
    return conn, sent


def test_cached_read_is_refetched_after_a_write_in_the_same_session():
    from cortex_mcp.tools.routers import make_router

    conn, sent = _counting_connection()
    blueprint_cmd = make_router("blueprint", conn, "doc")
    read_params = {"asset_path": "/Game/BP_Door"}

    first = json.loads(blueprint_cmd("list_scs_components", read_params))
    assert first["components"] == ["Root"]
    assert json.loads(blueprint_cmd("list_scs_components", read_params)) == first
    assert sent == ["blueprint.list_scs_components"]

    blueprint_cmd("add_scs_component", {"asset_path": "/Game/BP_Door", "name": "Hinge", "class": "SceneComponent"})

    after = json.loads(blueprint_cmd("list_scs_components", read_params))
    assert after["components"] == ["Root", "Hinge"]
    assert sent == [
        "blueprint.list_scs_components",
        "blueprint.add_scs_component",
        "blueprint.list_scs_components",
    ]


def test_cached_read_survives_other_reads():
    from cortex_mcp.tools.routers import make_router

    conn, sent = _counting_connection()
    blueprint_cmd = make_router("blueprint", conn, "doc")
    read_params = {"asset_path": "/Game/BP_Door"}

    blueprint_cmd("list_scs_components", read_params)
    blueprint_cmd("get_info", {"asset_path": "/Game/BP_Door"})
    blueprint_cmd("list_scs_components", read_params)

    assert sent == ["blueprint.list_scs_components", "blueprint.get_info"]


def test_cached_read_is_refetched_after_a_write_from_another_domain_or_a_failed_write():
    from cortex_mcp.tools.routers import make_router

    conn, sent = _counting_connection()
    blueprint_cmd = make_router("blueprint", conn, "doc")
    core_cmd = make_router("core", conn, "doc")
    read_params = {"asset_path": "/Game/BP_Door"}

    blueprint_cmd("list_scs_components", read_params)
    core_cmd("delete_asset", {"asset_path": "/Game/BP_Door"})
    blueprint_cmd("list_scs_components", read_params)
    assert sent.count("blueprint.list_scs_components") == 2

    # A write that fails may still have applied in part.
    failed = json.loads(blueprint_cmd("rename_scs_component", {"asset_path": "/Game/BP_Door"}))
    assert failed["_error"] == "COMPILE_FAILED"
    blueprint_cmd("list_scs_components", read_params)
    assert sent.count("blueprint.list_scs_components") == 3



def test_cached_read_is_refetched_after_a_composite_write():
    """Composite tools forward graph.apply_patch through connection.send_command, not the router."""
    from cortex_mcp.tools.routers import make_router

    conn, sent = _counting_connection()
    blueprint_cmd = make_router("blueprint", conn, "doc")
    read_params = {"asset_path": "/Game/BP_Door"}

    blueprint_cmd("list_scs_components", read_params)
    conn.send_command("graph.apply_patch", {"asset_path": "/Game/BP_Door", "ops": []})
    blueprint_cmd("list_scs_components", read_params)

    assert sent.count("blueprint.list_scs_components") == 2


def test_cached_read_is_refetched_after_a_writable_batch_query():
    """batch_query executes arbitrary steps, including mutations, so it cannot leave cached reads."""
    from cortex_mcp.tools.routers import make_router

    conn, sent = _counting_connection()
    blueprint_cmd = make_router("blueprint", conn, "doc")
    read_params = {"asset_path": "/Game/BP_Door"}

    blueprint_cmd("list_scs_components", read_params)
    conn.send_command("core.batch_query", {
        "commands": [{"command": "blueprint.add_scs_component", "params": {"asset_path": "/Game/BP_Door"}}],
    })
    blueprint_cmd("list_scs_components", read_params)

    assert sent.count("blueprint.list_scs_components") == 2


@pytest.mark.parametrize("command", ["umg.get_live_widgets", "umg.snapshot_live_widgets"])
def test_dispatch_timeout_for_wait_for_transitions(command):
    from cortex_mcp.timeouts import _DEFERRED_TIMEOUT_MARGIN
    from cortex_mcp.tools.routers import _dispatch_timeout

    assert _dispatch_timeout(command, {}) is None
    assert _dispatch_timeout(command, {"wait_for_transitions": False}) is None
    assert _dispatch_timeout(command, {"wait_for_transitions": "true"}) is None
    assert _dispatch_timeout(command, {"wait_for_transitions": True}) == 5.0 + _DEFERRED_TIMEOUT_MARGIN
    assert _dispatch_timeout(command, {"wait_for_transitions": True, "transition_timeout": 12.0}) == 12.0 + _DEFERRED_TIMEOUT_MARGIN
    assert _dispatch_timeout(command, {"wait_for_transitions": True, "transition_timeout": "bad"}) == 5.0 + _DEFERRED_TIMEOUT_MARGIN
    assert _dispatch_timeout(command, {"wait_for_transitions": True, "transition_timeout": -2}) == 5.0 + _DEFERRED_TIMEOUT_MARGIN
    assert _dispatch_timeout("umg.diff_live_widgets", {"wait_for_transitions": True}) is None


def test_dispatch_timeout_for_record_live_widgets():
    from cortex_mcp.timeouts import _DEFERRED_TIMEOUT_MARGIN
    from cortex_mcp.tools.routers import _dispatch_timeout

    # The answer arrives after the recording window, so the socket must outlast it (default window is 60 s).
    assert _dispatch_timeout("umg.record_live_widgets", {"duration": 60}) == 60.0 + _DEFERRED_TIMEOUT_MARGIN
    assert _dispatch_timeout("umg.record_live_widgets", {"duration": 2.5}) == 2.5 + _DEFERRED_TIMEOUT_MARGIN
    # A missing or malformed duration is refused natively before any recording starts.
    assert _dispatch_timeout("umg.record_live_widgets", {}) is None
    assert _dispatch_timeout("umg.record_live_widgets", {"duration": "60"}) is None
    assert _dispatch_timeout("umg.record_live_widgets", {"duration": -1}) is None


def test_offline_discovery_exposes_issue330_commands():
    from cortex_mcp._fallback_generated import FALLBACK_COMMANDS

    qa_cmds = {cmd["name"]: cmd for cmd in FALLBACK_COMMANDS["qa"]}
    assert "interact_widget" in qa_cmds
    interact_params = {p["name"]: p for p in qa_cmds["interact_widget"]["params"]}
    assert {"actor", "action", "component", "widget_name", "x", "y", "button", "scroll_delta"}.issubset(interact_params)
    assert interact_params["actor"]["required"] is True
    assert interact_params["action"]["required"] is True

    umg_cmds = {cmd["name"]: cmd for cmd in FALLBACK_COMMANDS["umg"]}
    for name in ("get_live_widgets", "snapshot_live_widgets"):
        param_names = {p["name"] for p in umg_cmds[name]["params"]}
        assert {"wait_for_transitions", "transition_timeout"}.issubset(param_names)


@pytest.mark.parametrize(
    ("params", "expected_timeout"),
    [
        ({}, 90.0),
        ({"wait": True}, 90.0),
        ({"wait": False}, None),
        ({"timeout_seconds": 300}, 330.0),
        ({"timeout_seconds": 600}, 630.0),
        ({"timeout_seconds": "300"}, 90.0),
    ],
)
def test_niagara_compile_receive_window_covers_the_deferred_wait(params, expected_timeout):
    from cortex_mcp.tools.routers import _dispatch_timeout

    assert _dispatch_timeout("niagara.compile", params) == expected_timeout


@pytest.mark.parametrize(
    ("domain", "command", "expected"),
    [
        ("graph", "list_nodes", "graph.search_nodes"),
        ("graph", "get_node", "graph.get_subgraph"),
        ("object", "get_property", "object.get"),
        ("core", "get_referencers", "reflect.get_referencers"),
    ],
)
def test_router_dispatches_aliases_under_their_real_name(domain, command, expected):
    """Issue #504: per-command paging and response policies are keyed on the real name."""
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {}}

    make_router(domain, connection, "docs")(command, {"asset_path": "/Game/A"})

    assert connection.send_command.call_args.args[0] == expected


def test_python_and_native_alias_tables_match():
    from cortex_mcp.tools.routers import COMMAND_ALIASES

    source = Path(__file__).resolve().parents[2] / "Source/CortexCore/Private/CortexCommandRouter.cpp"
    native = dict(re.findall(r'\{ TEXT\("(\w+\.\w+)"\), TEXT\("(\w+\.\w+)"\) \}', source.read_text(encoding="utf-8")))

    assert native == COMMAND_ALIASES
