"""Niagara domain surface tests (no editor required)."""

from __future__ import annotations

import json
from unittest.mock import MagicMock

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, get_registered_domains, router_descriptions
from cortex_mcp.tool_guides import TOOL_GUIDES
from cortex_mcp.tools.routers import make_router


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


def test_niagara_get_system_oversize_refusal_names_selectors() -> None:
    data = {
        "asset_path": "/Game/Test/NS_Bench",
        "package": "/Game/Test/NS_Bench",
        "num_emitters": 3,
        "emitters": [
            {"id": f"0000000000000000000000000000000{i}", "name": f"Emitter{i}"}
            for i in range(3)
        ],
        "user_params": [
            {"name": "User.Color", "type": "LinearColor", "default": [1.0, 0.0, 0.0, 1.0]}
        ],
        "compile": {
            "status": "Error",
            "scripts": [
                {
                    "emitter": f"Emitter{i % 3}",
                    "script": "ParticleUpdateScript",
                    "status": "Error",
                }
                for i in range(700)
            ],
        },
    }
    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": data}
    router = make_router("niagara", connection, "niagara docs")

    payload = json.loads(router("get_system", {"asset_path": "/Game/Test/NS_Bench"}))

    assert payload["_error"] == "RESPONSE_TOO_LARGE"
    assert payload["reader_complete"] is False
    assert "_truncated" not in payload
    assert "truncatable array" not in payload["_message"].lower()
    suggestion = payload["_suggestion"]
    for selector in (
        "emitter_limit",
        "module_limit",
        "input_limit",
        "param_limit",
        "include",
        "stacks",
        "user_params",
    ):
        assert selector in suggestion
    connection.send_command.assert_called_once_with(
        "niagara.get_system", {"asset_path": "/Game/Test/NS_Bench"}
    )
