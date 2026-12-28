"""Capabilities cache loading, router descriptions and startup toolset presets."""

from __future__ import annotations

import json
import logging
from pathlib import Path

from ._fallback_generated import FALLBACK_COMMANDS as _FALLBACK_STRUCTURED
from .tcp_client import _find_saved_dir


logger = logging.getLogger(__name__)

CORE_DOMAINS = (
    "core",
    "object",
    "data",
    "blueprint",
    "graph",
    "level",
    "material",
    "umg",
    "qa",
    "reflect",
    "editor",
    "statetree",
    "sequencer",
    "niagara",
    "metasound",
    "mvvm",
    "customizable_object",
    "automation",
    "nav",
    "ai",
)

_OPTIONAL_DOMAINS = ("gen", "anim", "replay")


def get_registered_domains(capabilities: dict | None = None) -> tuple[str, ...]:
    """Return core domains + any optional domains found in capabilities cache.

    Optional domains (e.g., gen) are only included when the editor has them
    registered.  No cache = core domains only (safe default).
    """
    if capabilities is None:
        return CORE_DOMAINS

    domains_data = capabilities.get("domains")
    if not isinstance(domains_data, dict):
        return CORE_DOMAINS

    extra = tuple(d for d in _OPTIONAL_DOMAINS if d in domains_data)
    return CORE_DOMAINS + extra


