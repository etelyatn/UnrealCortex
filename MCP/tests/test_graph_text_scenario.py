"""Live scenario: export -> edit -> diff -> preview compile -> apply -> export round trip."""

from __future__ import annotations

import json
import re
import uuid

import pytest

pytestmark = [pytest.mark.scenario, pytest.mark.e2e]


async def _call(client, tool: str, args: dict) -> dict:
    result = await client.call_tool(tool, args)
    return json.loads(result.content[0].text)


async def _graph(client, command: str, params: dict) -> dict:
    payload = await _call(client, "graph_cmd", {"command": command, "params": params})
    assert payload.get("success", True) is not False, f"graph.{command}: {payload}"
    return payload


async def test_scenario_graph_text_roundtrip(mcp_client):
    root = f"/Game/Temp/CortexGraphText_{uuid.uuid4().hex[:8]}"
    created = await _call(mcp_client, "blueprint_cmd", {
        "command": "create",
        "params": {"name": "BP_TextScenario", "path": root, "type": "Actor"},
    })
    assert created.get("success", True) is not False, created
    asset_path = created["asset_path"]
    try:
        exported = await _graph(mcp_client, "export_text", {"asset_path": asset_path, "graph_name": "EventGraph"})
        original_text = exported["text"]
        revision = exported["revision"]
        match = re.search(r"^node ([0-9A-Fa-f]{32}) CallFunction ", original_text, re.MULTILINE)
        assert match, f"no authorable CallFunction node in export: {original_text}"
        existing_guid = match.group(1)
        new_guid = uuid.uuid4().hex
        edited = original_text + (
            f"node {new_guid} CallFunction "
            '{"function_name":"PrintString","owner_class":"/Script/Engine.KismetSystemLibrary"}\n'
            f"default {new_guid} \"InString\" {{\"kind\":\"string\",\"value\":\"from text\"}}\n"
            f"edge {existing_guid} \"then\" {new_guid} \"execute\"\n"
        )
        diff = await _graph(mcp_client, "diff_text", {
            "asset_path": asset_path, "text": edited, "expected_revision": revision,
        })
        assert diff["applicable"] is True and diff["counts"]["nodes_added"] == 1

        preview = await _graph(mcp_client, "apply_text", {
            "asset_path": asset_path, "text": edited, "expected_revision": revision,
            "dry_run": True, "compile": True, "save": False,
        })
        assert preview["compile_status"] in {"compiled", "unavailable"}
        assert preview["revision_after"] == revision
        assert preview["verification"]["verified"] is True

        applied = await _graph(mcp_client, "apply_text", {
            "asset_path": asset_path, "text": edited, "expected_revision": revision,
            "dry_run": False, "compile": False, "save": False,
        })
        assert applied["apply_status"] == "applied"
        assert applied["verification"]["verified"] is True
        assert "diff" not in applied

        fresh = await _graph(mcp_client, "export_text", {"asset_path": asset_path, "graph_name": "EventGraph"})
        fresh_text = fresh["text"]
        assert new_guid.lower() in fresh_text.lower()
        reapply = await _graph(mcp_client, "apply_text", {
            "asset_path": asset_path, "text": fresh_text, "expected_revision": fresh["revision"],
            "dry_run": False, "compile": False, "save": False,
        })
        assert reapply["apply_status"] == "unchanged"
        assert reapply["verification"]["verified"] is True
    finally:
        await _call(mcp_client, "blueprint_cmd", {
            "command": "delete",
            "params": {"asset_path": asset_path, "force": True},
        })
