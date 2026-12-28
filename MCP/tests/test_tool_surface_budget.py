"""Budget and preset contracts for the always-loaded MCP tool surface (issue #432)."""

from __future__ import annotations

import json
from pathlib import Path
from unittest.mock import MagicMock

import pytest
from mcp.server.fastmcp import FastMCP

import cortex_mcp.server as server
from cortex_mcp.capabilities import (
    CORE_DOMAINS,
    TOOL_DOMAINS,
    TOOLSET_DOMAINS,
    TOOLSET_NAMES,
    get_registered_domains,
    resolve_toolset,
)
from cortex_mcp.capability_index import domain_notes
from cortex_mcp.tool_guides import TOOL_GUIDES

FIXTURES_DIR = Path(__file__).parent / "fixtures"
SURFACE_BUDGET_CHARS = 27_000
ROUTER_CAP = 280
CORE_ROUTER_CAP = 900
COMPOSITE_CAP = 500
BLUEPRINT_COMPOSE_CAP = 750
STANDALONE_CAP = 400

COMPOSITE_TOOLS = {
    "blueprint_compose",
    "material_compose",
    "material_instance_compose",
    "widget_compose",
    "level_compose",
    "statetree_compose",
    "scenario_compose",
    "gen_compose",
}

MOVED_GUIDE_POINTERS = {
    "blueprint_compose": "blueprint",
    "material_compose": "material",
    "material_instance_compose": "material",
    "widget_compose": "umg",
    "level_compose": "level",
    "statetree_compose": "statetree",
    "editor_restart": "editor",
    "editor_start": "editor",
    "impact_analysis": "reflect",
}

REQUIRED_DESCRIPTION_PHRASES = {
    "blueprint_compose": (
        "mode='create'", "mode='update'", "patch", "dry_run", "expected_validation_hash",
        "prune_island", "retire_entries", "re-preview", "refused",
    ),
    "material_instance_compose": ("UMaterialInstanceConstant", "parameters"),
    "level_compose": ("save=true", "$ops[id].name", "stop_on_error", "dry_run"),
    "statetree_compose": ("schema_class", "expected_fingerprint", "validate"),
    "editor_restart": ("UNSAVED_CHANGES", "force=true", "starting"),
    "editor_start": ("editor_restart", "starting"),
    "impact_analysis": ("change_type", "deep_scan", "not_scanned"),
}