def load_capabilities_cache() -> dict | None:
    """Load the persisted capabilities cache from Saved/Cortex/ if present."""
    saved_dir = _find_saved_dir()
    if saved_dir is None:
        logger.warning("Saved directory not found; capabilities cache unavailable")
        return None

    cache_path = saved_dir / "Cortex" / "capabilities-cache.json"
    if not cache_path.is_file():
        logger.warning("Capabilities cache not found at %s", cache_path)
        return None

    try:
        return json.loads(cache_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        logger.warning("Failed to load capabilities cache from %s: %s", cache_path, exc)
        return None


_missing = set(CORE_DOMAINS) - set(_FALLBACK_STRUCTURED)
if _missing:
    raise ImportError(
        f"Generated fallback missing core domains: {_missing}. "
        f"Run: cd MCP && uv run python scripts/sync_fallback.py"
    )


# --- fixed router descriptions (issue #432) ---------------------------------------------
#
# Descriptions are fixed per domain and do not enumerate command names (a few that agents miss
# without a mention are named, with the router that owns them, issue #500): the
# capabilities cache, Saved cache, generated fallback and live editor already own that
# discovery surface (core.capabilities / core.get_operation_schema).  This keeps the
# always-loaded tools/list payload independent of the project's command count.

_ROUTER_SUMMARIES: dict[str, str] = {
    "core": (
        "Core asset lifecycle, redirectors, undo, batch_query, run_steps (playtest chains) and shutdown. Every *_cmd uses "
        "the `{command, params}` envelope (operation fields go inside params, not top level). "
        "Discover with "
        'core_cmd(command="capabilities", params={"domain":"<d>", "format":"text"}) '
        "(text is smallest; domain adds notes/specs; Saved cache works offline). capabilities "
        "alone lists commands and required params. "
        "core.get_operation_schema {operation: \"domain.command\"} is the live contract; a "
        "cache never proves a command is executable. Python-side core commands: get_status, "
        "switch_editor, schema_status, get_data_catalog, get_capabilities. Use "
        "graph.describe_node before graph.add_node, and umg.set_widget_variable before "
        "referencing a designer widget from a graph."
    ),
    "object": (
        "Object properties: describe paths/types/editability, get one path, set one path (one "
        "undo step, dry_run, force for EditConst/Transient/Deprecated); use object_cmd instead "
        "of editor run_python for long-tail properties."
    ),
    "data": (
        "DataTables, DataAssets, StringTables, CurveTables, GameplayTags, catalog and bulk JSON "
        "import/export; large raw reads use export_*_json commands (files plus compact summaries)."
    ),
    "blueprint": (
        "Blueprint info, variables, functions, components, class defaults, compile and graph "
        "removal; create or update whole Blueprints with blueprint_compose."
    ),
    "graph": (
        "Blueprint graph nodes, pins and links; guarded apply_patch/apply_text; use describe_node "
        "before add_node."
    ),
    "level": (
        "Level actors: spawn, transform, properties, components, folders, data layers and "
        "streaming; batch actor operations use level_compose."
    ),
    "material": (
        "Materials, instances, expression nodes, parameters and compile; whole material graphs "
        "use material_compose or material_instance_compose."
    ),
    "umg": (
        "Widget Blueprints: tree, properties, styling, bindings, animations; live PIE widgets: "
        "find_live, get_live_tree, act; screens: widget_compose."
    ),
    "qa": (
        "PIE QA actions, observe, assert; wait_for (type delay replaces sleeps); "
        "editor_cmd inject_input_sequence; qa_test_step, scenario_compose."
    ),
    "reflect": "C++/Blueprint class hierarchy, details, overrides, usages and asset references.",
    "editor": (
        "Editor/PIE control, screenshots, live coding; inject_input_sequence; "
        "qa_cmd wait_for (type delay). `run_python`: high-trust escape hatch (can mutate "
        "assets/files); prefer structured Cortex commands."
    ),
    "statetree": (
        "StateTree states, transitions, nodes, bindings, validate and compile; full structures "
        "use statetree_compose."
    ),
    "sequencer": (
        "Level Sequences: bindings, tracks, sections, keys, events, marked frames, ranges and "
        "playback; fingerprint-guarded; frame inputs need time_unit."
    ),
    "niagara": (
        "Niagara systems, emitters, modules and compile state; fingerprint-guarded; save defaults "
        "to false."
    ),
    "metasound": (
        "MetaSound graphs: I/O, nodes, connections, literals, compile and audition; "
        "fingerprint-guarded; save defaults to false."
    ),
    "mvvm": (
        "MVVM viewmodels, field-notify properties, bindings, events and conditions; type mismatch "
        "refuses with CONVERSION_REQUIRED."
    ),
    "customizable_object": (
        "Mutable objects: create, parameters, update, bake and guarded graph authoring with "
        "node discovery; jobs return job_id polled with get_job."
    ),
    "automation": (
        "Automation tests: list_tests filters pages; run_tests needs filters and returns a job "
        "polled with get_run (tests or dirty_packages); cancel_run stops for partial counts; "
        "list_reports lists retained runs."
    ),
    "nav": (
        "Read-only navmesh queries in editor or PIE (world auto|editor|pie): get_info lists nav "
        "data, bounds, agents; project_point, find_path, random_point, test_reachable answer "
        "valid/reachable false plus a reason, not an error."
    ),
    "ai": (
        "Behavior Trees, Blackboard keys, EQS queries: inspect, author, validate; writes need "
        "expected_fingerprint, save defaults to false."
    ),
    "anim": (
        "Animation inspection and guarded authoring; call only complete-family commands listed "
        "in notes, pass expected_fingerprint, preview with dry_run, save defaults to false."
    ),
    "replay": (
        "Recorded PIE input: list/inspect recordings, start a one-shot frame-exact replay (never "
        "inside batch_query), poll or cancel runs."
    ),
    "gen": (
        "AI generation (mesh, image, texturing): submit, poll job_status until imported/failed; "
        "gen_compose does both."
    ),
}


def router_descriptions(domains: tuple[str, ...] | None = None) -> dict[str, str]:
    """Fixed router descriptions for the registered domains, independent of command lists."""
    if domains is None:
        domains = CORE_DOMAINS
    descriptions: dict[str, str] = {}
    for domain in domains:
        summary = _ROUTER_SUMMARIES.get(
            domain, f"Route {domain}_cmd through the {{command, params}} envelope."
        )
        if domain != "core":
            summary = f'{summary} More: core_cmd capabilities {{domain:"{domain}"}}.'
        descriptions[domain] = summary
    return descriptions


# --- animation notes --------------------------------------------------------------------

_ANIM_INSPECTION_COMMANDS = {
    "list_assets",
    "get_sequence_info",
    "get_montage_info",
    "get_skeleton_info",
    "get_animbp_info",
    "sample_runtime_pose",
}
_ANIM_AUTHORING_FAMILIES = {
    "named notify": {"add_named_notify", "update_named_notify", "remove_named_notify"},
    "float curve": {"add_curve", "set_curve_keys", "remove_curve"},
    "montage section": {"add_montage_section", "update_montage_section", "remove_montage_section"},
    "skeleton socket": {"add_socket", "set_socket_transform", "remove_socket"},
    "object notify": {"add_notify", "update_notify", "remove_notify"},
    "notify state": {"add_notify_state", "update_notify_state", "remove_notify_state"},
    "function rebind": {"rebind_function"},
}


def anim_notes(command_names: set[str] | list[str]) -> str:
    """Full animation guidance from live command names, gated by complete authoring families."""
    ordered_names = list(dict.fromkeys(command_names))
    live_names = set(ordered_names)
    lines = [
        "CortexAnimation supports inspection plus guarded authoring proven by live capabilities."
    ]
    complete_families = [
        family_name
        for family_name, family_commands in _ANIM_AUTHORING_FAMILIES.items()
        if family_commands <= live_names
    ]
    allowed = set(_ANIM_INSPECTION_COMMANDS)
    for family_name, family_commands in _ANIM_AUTHORING_FAMILIES.items():
        if family_name in complete_families:
            allowed.update(family_commands)
    callable_names = [name for name in ordered_names if name in allowed]
    if callable_names:
        lines.append("Callable commands: " + ", ".join(callable_names) + ".")
    if complete_families:
        lines.append("Available guarded authoring families: " + ", ".join(complete_families) + ".")
        if "named notify" in complete_families:
            lines.append("Phase B sequence named-notify authoring is available.")
        if "function rebind" in complete_families:
            lines.append(
                "rebind_function retargets AnimBP function bindings and slots (dry_run defaults to true; pass the "
                "fingerprint from get_animbp_info; rebind while the old function still exists, then retire it with "
                "blueprint remove_graph, previewing with dry_run=true first). "
                "Variables are separate: move them with blueprint adopt_native_member."
            )
    if "sample_runtime_pose" in live_names:
        lines.append(
            "sample_runtime_pose reads bone transforms of a PIE skeletal mesh repeatedly over game time "
            "(set_time_dilation slows it with the game; space local, component or delta_from_ref) with optional "
            "anim-instance properties per sample; it needs a running PIE session."
        )
    lines.append(
        "Use precise canonical selectors for updates/removes, including montage selector { index, name, start_time } "
        "and socket selector { index, socket_name, bone_name }, pass expected_fingerprint for mutations, use "
        "dry_run=true to preview, and remember save defaults to false."
    )
    lines.append(
        "Only call animation authoring commands that appear in live capabilities and belong to a complete family. "
        "Do not invent later-stage AnimBP authoring, blendspace, retargeting, runtime preview, Sequencer, or Control Rig commands."
    )
    return " ".join(lines)


# --- startup toolsets (issue #432) ------------------------------------------------------
#
# ``CORTEX_TOOLSET`` is a startup registration filter, not an authorization boundary. Every
# public tool has exactly one owning domain; a preset selects domains, not individual tools.
# Optional domains (gen/anim/replay) are in no preset and remain reachable only through ``all``.

TOOL_DOMAINS: dict[str, str] = {
    "blueprint_compose": "blueprint",
    "material_compose": "material",
    "material_instance_compose": "material",
    "widget_compose": "umg",
    "level_compose": "level",
    "statetree_compose": "statetree",
    "scenario_compose": "qa",
    "qa_test_step": "qa",
    "gen_compose": "gen",
    "editor_restart": "editor",
    "editor_start": "editor",
    "schema_generate": "data",
    "apply_import_ops_json": "data",
    "profile_operation_schema": "umg",  # only profile is UMGAuthoring
    "scan_project": "reflect",
    "reflect_cache_status": "reflect",
    "rebuild_graph_cache": "reflect",
    "query_class_context": "reflect",
    "impact_analysis": "reflect",
}

TOOLSET_DOMAINS: dict[str, tuple[str, ...]] = {
    "blueprint": ("blueprint", "graph", "reflect", "object", "editor"),
    "data": ("data", "object", "editor"),
    "fx": ("material", "niagara", "metasound", "editor"),
    "level": ("level", "object", "editor"),
    "ui": ("umg", "mvvm", "blueprint", "graph", "data", "editor"),
}

TOOLSET_NAMES = ("all",) + tuple(TOOLSET_DOMAINS)


def resolve_toolset(name: str, registered_domains: tuple[str, ...]) -> frozenset[str] | None:
    """Resolve a startup toolset name to the public registration allowlist.

    ``all`` returns ``None`` (no filter, i.e. the registered surface). A named preset selects
    its domains (plus ``core``), intersects them with the registered domains, and includes every
    tool owned by a selected domain (``{d}_cmd`` plus ``TOOL_DOMAINS`` entries). An unknown name
    refuses startup. Toolset visibility is not execution policy.
    """
    normalized = (name or "all").strip().lower()
    if normalized == "all":
        return None

    preset_domains = TOOLSET_DOMAINS.get(normalized)
    if preset_domains is None:
        raise ValueError(
            f"CORTEX_TOOLSET={name!r} is invalid; choose one of {', '.join(TOOLSET_NAMES)}."
        )

    selected = ({"core", *preset_domains}) & set(registered_domains)
    return frozenset(
        {f"{domain}_cmd" for domain in selected}
        | {tool for tool, owner in TOOL_DOMAINS.items() if owner in selected}
    )
