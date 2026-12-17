"""Offline contracts for core asset hygiene commands and validate_assets fix routing."""

from __future__ import annotations

import json
from pathlib import Path

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.response import (
    MAX_RESPONSE_CHARS,
    compact_json,
    format_validate_assets_fix_outcome,
)
from cortex_mcp.tcp_client import UECommandError, UECommandNotDispatchedError
from cortex_mcp.tools.routers import NATIVE_LIMIT_COMMANDS, make_router

FIXTURE = Path(__file__).parent / "fixtures" / "capabilities_cache_full.json"


class _FakeConnection:
    def __init__(self, data=None, error=None):
        self.response = {"success": True, "data": data if data is not None else {}}
        self.error = error
        self.sent = []
        self.sent_once = []

    def send_command(self, command, params=None, timeout=None):
        self.sent.append((command, params))
        if self.error is not None:
            raise self.error
        return self.response

    def send_command_once(self, command, params=None, timeout=None):
        self.sent_once.append((command, params))
        if self.error is not None:
            raise self.error
        return self.response


def _params(document, domain, name):
    return {
        param["name"]: param
        for command in document["domains"][domain]["commands"]
        if command["name"] == name
        for param in command.get("params", [])
    }


def test_fixture_and_fallback_list_asset_hygiene_surface():
    document = json.loads(FIXTURE.read_text(encoding="utf-8"))
    core_names = {command["name"] for command in document["domains"]["core"]["commands"]}
    assert {"validate_assets", "get_asset_metadata", "set_asset_metadata", "diff_asset", "fixup_redirectors"} <= core_names
    assert {"assets", "path", "recursive", "fix", "dry_run", "limit", "offset"} == set(
        _params(document, "core", "validate_assets")
    )
    assert set(_params(document, "core", "get_asset_metadata")) == {"asset_path"}
    assert set(_params(document, "core", "set_asset_metadata")) == {"asset_path", "tags", "dry_run"}
    assert set(_params(document, "core", "diff_asset")) == {"asset_a", "asset_b", "detail"}
    assert set(_params(document, "core", "fixup_redirectors")) == {"path", "recursive", "dry_run"}
    assert set(_params(document, "blueprint", "fixup_redirectors")) == {"path", "recursive", "dry_run"}
    fallback_core = {command["name"] for command in FALLBACK_COMMANDS["core"]}
    assert {"validate_assets", "get_asset_metadata", "set_asset_metadata", "diff_asset", "fixup_redirectors"} <= fallback_core


def test_validate_assets_read_only_is_native_owned_paging():
    assert ("core", "validate_assets") in NATIVE_LIMIT_COMMANDS
    connection = _FakeConnection(
        {"valid": True, "total": 3, "offset": 1, "limit": 2, "returned_count": 2, "has_more": False, "assets": []}
    )
    router = make_router("core", connection, "core docs")
    payload = json.loads(router("validate_assets", {"path": "/Game/Data", "limit": 2, "offset": 1}))
    assert payload["offset"] == 1
    assert "_pagination" not in payload
    assert connection.sent == [("core.validate_assets", {"path": "/Game/Data", "limit": 2, "offset": 1})]
    assert connection.sent_once == []


def test_validate_assets_native_page_refuses_cursor_and_oversize_without_dispatch():
    router_connection = _FakeConnection({})
    router = make_router("core", router_connection, "core docs")
    cursor_payload = json.loads(router("validate_assets", {"path": "/Game/Data", "cursor": "opaque"}))
    assert cursor_payload["_error"] == "INVALID_CURSOR"
    assert router_connection.sent == []

    huge_assets = [
        {
            "asset_path": f"/Game/Data/A{i}.A{i}",
            "valid": False,
            "result": "invalid",
            "errors": [{"severity": "error", "message": "x" * 500, "fixable": False}],
            "warnings": [],
        }
        for i in range(100)
    ]
    oversize_connection = _FakeConnection({"valid": False, "assets": huge_assets, "total": 100})
    oversize_router = make_router("core", oversize_connection, "core docs")
    refused = json.loads(oversize_router("validate_assets", {"path": "/Game/Data", "limit": 100}))
    assert refused["_error"] == "RESPONSE_TOO_LARGE"
    assert refused["_native_page_omitted"] is True


