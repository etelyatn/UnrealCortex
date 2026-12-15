"""MetaSound domain surface tests (no editor required)."""

from __future__ import annotations

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, get_registered_domains, router_descriptions
from cortex_mcp.tool_guides import TOOL_GUIDES


METASOUND_COMMANDS = {
    "create_source",
    "create_patch",
    "get_graph",
    "add_node",
    "connect",
    "set_input",
    "add_graph_input",
    "add_graph_output",
    "compile",
    "audition",
}


def _command(name: str) -> dict:
    for command in FALLBACK_COMMANDS["metasound"]:
        if command["name"] == name:
            return command
    raise AssertionError(f"{name} is not in the generated fallback")


def _param_names(name: str) -> set[str]:
    return {param["name"] for param in _command(name).get("params", [])}


def test_metasound_is_a_core_domain() -> None:
    assert "metasound" in CORE_DOMAINS
    assert "metasound" in get_registered_domains(None)


def test_metasound_fallback_exposes_all_ten_commands() -> None:
    assert {command["name"] for command in FALLBACK_COMMANDS["metasound"]} == METASOUND_COMMANDS


def test_metasound_mutators_require_a_fingerprint() -> None:
    for name in (
        "add_node",
        "connect",
        "set_input",
        "add_graph_input",
        "add_graph_output",
    ):
        params = {
            param["name"]: param
            for param in _command(name).get("params", [])
        }
        assert params["expected_fingerprint"]["required"] is True
        assert params["dry_run"]["required"] is False
        assert params["save"]["required"] is False


def test_metasound_router_summary_and_guide_cover_core_contract() -> None:
    summary = router_descriptions(CORE_DOMAINS)["metasound"]
    assert 'More: core_cmd capabilities {domain:"metasound"}.' in summary
    assert "fingerprint-guarded" in summary
    assert "save defaults to false" in summary

    guide = TOOL_GUIDES["metasound_cmd"]
    assert "expected_fingerprint" in guide
    for term in ("get_graph", "add_node", "compile", "audition", "Namespace.Name"):
        assert term in guide
