"""Niagara domain surface tests (no editor required)."""

from __future__ import annotations

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, get_registered_domains, router_descriptions
from cortex_mcp.tool_guides import TOOL_GUIDES


NIAGARA_COMMANDS = {
    "list_systems",
    "get_system",
    "get_emitter",
    "get_compile_state",
    "list_component_vars",
    "create_system",
    "add_emitter",
    "add_module",
    "set_module_input",
    "set_user_parameter",
    "compile",
    "set_component_var",
}


def test_niagara_is_a_core_domain() -> None:
    assert "niagara" in CORE_DOMAINS
    assert "niagara" in get_registered_domains(None)


def test_niagara_fallback_exposes_all_twelve_commands() -> None:
    commands = {command["name"] for command in FALLBACK_COMMANDS["niagara"]}
    assert commands == NIAGARA_COMMANDS


def test_niagara_fallback_parameter_signatures() -> None:
    commands = {command["name"]: command for command in FALLBACK_COMMANDS["niagara"]}

    set_module_input = {param["name"]: param for param in commands["set_module_input"].get("params", [])}
    for name in ("asset_path", "emitter", "module", "input", "value", "expected_fingerprint"):
        assert set_module_input[name]["required"] is True
    assert set_module_input["dry_run"]["type"] == "boolean"
    assert set_module_input["save"]["type"] == "boolean"
    assert "compile" not in set_module_input

    add_module = {param["name"]: param for param in commands["add_module"].get("params", [])}
    assert add_module["after"]["type"] == "string"
    assert add_module["inputs"]["type"] == "object"
    assert "index" not in add_module


def test_niagara_router_summary_and_guide_cover_core_contract() -> None:
    summary = router_descriptions(CORE_DOMAINS)["niagara"]
    assert 'More: core_cmd capabilities {domain:"niagara"}.' in summary
    assert "fingerprint-guarded" in summary
    assert "save defaults to false" in summary

    guide = TOOL_GUIDES["niagara_cmd"]
    assert "expected_fingerprint" in guide
    for term in ("get_system", "get_emitter", "compile", "get_compile_state"):
        assert term in guide