def test_validate_assets_real_fix_uses_send_command_once_and_bounded_outcome():
    long_name = "A" * 180
    assets = [
        {
            "asset_path": f"/Game/Data/{long_name}{i}/{long_name}{i}",
            "class": "DataAsset",
            "valid": False,
            "result": "invalid",
            "errors": [{"severity": "error", "message": "e" * 1000, "fixable": True}],
            "warnings": [],
            "fixed": True,
            "applied_fixes": [{"label": "Fix: set value", "success": True, "message": "m" * 500}],
        }
        for i in range(400)
    ]
    data = {
        "valid": False,
        "total": 400,
        "offset": 0,
        "limit": 200,
        "returned_count": 400,
        "has_more": False,
        "fix": True,
        "dry_run": False,
        "fixed_count": 400,
        "changed_packages": [f"/Game/Data/{long_name}{i}/{long_name}{i}" for i in range(400)],
        "saved_packages": [],
        "assets": assets,
    }
    connection = _FakeConnection(data)
    router = make_router("core", connection, "core docs")
    result = json.loads(router("validate_assets", {"path": "/Game/Data", "limit": 200, "fix": True}))
    assert connection.sent == []
    assert connection.sent_once == [("core.validate_assets", {"path": "/Game/Data", "limit": 200, "fix": True})]
    assert len(compact_json(result)) <= MAX_RESPONSE_CHARS
    assert result.get("_error") != "RESPONSE_TOO_LARGE"
    assert result["fixed_count"] == 400
    assert result["changed_packages_truncated"] is True
    assert result["changed_packages_total"] == 400
    assert result["assets_truncated"] is True
    assert result["assets_total"] == 400
    assert result["reader_complete"] is False
    assert "do not re-run with fix=true" in result["_suggestion"].lower()
    if result["assets"]:
        assert "errors" not in result["assets"][0]
        assert result["assets"][0]["applied_fixes"][0]["success"] is True
        assert "message" not in result["assets"][0]["applied_fixes"][0]


def test_validate_assets_real_fix_native_error_and_transport_envelopes():
    connection = _FakeConnection(error=UECommandNotDispatchedError("not connected"))
    router = make_router("core", connection, "core docs")
    not_dispatched = json.loads(router("validate_assets", {"path": "/Game/Data", "fix": True}))
    assert not_dispatched["_error"] == "CONNECTION_ERROR"
    assert "not dispatched" in not_dispatched["_message"].lower()
    assert len(connection.sent_once) == 1

    connection = _FakeConnection(error=ConnectionError("connection reset"))
    router = make_router("core", connection, "core docs")
    unknown = json.loads(router("validate_assets", {"path": "/Game/Data", "fix": True}))
    assert unknown["_error"] == "UNKNOWN_OUTCOME"
    assert "do not re-run with fix=true" in unknown["_message"].lower()
    assert len(connection.sent_once) == 1

    connection = _FakeConnection(error=UECommandError("core.validate_assets", "INVALID_FIELD", "bad params", {}))
    router = make_router("core", connection, "core docs")
    native = json.loads(router("validate_assets", {"path": "/Game/Data", "fix": True}))
    assert native["_error"] == "INVALID_FIELD"


def test_validate_assets_real_fix_refused_in_batch_before_dispatch_and_dry_run_allowed():
    connection = _FakeConnection({"results": []})
    router = make_router("core", connection, "core docs")
    step = {
        "command": "core.validate_assets",
        "params": {"assets": ["/Game/Data/A.A"], "fix": True},
    }
    refused = json.loads(router("batch_query", {"commands": [step]}))
    assert refused["_error"] == "INVALID_OPERATION"
    assert connection.sent == []

    dry_step = {
        "command": "core.validate_assets",
        "params": {"assets": ["/Game/Data/A.A"], "fix": True, "dry_run": True},
    }
    allowed = json.loads(router("batch_query", {"commands": [dry_step]}))
    assert "_error" not in allowed
    assert len(connection.sent) == 1
    assert connection.sent[0][0] == "batch"