def _load_fixture() -> dict:
    return json.loads((FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8"))


def _worst_capabilities() -> dict:
    fixture = _load_fixture()
    anim = json.loads(
        (FIXTURES_DIR / "capabilities_anim_live.json").read_text(encoding="utf-8")
    )
    domains = dict(fixture["domains"])
    domains["anim"] = anim["domains"]["anim"]
    domains["gen"] = {"commands": []}
    domains.setdefault("replay", {"commands": []})
    return {"plugin_version": fixture.get("plugin_version"), "domains": domains}


def _empty_commands_copy(document: dict) -> dict:
    domains = {
        name: {"commands": []}
        for name in document["domains"]
    }
    return {"plugin_version": document.get("plugin_version"), "domains": domains}


def _registered(monkeypatch, capabilities: dict | None, toolset: str = "all") -> FastMCP:
    monkeypatch.setenv("CORTEX_TOOLSET", toolset)
    monkeypatch.setenv("CORTEX_RESPONSE_MODE", "text")
    monkeypatch.setattr(server, "load_capabilities_cache", lambda: capabilities)
    mcp = FastMCP("surface-budget-test")
    server._register_explicit_tools(mcp, MagicMock())
    return mcp


async def _serialized_tools(mcp: FastMCP) -> list[dict]:
    return [
        tool.model_dump(mode="json", by_alias=True, exclude_none=True)
        for tool in await mcp.list_tools()
    ]


def _surface_size(tools: list[dict]) -> int:
    return sum(
        len(json.dumps(tool, separators=(",", ":"), ensure_ascii=False))
        for tool in tools
    )


def _owner(tool_name: str) -> str:
    if tool_name.endswith("_cmd"):
        return tool_name[: -len("_cmd")]
    return TOOL_DOMAINS[tool_name]


@pytest.mark.anyio
@pytest.mark.parametrize("case", ["no_cache", "all_optional"])
async def test_default_surface_fits_budget(monkeypatch, case):
    capabilities = None if case == "no_cache" else _worst_capabilities()
    tools = await _serialized_tools(_registered(monkeypatch, capabilities))
    total = _surface_size(tools)
    assert len(tools) == (38 if case == "no_cache" else 42)
    assert total <= SURFACE_BUDGET_CHARS, f"{case}: {total} > {SURFACE_BUDGET_CHARS}"


@pytest.mark.anyio
async def test_surface_is_identical_for_fixture_and_empty_command_lists(monkeypatch):
    full = _worst_capabilities()
    empty = _empty_commands_copy(full)

    with_commands = await _serialized_tools(_registered(monkeypatch, full))
    without_commands = await _serialized_tools(_registered(monkeypatch, empty))

    assert with_commands == without_commands


@pytest.mark.anyio
async def test_per_tool_description_caps(monkeypatch):
    tools = await _serialized_tools(_registered(monkeypatch, _worst_capabilities()))
    by_name = {tool["name"]: tool for tool in tools}

    for name, tool in by_name.items():
        description = tool.get("description") or ""
        if name.endswith("_cmd"):
            cap = CORE_ROUTER_CAP if name == "core_cmd" else ROUTER_CAP
        elif name == "blueprint_compose":
            cap = BLUEPRINT_COMPOSE_CAP
        elif name in COMPOSITE_TOOLS:
            cap = COMPOSITE_CAP
        else:
            cap = STANDALONE_CAP
        assert len(description) <= cap, f"{name} description {len(description)} chars > {cap}"

    for name, domain in MOVED_GUIDE_POINTERS.items():
        assert name in by_name
        assert f'Specs: core_cmd capabilities {{domain:"{domain}"}}' in (by_name[name].get("description") or "")


@pytest.mark.anyio
async def test_moved_descriptions_keep_required_contract_phrases(monkeypatch):
    tools = {
        tool["name"]: tool
        for tool in await _serialized_tools(_registered(monkeypatch, _worst_capabilities()))
    }
    for name, phrases in REQUIRED_DESCRIPTION_PHRASES.items():
        description = tools[name].get("description") or ""
        for phrase in phrases:
            assert phrase in description, f"{name} description omits {phrase!r}"


@pytest.mark.anyio
async def test_every_registered_tool_has_an_owning_domain(monkeypatch):
    capabilities = _worst_capabilities()
    registered = get_registered_domains(capabilities)
    tools = await _serialized_tools(_registered(monkeypatch, capabilities))

    for tool in tools:
        name = tool["name"]
        owner = _owner(name)
        assert owner in registered, f"{name} is owned by unregistered domain {owner}"


def test_every_tool_guide_is_owned_and_served():
    capabilities = _worst_capabilities()
    registered = set(get_registered_domains(capabilities))
    public_tools = {f"{domain}_cmd" for domain in registered} | {
        name for name, owner in TOOL_DOMAINS.items() if owner in registered
    }

    for tool_name in TOOL_GUIDES:
        assert tool_name in public_tools, f"TOOL_GUIDES has unknown tool {tool_name}"
        if tool_name.endswith("_cmd"):
            owner = tool_name[: -len("_cmd")]
        else:
            owner = TOOL_DOMAINS[tool_name]
        assert owner in registered
        assert tool_name in TOOL_DOMAINS or tool_name.endswith("_cmd")
        assert tool_name in domain_notes(owner, capabilities)


@pytest.mark.anyio
async def test_each_preset_exposes_only_selected_domain_tools_plus_core_cmd(monkeypatch):
    capabilities = _worst_capabilities()
    registered = get_registered_domains(capabilities)
    all_tools = {
        tool["name"] for tool in await _serialized_tools(_registered(monkeypatch, capabilities))
    }

    for preset_name in TOOLSET_NAMES:
        if preset_name == "all":
            continue
        selected = ({"core"} | set(TOOLSET_DOMAINS[preset_name])) & set(registered)
        allowlist = resolve_toolset(preset_name, registered)
        expected = {name for name in all_tools if _owner(name) in selected}

        assert allowlist == expected, preset_name
        assert "core_cmd" in allowlist
        assert all(_owner(name) in selected for name in allowlist)

        # The real registered surface matches the resolved allowlist.
        tool_names = {
            tool["name"]
            for tool in await _serialized_tools(_registered(monkeypatch, capabilities, preset_name))
        }
        assert tool_names == expected, preset_name
        for optional_tool in ("gen_compose", "gen_cmd", "anim_cmd", "replay_cmd"):
            assert optional_tool not in tool_names, (preset_name, optional_tool)


@pytest.mark.anyio
async def test_live_pie_abilities_are_named_in_router_descriptions(monkeypatch):
    """Issue #500: agents only call what the always-loaded descriptions mention."""
    tools = {
        tool["name"]: tool.get("description") or ""
        for tool in await _serialized_tools(_registered(monkeypatch, _worst_capabilities()))
    }
    expected = {
        "umg_cmd": ("live PIE widgets", "find_live", "get_live_tree", "act"),
        "editor_cmd": ("inject_input_sequence", "qa_cmd wait_for", "type delay"),
        "qa_cmd": ("wait_for", "type delay", "editor_cmd inject_input_sequence"),
    }
    for name, phrases in expected.items():
        for phrase in phrases:
            assert phrase in tools[name], f"{name} description omits {phrase!r}"


def test_run_python_capability_names_the_structured_alternatives():
    commands = _load_fixture()["domains"]["editor"]["commands"]
    description = next(c["description"] for c in commands if c["name"] == "run_python")
    for phrase in (
        "umg.find_live", "umg.act", "qa.wait_for",
        "editor.execute_console_command", "editor.capture_screenshot",
    ):
        assert phrase in description
