"""Sequencer domain surface tests (no editor required)."""

from __future__ import annotations

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, get_registered_domains, router_descriptions
from cortex_mcp.tool_guides import TOOL_GUIDES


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
    "add_marked_frame",
    "remove_marked_frame",
    "open",
    "play",
    "pause",
    "set_playback_time",
    "get_playback_state",
}


def test_sequencer_is_a_core_domain() -> None:
    assert "sequencer" in CORE_DOMAINS
    assert "sequencer" in get_registered_domains(None)


def test_sequencer_fallback_exposes_all_commands() -> None:
    commands = {command["name"] for command in FALLBACK_COMMANDS["sequencer"]}
    assert commands == SEQUENCER_COMMANDS


def test_sequencer_router_summary_and_guide_cover_core_contract() -> None:
    summary = router_descriptions(CORE_DOMAINS)["sequencer"]
    assert 'More: core_cmd capabilities {domain:"sequencer"}.' in summary
    assert "time_unit" in summary
    assert "fingerprint-guarded" in summary

    guide = TOOL_GUIDES["sequencer_cmd"]
    assert "expected_fingerprint" in guide
    assert "time_unit" in guide
    assert "validate" in guide