def test_validate_assets_real_fix_case_insensitive_and_malformed_batch_steps():
    connection = _FakeConnection(
        {
            "valid": True,
            "total": 0,
            "offset": 0,
            "limit": 50,
            "returned_count": 0,
            "has_more": False,
            "fix": True,
            "dry_run": False,
            "fixed_count": 0,
            "changed_packages": [],
            "saved_packages": [],
            "assets": [],
        }
    )
    router = make_router("core", connection, "core docs")
    payload = json.loads(router("Validate_Assets", {"path": "/Game/Data", "fix": True}))
    assert payload["fix"] is True
    assert connection.sent == []
    assert connection.sent_once == [("core.Validate_Assets", {"path": "/Game/Data", "fix": True})]

    read_connection = _FakeConnection(
        {"valid": True, "total": 0, "offset": 0, "limit": 201, "returned_count": 0, "has_more": False, "assets": []}
    )
    read_router = make_router("core", read_connection, "core docs")
    read_payload = json.loads(read_router("Validate_Assets", {"path": "/Game/Data", "limit": 201}))
    assert "_error" not in read_payload
    assert read_connection.sent == [("core.Validate_Assets", {"path": "/Game/Data", "limit": 201})]
    assert read_connection.sent_once == []

    cursor_refused = json.loads(read_router("Validate_Assets", {"path": "/Game/Data", "cursor": "opaque"}))
    assert cursor_refused["_error"] == "INVALID_CURSOR"
    assert len(read_connection.sent) == 1

    batch_connection = _FakeConnection({"results": []})
    batch_router = make_router("core", batch_connection, "core docs")
    refused = json.loads(
        batch_router(
            "batch_query",
            {"commands": [{"command": "Core.Validate_Assets", "params": {"fix": True}}]},
        )
    )
    assert refused["_error"] == "INVALID_OPERATION"
    assert batch_connection.sent == []

    malformed = json.loads(
        batch_router("batch_query", {"commands": [{"command": [], "params": {}}]})
    )
    assert "_error" not in malformed
    assert batch_connection.sent[0][0] == "batch"


def test_bounded_validate_assets_outcome_caps_oversized_labels_before_packages():
    data = {
        "valid": True,
        "total": 1,
        "offset": 0,
        "limit": 50,
        "returned_count": 1,
        "has_more": False,
        "fix": True,
        "dry_run": False,
        "fixed_count": 1,
        "changed_packages": ["/Game/Data/A", "/Game/Data/B"],
        "saved_packages": ["/Game/Data/Saved"],
        "assets": [
            {
                "asset_path": "/Game/Data/A.A",
                "valid": True,
                "result": "valid",
                "fixed": True,
                "errors": [],
                "warnings": [],
                "applied_fixes": [
                    {"label": "L" * 50000, "success": True, "message": "m" * 100}
                ],
            }
        ],
    }
    payload = json.loads(format_validate_assets_fix_outcome(data))
    assert len(compact_json(payload)) <= MAX_RESPONSE_CHARS
    assert payload["changed_packages"] == ["/Game/Data/A", "/Game/Data/B"]
    assert "changed_packages_truncated" not in payload
    assert payload["saved_packages"] == ["/Game/Data/Saved"]
    fix = payload["assets"][0]["applied_fixes"][0]
    assert fix["success"] is True
    assert fix["label_truncated"] is True
    assert len(fix["label"]) == 160

    many_data = {
        **data,
        "assets": [
            {
                "asset_path": "/Game/Data/A.A",
                "valid": True,
                "result": "valid",
                "fixed": True,
                "errors": [],
                "warnings": [],
                "applied_fixes": [
                    {"label": f"{i:03d}" + "L" * 157, "success": True, "message": "m"}
                    for i in range(250)
                ],
            }
        ],
    }
    many_payload = json.loads(format_validate_assets_fix_outcome(many_data))
    assert len(compact_json(many_payload)) <= MAX_RESPONSE_CHARS
    assert many_payload["changed_packages"] == ["/Game/Data/A", "/Game/Data/B"]
    assert many_payload["saved_packages"] == ["/Game/Data/Saved"]
    many_asset = many_payload["assets"][0]
    assert many_asset["applied_fixes_truncated"] is True
    assert many_asset["applied_fixes_total"] == 250
    assert len(many_asset["applied_fixes"]) <= 8


