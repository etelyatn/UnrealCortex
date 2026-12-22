"""AI domain surface and router tests (no editor required)."""

from __future__ import annotations

import json
from unittest.mock import MagicMock

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, get_registered_domains, router_descriptions
from cortex_mcp.response import MAX_RESPONSE_CHARS
from cortex_mcp.tool_guides import TOOL_GUIDES
from cortex_mcp.tools.routers import make_router


READS = {"list_trees", "get_tree", "validate", "get_blackboard", "list_queries", "get_query"}
WRITES = {
    "add_key", "update_key", "remove_key",
    "add_node", "remove_node", "move_node", "set_node_properties",
    "add_option", "remove_option", "add_test", "remove_test", "set_query_node_properties",
}


def _params(name: str) -> dict[str, dict]:
    for command in FALLBACK_COMMANDS["ai"]:
        if command["name"] == name:
            return {param["name"]: param for param in command.get("params", [])}
    raise AssertionError(f"{name} is not in the generated fallback")


def test_ai_is_a_core_domain() -> None:
    assert "ai" in CORE_DOMAINS
    assert "ai" in get_registered_domains(None)
    assert "ai" in router_descriptions(CORE_DOMAINS)


def test_ai_fallback_exposes_every_command() -> None:
    assert {command["name"] for command in FALLBACK_COMMANDS["ai"]} == READS | WRITES


def test_every_ai_write_is_guarded_and_previewable() -> None:
    for name in WRITES:
        assert {"expected_fingerprint", "dry_run", "save"} <= set(_params(name)), name
    for name in READS:
        assert not {"expected_fingerprint", "dry_run", "save"} & set(_params(name)), name


def test_ai_guide_covers_the_non_obvious_contracts() -> None:
    guide = TOOL_GUIDES["ai_cmd"]
    for phrase in ("expected_fingerprint", "HAS_REFERENCES", "SimpleParallel", "include_properties", "add_option", "DataBinding"):
        assert phrase in guide, phrase


def test_oversized_tree_read_names_its_selectors() -> None:
    connection = MagicMock()
    connection.send_command.return_value = {
        "success": True,
        "data": {
            "asset_path": "/Game/AI/BT_Huge.BT_Huge",
            "root": {"children": [{"name": "x" * 100} for _ in range(MAX_RESPONSE_CHARS // 100)]},
        },
    }
    router = make_router("ai", connection, docstring="ai")

    text = router(command="get_tree", params={"asset_path": "/Game/AI/BT_Huge"})

    assert len(text) <= MAX_RESPONSE_CHARS
    assert "include_properties=false" in text
    assert "node=<node_id>" in text
    assert json.loads(text)


def test_asset_listings_forward_their_native_limit() -> None:
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": {}}
    router = make_router("ai", connection, docstring="ai")

    for command in ("list_trees", "list_queries"):
        for limit in (0, 500):
            router(command=command, params={"limit": limit})
            assert connection.send_command.call_args.args[1] == {"limit": limit}, (command, limit)
