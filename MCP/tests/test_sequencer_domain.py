"""Sequencer domain surface tests (no editor required)."""

from __future__ import annotations

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, build_router_docstrings, get_registered_domains


SEQUENCER_COMMANDS = {
    "create",
    "get",
    "add_binding",
    "add_track",
    "add_section",
    "set_keys",
    "add_event_key",
    "set_range",
    "validate",
}


def test_sequencer_is_a_core_domain() -> None:
    assert "sequencer" in CORE_DOMAINS
    assert "sequencer" in get_registered_domains(None)


def test_sequencer_fallback_exposes_all_nine_commands() -> None:
    commands = {command["name"] for command in FALLBACK_COMMANDS["sequencer"]}
    assert commands == SEQUENCER_COMMANDS


def test_sequencer_router_docstring_lists_every_command() -> None:
    docstring = build_router_docstrings(None)["sequencer"]
    assert "sequencer_cmd" in docstring
    for command in SEQUENCER_COMMANDS:
        assert command in docstring
    assert "time_unit" in docstring
    assert "expected_fingerprint" in docstring