def test_bounded_validate_assets_outcome_preserves_small_packages_over_many_rows():
    data = {
        "valid": True,
        "total": 40,
        "offset": 0,
        "limit": 50,
        "returned_count": 40,
        "has_more": False,
        "fix": True,
        "dry_run": False,
        "fixed_count": 40,
        "changed_packages": ["/Game/Data/A"],
        "saved_packages": ["/Game/Data/Saved"],
        "assets": [
            {
                "asset_path": f"/Game/Data/A{i}.A{i}",
                "valid": True,
                "result": "valid",
                "fixed": True,
                "errors": [],
                "warnings": [],
                "applied_fixes": [
                    {"label": f"{i}-{j}-" + "L" * 155, "success": True, "message": "m"}
                    for j in range(8)
                ],
            }
            for i in range(40)
        ],
    }
    payload = json.loads(format_validate_assets_fix_outcome(data))
    assert len(compact_json(payload)) <= MAX_RESPONSE_CHARS
    assert payload["changed_packages"] == ["/Game/Data/A"]
    assert "changed_packages_truncated" not in payload
    assert payload["saved_packages"] == ["/Game/Data/Saved"]
    assert "saved_packages_truncated" not in payload
    assert payload["assets_truncated"] is True
    assert payload["assets_total"] == 40
    assert len(payload["assets"]) < 40


def test_bounded_validate_assets_outcome_preserves_small_changed_list_when_saved_overflows():
    data = {
        "valid": True,
        "total": 1,
        "offset": 0,
        "limit": 50,
        "returned_count": 1,
        "has_more": False,
        "fix": True,
        "dry_run": False,
        "fixed_count": 1,
        "changed_packages": ["/Game/Data/Changed"],
        "saved_packages": [f"/Game/Data/Saved{i:05d}" for i in range(2000)],
        "assets": [
            {
                "asset_path": "/Game/Data/A.A",
                "valid": True,
                "result": "valid",
                "fixed": True,
                "errors": [],
                "warnings": [],
                "applied_fixes": [{"label": "fix", "success": True, "message": "m"}],
            }
        ],
    }
    payload = json.loads(format_validate_assets_fix_outcome(data))
    assert len(compact_json(payload)) <= MAX_RESPONSE_CHARS
    assert payload["changed_packages"] == ["/Game/Data/Changed"]
    assert "changed_packages_truncated" not in payload
    assert payload["saved_packages_truncated"] is True
    assert payload["saved_packages_total"] == 2000


def test_bounded_validate_assets_outcome_without_applied_fixes_is_bounded():
    data = {
        "valid": True,
        "total": 1,
        "offset": 0,
        "limit": 1,
        "returned_count": 1,
        "has_more": False,
        "fix": True,
        "dry_run": False,
        "fixed_count": 0,
        "changed_packages": [],
        "saved_packages": [],
        "assets": [
            {
                "asset_path": "/Game/Data/A.A",
                "valid": True,
                "result": "valid",
                "errors": [{"severity": "error", "message": "x" * 50000}],
                "warnings": [],
                "fixed": False,
                "applied_fixes": [],
            }
        ],
    }
    text = format_validate_assets_fix_outcome(data)
    payload = json.loads(text)
    assert len(text) <= MAX_RESPONSE_CHARS
    assert payload["reader_complete"] is False
    assert payload["fix"] is True
    assert payload["assets"][0]["asset_path"] == "/Game/Data/A.A"
