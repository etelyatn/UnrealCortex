"""Offline contracts for the bounded GameplayTag authoring MCP boundary."""

from __future__ import annotations

import json

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.response import MAX_RESPONSE_CHARS
from cortex_mcp.tcp_client import UECommandError
from cortex_mcp.tools.routers import make_router


class _FakeConnection:
    def __init__(self, data=None, error=None):
        self.response = {"success": True, "data": data if data is not None else {}}
        self.error = error
        self.sent = []

    def send_command(self, command, params=None, timeout=None):
        self.sent.append((command, params))
        if self.error is not None:
            raise self.error
        return self.response


def _parse(router, command, params):
    text = router(command, params)
    assert len(text) <= MAX_RESPONSE_CHARS
    return json.loads(text)


def test_tag_authoring_commands_are_in_fallback_surface():
    names = {command["name"] for command in FALLBACK_COMMANDS["data"]}
    assert {
        "list_gameplay_tag_sources",
        "get_gameplay_tag",
        "add_gameplay_tag",
        "rename_gameplay_tag",
        "remove_gameplay_tag",
        "set_gameplay_tag_comment",
    } <= names


def test_rename_outcome_preserves_applied_result_when_detail_is_oversized():
    bulky = [
        {
            "from": f"Game.Feature.Tag_{i}." + "x" * 300,
            "to": f"Game.Renamed.Tag_{i}." + "y" * 300,
        }
        for i in range(120)
    ]
    data = {
        "from": "Game.Feature.Tag",
        "to": "Game.Renamed.Tag",
        "source": "CortexSandbox_Tags.ini",
        "kind": "ini",
        "path": "Config/Tags/CortexSandbox_Tags.ini",
        "dry_run": False,
        "renamed": True,
        "would_rename": False,
        "renamed_tags": bulky,
        "renamed_count": 300,
        "redirects": [{"old": f"Game.Old_{i}." + "z" * 200, "new": "Game.Renamed"} for i in range(120)],
        "references": [{"asset": f"/Game/Data/A{i}." + "a" * 300, "package": "/Game/Data"} for i in range(120)],
        "reference_count": 500,
        "references_rewritten": False,
        "disappearing_tags": [f"Game.Feature.Tag.{i}." + "d" * 200 for i in range(120)],
    }
    connection = _FakeConnection(data)
    router = make_router("data", connection, "data docs")

    payload = _parse(router, "rename_gameplay_tag", {"from": "Game.Feature.Tag", "to": "Game.Renamed.Tag"})

    assert payload["renamed"] is True
    assert payload["dry_run"] is False
    assert payload["from"] == "Game.Feature.Tag"
    assert payload["to"] == "Game.Renamed.Tag"
    assert payload["renamed_count"] == 300
    assert payload["reference_count"] == 500
    assert payload["references_rewritten"] is False
    assert "RESPONSE_TOO_LARGE" not in json.dumps(payload)
    assert payload["_outcome_detail_omitted"]
    assert payload["_outcome_detail_counts"]["renamed_tags"] == 120
    assert connection.sent == [
        ("data.rename_gameplay_tag", {"from": "Game.Feature.Tag", "to": "Game.Renamed.Tag"})
    ]


def test_remove_refusal_preserves_error_code_and_bounds_referencers():
    referencers = [
        {"asset": f"/Game/Data/DT_{i}." + "r" * 400, "package": "/Game/Data"}
        for i in range(200)
    ]
    error = UECommandError(
        "data.remove_gameplay_tag",
        "HAS_REFERENCES",
        "GameplayTag 'Game.Item' is referenced by 900 asset(s); pass force=true to remove anyway",
        {
            "tag": "Game.Item",
            "disappearing_tags": [f"Game.Item.{i}." + "t" * 300 for i in range(120)],
            "referencers": referencers,
            "reference_count": 900,
            "referencers_truncated": True,
        },
    )
    connection = _FakeConnection(error=error)
    router = make_router("data", connection, "data docs")

    payload = _parse(router, "remove_gameplay_tag", {"tag": "Game.Item"})

    assert payload["success"] is False
    assert payload["_error"] == "HAS_REFERENCES"
    assert "force=true" in payload["_message"]
    assert payload["tag"] == "Game.Item"
    assert payload["reference_count"] == 900
    assert payload["referencers_truncated"] is True
    assert payload["_outcome_detail_omitted"]
    assert payload["_outcome_detail_counts"]["referencers"] == 200
    assert "RESPONSE_TOO_LARGE" not in json.dumps(payload)


