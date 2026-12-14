"""CustomizableObject domain surface tests (no editor required)."""

from __future__ import annotations

import json
from pathlib import Path

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, build_router_docstrings, get_registered_domains
from cortex_mcp.tools.routers import NATIVE_LIMIT_COMMANDS


CUSTOMIZABLE_OBJECT_COMMANDS = {
    "list_instances",
    "get_instance",
    "set_parameter",
    "update_instance",
    "bake",
    "get_graph",
    "add_node",
    "link",
    "set_node_props",
    "compile",
    "get_job",
}


def _command(name: str) -> dict:
    for command in FALLBACK_COMMANDS["customizable_object"]:
        if command["name"] == name:
            return command
    raise AssertionError(f"{name} is not in the generated fallback")


def _params(name: str) -> dict[str, dict]:
    return {param["name"]: param for param in _command(name).get("params", [])}


def test_customizable_object_is_a_core_domain() -> None:
    assert "customizable_object" in CORE_DOMAINS
    assert "customizable_object" in get_registered_domains(None)


def test_customizable_object_fallback_exposes_all_eleven_commands() -> None:
    assert {command["name"] for command in FALLBACK_COMMANDS["customizable_object"]} == CUSTOMIZABLE_OBJECT_COMMANDS


def test_customizable_object_mutators_require_a_fingerprint() -> None:
    for name in ("add_node", "link", "set_node_props"):
        params = _params(name)
        assert params["expected_fingerprint"]["required"] is True
        assert params["dry_run"]["required"] is False
        assert params["save"]["required"] is False


def test_customizable_object_bake_save_is_optional_with_literal_rule() -> None:
    params = _params("bake")
    assert params["instance"]["required"] is True
    assert params["output_path"]["required"] is True
    assert params["save"]["required"] is False
    assert params["base_name"]["required"] is False
    assert params["export_all_resources"]["required"] is False
    assert params["dry_run"]["required"] is False
    fixture = json.loads(
        (Path(__file__).parent / "fixtures" / "capabilities_cache_full.json").read_text(encoding="utf-8")
    )
    bake = next(
        command
        for command in fixture["domains"]["customizable_object"]["commands"]
        if command["name"] == "bake"
    )
    assert "literally true" in bake["description"]


def test_customizable_object_native_pagination_commands() -> None:
    for name in ("list_instances", "get_instance", "get_graph", "get_job"):
        assert ("customizable_object", name) in NATIVE_LIMIT_COMMANDS
    assert {"limit", "offset"} <= set(_params("list_instances"))
    assert {"limit", "offset", "parameter", "option_offset", "option_limit"} <= set(_params("get_instance"))
    assert {"limit", "offset", "node", "pin_offset", "pin_limit", "link_offset", "link_limit"} <= set(_params("get_graph"))
    assert {"field", "offset", "limit"} <= set(_params("get_job"))


def test_customizable_object_router_docstring_lists_every_command() -> None:
    docstring = build_router_docstrings(None)["customizable_object"]
    assert "customizable_object_cmd" in docstring
    for command in CUSTOMIZABLE_OBJECT_COMMANDS:
        assert command in docstring
    assert "expected_fingerprint" in docstring