def test_oversized_comment_update_preserves_tag_identity_through_data_cmd():
    huge_comment = "c" * 45_000
    data = {
        "tag": "Game.Item.Comment",
        "source": "CortexSandbox_Tags.ini",
        "kind": "ini",
        "path": "Config/Tags/CortexSandbox_Tags.ini",
        "comment": huge_comment,
        "effective_comment": huge_comment,
    }
    connection = _FakeConnection(data)
    router = make_router("data", connection, "data docs")

    payload = _parse(
        router,
        "set_gameplay_tag_comment",
        {"tag": "Game.Item.Comment", "comment": huge_comment, "source": "CortexSandbox_Tags.ini"},
    )

    assert payload["success"] is True
    assert payload["tag"] == "Game.Item.Comment"
    assert payload["source"] == "CortexSandbox_Tags.ini"
    assert payload["kind"] == "ini"
    assert payload["path"] == "Config/Tags/CortexSandbox_Tags.ini"
    assert "comment" not in payload
    assert "effective_comment" not in payload
    assert payload["_outcome_detail_omitted"] == ["comment", "effective_comment"]
    assert connection.sent == [
        (
            "data.set_gameplay_tag_comment",
            {"tag": "Game.Item.Comment", "comment": huge_comment, "source": "CortexSandbox_Tags.ini"},
        )
    ]


def test_batch_tag_authoring_step_is_bounded_without_losing_applied_outcome():
    huge_comment = "b" * 45_000
    data = {
        "results": [
            {
                "index": 0,
                "command": "data.set_gameplay_tag_comment",
                "success": True,
                "data": {
                    "tag": "Game.Item.BatchComment",
                    "source": "CortexSandbox_Tags.ini",
                    "kind": "ini",
                    "path": "Config/Tags/CortexSandbox_Tags.ini",
                    "comment": huge_comment,
                    "effective_comment": huge_comment,
                },
            }
        ],
        "total_timing_ms": 1,
    }
    connection = _FakeConnection(data)
    router = make_router("core", connection, "core docs")

    payload = _parse(
        router,
        "batch_query",
        {
            "commands": [
                {
                    "command": "data.set_gameplay_tag_comment",
                    "params": {"tag": "Game.Item.BatchComment", "comment": huge_comment},
                }
            ]
        },
    )

    entry = payload["results"][0]
    assert entry["success"] is True
    assert entry["command"] == "data.set_gameplay_tag_comment"
    step = entry["data"]
    assert step["success"] is True
    assert step["tag"] == "Game.Item.BatchComment"
    assert step["source"] == "CortexSandbox_Tags.ini"
    assert "comment" not in step
    assert step["_outcome_detail_omitted"] == ["comment", "effective_comment"]


def test_batch_failed_tag_step_keeps_error_and_bounds_details():
    referencers = [f"/Game/Data/DT_{i}." + "r" * 400 for i in range(200)]
    data = {
        "results": [
            {
                "index": 0,
                "command": "data.remove_gameplay_tag",
                "success": False,
                "error_code": "HAS_REFERENCES",
                "error_message": "GameplayTag 'Game.Item' is referenced by 900 asset(s); pass force=true to remove anyway",
                "details": {
                    "tag": "Game.Item",
                    "referencers": referencers,
                    "reference_count": 900,
                    "referencers_truncated": True,
                },
            }
        ],
        "total_timing_ms": 1,
    }
    connection = _FakeConnection(data)
    router = make_router("core", connection, "core docs")

    payload = _parse(
        router,
        "batch_query",
        {"commands": [{"command": "data.remove_gameplay_tag", "params": {"tag": "Game.Item"}}]},
    )

    entry = payload["results"][0]
    assert entry["success"] is False
    assert entry["error_code"] == "HAS_REFERENCES"
    assert "force=true" in entry["error_message"]
    assert entry["details"]["tag"] == "Game.Item"
    assert entry["details"]["reference_count"] == 900
    assert entry["details"]["_outcome_detail_counts"]["referencers"] == 200
    assert "referencers" not in entry["details"]


def test_oversized_batch_aggregate_keeps_cursor_instead_of_generic_truncation():
    results = [
        {
            "index": i,
            "command": "data.set_gameplay_tag_comment",
            "success": True,
            "data": {
                "tag": f"Game.Item.Comment{i}",
                "source": "CortexSandbox_Tags.ini",
                "kind": "ini",
                "path": "Config/Tags/CortexSandbox_Tags.ini",
                "comment": str(i) * 11_000,
                "effective_comment": str(i) * 11_000,
            },
        }
        for i in range(4)
    ]
    connection = _FakeConnection({"results": results, "total_timing_ms": 2})
    router = make_router("core", connection, "core docs")

    payload = _parse(
        router,
        "batch_query",
        {
            "commands": [
                {
                    "command": "data.set_gameplay_tag_comment",
                    "params": {"tag": f"Game.Item.Comment{i}", "comment": str(i) * 11_000},
                }
                for i in range(4)
            ]
        },
    )

    assert payload["_pagination"]["has_more"] is True
    assert payload["_pagination"]["next_cursor"]
    assert payload["_pagination"]["returned"] >= 1
    assert len(connection.sent) == 1
    assert len(payload["results"]) == payload["_pagination"]["returned"]
    assert "RESPONSE_TOO_LARGE" not in json.dumps(payload)
