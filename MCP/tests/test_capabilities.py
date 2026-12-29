"""Tests for capabilities cache loading, fixed router descriptions and presets."""

import json
import logging
import os
import re
from pathlib import Path
from unittest.mock import MagicMock

import pytest

from cortex_mcp.capabilities import (
    CORE_DOMAINS,
    TOOL_DOMAINS,
    anim_notes,
    get_registered_domains,
    load_capabilities_cache,
    resolve_toolset,
    router_descriptions,
)
from cortex_mcp._fallback_generated import FALLBACK_COMMANDS as _FALLBACK_STRUCTURED
from cortex_mcp import wiki
from cortex_mcp.tools.routers import make_router


FIXTURES_DIR = Path(__file__).parent / "fixtures"

# Public router descriptions are fixed summaries with a discovery pointer. Parameter
# signatures (``dry_run: boolean = optional``) must never appear in them.
_PARAMETER_SIGNATURE = re.compile(
    r"\b[a-z_][a-z0-9_]*: (?:string|boolean|number|integer|array|object|any)\b"
)


def _command(domain: str, name: str, source):
    return next(cmd for cmd in source[domain] if cmd["name"] == name)


def test_remove_graph_fallback_contract_is_explicit():
    cmd = _command("blueprint", "remove_graph", _FALLBACK_STRUCTURED)
    params = {p["name"]: p for p in cmd["params"]}

    for name in ("asset_path", "dry_run", "compile", "save"):
        assert params[name]["required"] is True
    # Exactly one of name (single graph) or names (batch, issue 274) is required; neither is required alone.
    assert params["name"]["required"] is False
    assert params["names"]["type"] == "array"

    assert params["dry_run"]["type"] == "boolean"
    assert params["compile"]["type"] == "boolean"
    assert params["save"]["type"] == "boolean"
    assert params["cascade_exec_chain"] == {
        "name": "cascade_exec_chain", "type": "boolean", "required": False
    }
    assert params["expected_fingerprint"]["type"] == "object"
    assert params["expected_validation_hash"]["type"] == "string"


def test_capabilities_fixture_reports_current_plugin_version():
    fixture = json.loads(
        (FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8")
    )
    assert fixture["plugin_version"] == "0.4.117"


def test_load_capabilities_cache_reads_saved_cortex_file(tmp_path):
    """Capabilities cache should be read from Saved/Cortex/capabilities-cache.json."""
    project_dir = tmp_path
    cache_dir = project_dir / "Saved" / "Cortex"
    cache_dir.mkdir(parents=True)

    expected = json.loads((FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8"))
    (cache_dir / "capabilities-cache.json").write_text(json.dumps(expected), encoding="utf-8")

    old_project_dir = os.environ.get("CORTEX_PROJECT_DIR")
    os.environ["CORTEX_PROJECT_DIR"] = str(project_dir)
    try:
        loaded = load_capabilities_cache()
        assert loaded == expected
    finally:
        if old_project_dir is None:
            del os.environ["CORTEX_PROJECT_DIR"]
        else:
            os.environ["CORTEX_PROJECT_DIR"] = old_project_dir


def test_router_descriptions_are_fixed_and_point_to_capability_discovery():
    descriptions = router_descriptions(CORE_DOMAINS)

    for domain in CORE_DOMAINS:
        assert domain in descriptions
        assert " = optional" not in descriptions[domain]
        assert _PARAMETER_SIGNATURE.search(descriptions[domain]) is None
        if domain == "core":
            assert 'core_cmd(command="capabilities") returns the wiki index' in descriptions["core"]
            assert 'params={"page":"<name>"}' in descriptions["core"]
            assert 'params={"domain":"<d>", "format":"text"}' in descriptions["core"]
            assert "never proves a command is executable" in descriptions["core"]
            assert "graph.describe_node before graph.add_node" in descriptions["core"]
            assert "umg.set_widget_variable" in descriptions["core"]
        else:
            assert descriptions[domain].endswith(
                f'More: core_cmd capabilities {{domain:"{domain}"}}.'
            )

    assert "query_datatable" not in descriptions["data"]
    assert "save_asset" not in descriptions["core"]


def test_data_router_guide_keeps_large_read_guidance():
    guide = wiki.page_body("data")
    assert "For large raw DataTable, StringTable, or DataAsset reads" in guide
    for command in (
        "export_datatable_json", "export_string_table_json", "export_data_assets_json",
        "export_schema_json", "export_bulk_json", "compare_data_json",
    ):
        assert command in guide
    assert "compact summaries" in guide


def test_editor_router_hint_warns_about_trusted_python():
    """Editor router docs should warn agents before using run_python."""
    docstring = router_descriptions(CORE_DOMAINS)["editor"]

    assert "high-trust escape hatch" in docstring
    assert "prefer structured Cortex commands" in docstring
    assert "mutate assets/files" in docstring


def test_editor_capabilities_include_python_and_cvars():
    """Editor capabilities fixture should expose trusted Python and CVar commands."""
    capabilities = json.loads((FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8"))
    editor_commands = {
        cmd["name"]: cmd
        for cmd in capabilities["domains"]["editor"]["commands"]
    }

    for command_name in ("run_python", "get_cvar", "set_cvar", "list_cvars"):
        assert command_name in editor_commands

    run_python_params = {param["name"]: param for param in editor_commands["run_python"]["params"]}
    assert "code" in run_python_params
    assert run_python_params["code"]["required"] is True
    assert "run_next_tick" in run_python_params
    assert "defer" not in run_python_params

    description = editor_commands["run_python"]["description"]
    assert "high-trust escape hatch" in description
    assert "prefer structured Cortex commands" in description
    assert "mutate assets/files" in description


def test_fallback_editor_has_python_and_cvars_without_defer():
    """Generated no-editor fallback should match the selected editor slice."""
    fallback_commands = {cmd["name"]: cmd for cmd in _FALLBACK_STRUCTURED["editor"]}

    for command_name in ("run_python", "get_cvar", "set_cvar", "list_cvars"):
        assert command_name in fallback_commands

    run_python_params = {param["name"] for param in fallback_commands["run_python"].get("params", [])}
    assert "code" in run_python_params
    assert "run_next_tick" in run_python_params
    assert "defer" not in run_python_params


def test_fallback_batch_query_exposes_rollback_controls():
    """Fallback core batch_query metadata must advertise the failure-atomic controls so a
    no-cache session can still invoke rollback-enabled batches."""
    fallback_commands = {cmd["name"]: cmd for cmd in _FALLBACK_STRUCTURED["core"]}
    batch_params = {param["name"] for param in fallback_commands["batch_query"].get("params", [])}
    assert "commands" in batch_params
    assert "steps" in batch_params
    assert "stop_on_error" in batch_params
    assert "rollback_on_error" in batch_params
    assert "verify_rollback" in batch_params


def test_fallback_graph_includes_describe_node():
    """Fallback graph metadata must expose describe_node alongside the authoring commands."""
    command_names = {cmd["name"] for cmd in _FALLBACK_STRUCTURED["graph"]}
    assert "describe_node" in command_names


def test_fallback_umg_includes_set_widget_variable():
    """Fallback umg metadata must expose the is_variable repair command."""
    command_names = {cmd["name"] for cmd in _FALLBACK_STRUCTURED["umg"]}
    assert "set_widget_variable" in command_names


def test_anim_absent_from_fallback_fixture_until_promoted():
    """Phase A anim is live-capabilities only; fallback promotion needs an explicit fixture update."""
    fixture = json.loads((FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8"))

    assert "anim" not in fixture.get("domains", {})
    assert "animation" not in fixture.get("domains", {})
    assert "anim" not in _FALLBACK_STRUCTURED
    assert "animation" not in _FALLBACK_STRUCTURED


def test_missing_cache_logs_warning_and_descriptions_remain_fixed(caplog, tmp_path):
    """Missing cache logs a warning; fixed router descriptions do not depend on it."""
    old_project_dir = os.environ.get("CORTEX_PROJECT_DIR")
    os.environ["CORTEX_PROJECT_DIR"] = str(tmp_path)
    try:
        with caplog.at_level(logging.WARNING):
            loaded = load_capabilities_cache()
            docstrings = router_descriptions()

        assert loaded is None
        for domain in CORE_DOMAINS:
            assert domain in docstrings
            if domain != "core":
                assert f'More: core_cmd capabilities {{domain:"{domain}"}}.' in docstrings[domain]
        assert "capabilities cache" in caplog.text.lower()
    finally:
        if old_project_dir is None:
            del os.environ["CORTEX_PROJECT_DIR"]
        else:
            os.environ["CORTEX_PROJECT_DIR"] = old_project_dir


# --- get_registered_domains tests ---


def test_get_registered_domains_returns_core_when_no_cache():
    """No capabilities cache should return only core domains."""
    assert get_registered_domains(None) == CORE_DOMAINS


def test_get_registered_domains_returns_core_when_empty_domains():
    """Cache with empty domains dict should return only core domains."""
    assert get_registered_domains({"domains": {}}) == CORE_DOMAINS


def test_get_registered_domains_includes_gen_when_in_cache():
    """Cache with gen domain should include gen in registered domains."""
    capabilities = {"domains": {"gen": {"commands": []}}}
    registered = get_registered_domains(capabilities)
    assert registered == CORE_DOMAINS + ("gen",)


def test_anim_is_optional_domain_not_core():
    """Animation is exposed only when live capabilities prove the editor registered anim."""
    assert "anim" not in CORE_DOMAINS
    assert get_registered_domains(None) == CORE_DOMAINS


def test_get_registered_domains_includes_anim_when_in_cache():
    """Cache with anim domain should include anim in registered domains."""
    capabilities = {"domains": {"anim": {"commands": []}}}
    registered = get_registered_domains(capabilities)
    assert registered == CORE_DOMAINS + ("anim",)


def test_get_registered_domains_returns_core_when_malformed():
    """Malformed cache (no domains key) should return only core domains."""
    assert get_registered_domains({"unexpected_key": True}) == CORE_DOMAINS
    assert get_registered_domains({"domains": "not_a_dict"}) == CORE_DOMAINS


def test_statetree_is_core_domain():
    """StateTree is a core domain backed by an on-demand statetree_compose page."""
    assert "statetree" in CORE_DOMAINS
    assert "statetree_compose" in router_descriptions(CORE_DOMAINS)["statetree"]
    assert "spec-statetree_compose" in wiki.page_names()


# --- Minimal router docstrings tests ---


DOMAINS_WITH_COMMANDS = list(CORE_DOMAINS)


class TestFixedRouterDescriptions:
    @pytest.mark.parametrize("domain", DOMAINS_WITH_COMMANDS)
    def test_domain_points_to_on_demand_capabilities(self, domain: str):
        text = router_descriptions(CORE_DOMAINS)[domain]
        if domain == "core":
            assert 'core_cmd(command="capabilities"' in text
        else:
            assert f'More: core_cmd capabilities {{domain:"{domain}"}}.' in text

    @pytest.mark.parametrize("domain", DOMAINS_WITH_COMMANDS)
    def test_domain_drops_parameter_signatures(self, domain: str):
        text = router_descriptions(CORE_DOMAINS)[domain]
        assert " = optional" not in text
        assert _PARAMETER_SIGNATURE.search(text) is None

    def test_descriptions_do_not_require_a_cache(self):
        assert router_descriptions(None) == router_descriptions(CORE_DOMAINS)


# --- gen-enabled registration path tests ---


def test_gen_router_description_included_for_registered_domain():
    descriptions = router_descriptions(CORE_DOMAINS + ("gen",))
    assert "gen" in descriptions
    assert 'More: core_cmd capabilities {domain:"gen"}.' in descriptions["gen"]


def test_optional_router_descriptions_excluded_without_registration():
    descriptions = router_descriptions(None)
    assert "gen" not in descriptions
    assert "anim" not in descriptions


def test_anim_notes_include_live_inspection_and_complete_family_commands():
    notes = anim_notes(
        ["get_sequence_info", "add_named_notify", "update_named_notify", "remove_named_notify"]
    )
    assert "get_sequence_info" in notes
    assert "add_named_notify" in notes
    assert "sequence named-notify authoring" in notes
    assert "Only call animation authoring commands that appear in live capabilities" in notes
    for authoring_name in ("add_notify", "update_notify", "remove_notify", "set_curve_keys"):
        assert authoring_name not in notes
    assert "save_asset" not in notes


def test_anim_docstrings_advertise_only_complete_phase_b2_families():
    """Live anim hints advertise all twelve authoring commands only as complete families."""
    command_names = [
        "add_named_notify", "update_named_notify", "remove_named_notify",
        "add_curve", "set_curve_keys", "remove_curve",
        "add_montage_section", "update_montage_section", "remove_montage_section",
        "add_socket", "set_socket_transform", "remove_socket",
    ]
    docstring = anim_notes(command_names)

    for command_name in command_names:
        assert command_name in docstring
    assert "save defaults to false" in docstring
    assert "selector { index, socket_name, bone_name }" in docstring
    assert "Do not invent later-stage AnimBP authoring" in docstring
    assert "add_notify" not in docstring


def test_anim_docstrings_advertise_only_complete_phase_c_families():
    commands = [
        "add_notify", "update_notify", "remove_notify",
        "add_notify_state", "update_notify_state", "remove_notify_state",
    ]
    docstring = anim_notes(commands)
    assert "add_notify" in docstring
    assert "add_notify_state" in docstring
    assert "set_curve_keys" not in docstring
    assert "save_asset" not in docstring


@pytest.mark.parametrize(
    "partial_family",
    [
        ["add_notify", "update_notify"],
        ["add_notify_state", "remove_notify_state"],
    ],
)
def test_anim_docstrings_do_not_promote_partial_phase_c_family(partial_family):
    """Object-notify and notify-state families are independently capability-gated."""
    docstring = anim_notes(partial_family)
    for command_name in (
        "add_notify", "update_notify", "remove_notify",
        "add_notify_state", "update_notify_state", "remove_notify_state",
    ):
        assert command_name not in docstring


def test_anim_docstrings_do_not_promote_incomplete_family():
    """A partial live cache must not advertise any incomplete B2 family."""
    docstring = anim_notes(["add_curve"])
    for command_name in ("add_curve", "set_curve_keys", "remove_curve", "add_montage_section", "add_socket"):
        assert command_name not in docstring


def test_anim_docstrings_advertise_the_function_rebind_family():
    docstring = anim_notes(["rebind_function"])
    assert "rebind_function" in docstring
    assert "function rebind" in docstring
    assert "dry_run defaults to true" in docstring
    # The old FUNCTION is retired with the guarded function-graph removal, never with remove_variable (variables only).
    assert "remove_graph" in docstring
    assert "dry_run=true" in docstring
    function_sentence = docstring[docstring.index("rebind_function retargets") :]
    function_sentence = function_sentence[: function_sentence.index(".") + 1] if "." in function_sentence else function_sentence
    assert "remove_variable" not in function_sentence
    assert "adopt_native_member" in docstring
    assert "add_notify" not in docstring


def test_anim_docstrings_advertise_runtime_pose_sampling_when_live():
    """sample_runtime_pose is a read-only PIE inspection command: advertised whenever the live editor exposes it."""
    live = anim_notes(["sample_runtime_pose"])
    assert "sample_runtime_pose" in live
    assert "game time" in live

    absent = anim_notes(["get_animbp_info"])
    assert "sample_runtime_pose" not in absent


class TestFallbackDrift:
    """Detect drift between generated fallback and capabilities cache fixture.

    If these tests fail, run: cd MCP && uv run python scripts/sync_fallback.py --from-fixture
    """

    @pytest.fixture()
    def cache_domains(self) -> dict:
        data = json.loads((FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8"))
        return data["domains"]

    def test_command_names_match(self, cache_domains):
        """Every command in the cache fixture must appear in the fallback, and vice versa."""
        for domain_name, domain_info in cache_domains.items():
            if domain_name not in _FALLBACK_STRUCTURED:
                continue
            cache_cmds = {cmd["name"] for cmd in domain_info.get("commands", [])}
            fallback_cmds = {cmd["name"] for cmd in _FALLBACK_STRUCTURED[domain_name]}

            missing = cache_cmds - fallback_cmds
            extra = fallback_cmds - cache_cmds
            assert not missing and not extra, (
                f"Domain '{domain_name}' command mismatch.\n"
                f"  Missing from fallback: {missing}\n"
                f"  Extra in fallback: {extra}\n"
                f"  Fix: cd MCP && uv run python scripts/sync_fallback.py --from-fixture"
            )

        expected_data_exports = {
            "export_datatable_json",
            "export_string_table_json",
            "export_data_assets_json",
            "export_schema_json",
            "export_bulk_json",
            "compare_data_json",
        }
        cache_data_cmds = {cmd["name"] for cmd in cache_domains["data"].get("commands", [])}
        fallback_data_cmds = {cmd["name"] for cmd in _FALLBACK_STRUCTURED["data"]}

        assert expected_data_exports <= cache_data_cmds
        assert expected_data_exports <= fallback_data_cmds

    def test_parameter_signatures_match(self, cache_domains):
        """Parameter names, types, and required/optional must match between cache and fallback."""
        mismatches = []
        for domain_name, domain_info in cache_domains.items():
            if domain_name not in _FALLBACK_STRUCTURED:
                continue
            fallback_by_name = {cmd["name"]: cmd for cmd in _FALLBACK_STRUCTURED[domain_name]}
            for cmd in domain_info.get("commands", []):
                cmd_name = cmd["name"]
                if cmd_name not in fallback_by_name:
                    continue  # caught by test_command_names_match
                cache_params = [
                    (p["name"], p.get("type", "any"), p.get("required", False))
                    for p in cmd.get("params", [])
                ]
                fallback_params = [
                    (p["name"], p.get("type", "any"), p.get("required", False))
                    for p in fallback_by_name[cmd_name].get("params", [])
                ]
                if cache_params != fallback_params:
                    mismatches.append(
                        f"  {domain_name}.{cmd_name}:\n"
                        f"    cache:    {cache_params}\n"
                        f"    fallback: {fallback_params}"
                    )
        assert not mismatches, (
            f"Parameter drift detected in {len(mismatches)} commands:\n"
            + "\n".join(mismatches)
            + "\n\nFix: cd MCP && uv run python scripts/sync_fallback.py --from-fixture"
        )

    def test_fallback_domains_subset_of_cache(self, cache_domains):
        """Generated fallback should not contain domains absent from cache."""
        extra = set(_FALLBACK_STRUCTURED) - set(cache_domains)
        assert not extra, (
            f"Fallback has domains not in cache: {extra}. "
            f"Regenerate from current cache."
        )

def test_blueprint_set_class_defaults_exposes_batch_items():
    """The AI-facing fallback must advertise set_class_defaults batch mode."""
    capabilities = json.loads((FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8"))
    blueprint_commands = capabilities["domains"]["blueprint"]["commands"]
    cache_command = next(cmd for cmd in blueprint_commands if cmd["name"] == "set_class_defaults")
    fallback_command = next(cmd for cmd in _FALLBACK_STRUCTURED["blueprint"] if cmd["name"] == "set_class_defaults")

    cache_params = {param["name"] for param in cache_command["params"]}
    fallback_params = {param["name"] for param in fallback_command["params"]}

    assert "items" in cache_params
    assert "items" in fallback_params


def test_graph_set_pin_value_capability_includes_typed_text():
    capabilities = json.loads((FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8"))
    graph_commands = capabilities["domains"]["graph"]["commands"]
    set_pin = next(command for command in graph_commands if command["name"] == "set_pin_value")
    params = {param["name"]: param for param in set_pin["params"]}

    assert params["value"]["required"] is False
    assert params["text"]["type"] == "object"
    assert params["text"]["required"] is False
    assert params["expected_fingerprint"]["type"] == "object"
    assert params["graph_kind"]["required"] is False
    assert params["owning_interface"]["required"] is False


def test_live_operation_schema_commands_advertised():
    fixture = json.loads((FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8"))
    core_cmds = {cmd["name"] for cmd in fixture["domains"]["core"]["commands"]}
    graph_cmds = {cmd["name"] for cmd in fixture["domains"]["graph"]["commands"]}
    umg_cmds = {cmd["name"] for cmd in fixture["domains"]["umg"]["commands"]}
    assert "get_operation_schema" in core_cmds
    assert "describe_node" in graph_cmds
    assert "set_widget_variable" in umg_cmds
    fallback_core = {cmd["name"] for cmd in _FALLBACK_STRUCTURED["core"]}
    assert "get_operation_schema" in fallback_core


def test_batch_query_aliases_are_not_independently_required():
    fixture = json.loads((FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8"))
    fixture_batch = next(
        command for command in fixture["domains"]["core"]["commands"]
        if command["name"] == "batch_query"
    )
    fallback_batch = next(
        command for command in _FALLBACK_STRUCTURED["core"]
        if command["name"] == "batch_query"
    )

    for batch_contract in (fixture_batch, fallback_batch):
        params = {param["name"]: param for param in batch_contract["params"]}
        assert params["commands"]["required"] is False
        assert params["steps"]["required"] is False


def test_core_router_hint_requires_live_editor_proof():
    docstring = router_descriptions(CORE_DOMAINS)["core"]
    assert "never proves a command is executable" in docstring
    assert "graph.describe_node before graph.add_node" in docstring


# --- cached description rendering (names-only) ---


def _full_cache() -> dict:
    return json.loads((FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8"))


def test_router_descriptions_ignore_capabilities_command_lists():
    """Fixed descriptions are independent of the capabilities command list."""
    capabilities = _full_cache()
    data_names = [command["name"] for command in capabilities["domains"]["data"]["commands"]]
    description = router_descriptions(CORE_DOMAINS)["data"]
    assert not any(name in description for name in data_names)
    assert " = optional" not in description
    assert _PARAMETER_SIGNATURE.search(description) is None

    core_save_asset = next(
        command
        for command in capabilities["domains"]["core"]["commands"]
        if command["name"] == "save_asset"
    )
    assert core_save_asset["params"], "signature metadata must remain in the cache"


# --- agent-facing capability inventory (names-only projection) ---


def _capability_document() -> dict:
    """Fixture-derived capability document that fits the MCP response budget.

    The complete live document (~118k compact characters) exceeds MAX_RESPONSE_CHARS, so the
    facade regressions use the fixture's real records for two domains: that exercises the names
    projection and the full inventory instead of the size refusal.
    """
    full = json.loads((FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8"))
    return {
        "plugin_version": full["plugin_version"],
        "domains": {name: full["domains"][name] for name in ("core", "reflect")},
    }


def test_core_names_view_never_truncates_the_saved_capabilities_cache(tmp_path, monkeypatch):
    """core_cmd(get_capabilities) detail=names is a response projection only.

    UEConnection's handshake and the Saved cache keep the complete signature inventory, so the
    projected read cannot leave the process without the full capability data.
    """
    capabilities = _capability_document()
    cache_dir = tmp_path / "Saved" / "Cortex"
    cache_dir.mkdir(parents=True)
    (cache_dir / "capabilities-cache.json").write_text(json.dumps(capabilities), encoding="utf-8")

    connection = MagicMock()
    connection.send_command.return_value = {"success": True, "data": capabilities}
    connection.send_command_cached.return_value = {"success": True, "data": capabilities}
    router = make_router("core", connection, "core docs")

    monkeypatch.setenv("CORTEX_PROJECT_DIR", str(tmp_path))

    names_view = json.loads(router("get_capabilities", {"detail": "names"}))
    assert names_view.get("_error") is None, names_view
    assert sorted(names_view["domains"]) == sorted(capabilities["domains"])
    assert all(
        isinstance(command, str)
        for domain in names_view["domains"].values()
        for command in domain["commands"]
    )

    # The projected read is never written back: the Saved cache stays complete.
    cached = load_capabilities_cache()
    assert cached == capabilities
    cached_save_asset = next(
        command
        for command in cached["domains"]["core"]["commands"]
        if command["name"] == "save_asset"
    )
    assert cached_save_asset["params"], "the Saved cache keeps the full signature inventory"

    full_view = json.loads(router("get_capabilities", {"detail": "full"}))
    assert full_view.get("_error") is None, full_view
    core_commands = {
        command["name"]: command for command in full_view["domains"]["core"]["commands"]
    }
    assert core_commands["save_asset"]["params"], "detail=full must keep the signature inventory"


# --- startup toolset presets (design §2.2) ---

REFLECT_STANDALONE_TOOL_NAMES = frozenset({
    "scan_project",
    "reflect_cache_status",
    "rebuild_graph_cache",
    "query_class_context",
    "impact_analysis",
})

# The six thin reflect wrappers (get_dependencies, get_referencers, query_class_detail,
# query_class_hierarchy, query_overrides, query_usages) were removed: reflect_cmd already
# lists the commands they wrapped. They must not come back through any preset.
REMOVED_REFLECT_WRAPPERS = frozenset({
    "get_dependencies",
    "get_referencers",
    "query_class_detail",
    "query_class_hierarchy",
    "query_overrides",
    "query_usages",
})

# ui domains: core, umg, mvvm, blueprint, graph, data, editor.
UI_TOOLSET = frozenset({
    "core_cmd", "umg_cmd", "mvvm_cmd", "blueprint_cmd", "graph_cmd", "data_cmd", "editor_cmd",
    "widget_compose", "blueprint_compose", "profile_operation_schema", "schema_generate",
    "apply_import_ops_json", "editor_restart", "editor_start",
})

# blueprint domains: core, blueprint, graph, reflect, object, editor.
BLUEPRINT_TOOLSET = frozenset({
    "core_cmd", "blueprint_cmd", "graph_cmd", "reflect_cmd", "object_cmd", "editor_cmd",
    "blueprint_compose", "editor_restart", "editor_start",
}) | REFLECT_STANDALONE_TOOL_NAMES

# data domains: core, data, object, editor.
DATA_TOOLSET = frozenset({
    "core_cmd", "data_cmd", "object_cmd", "editor_cmd",
    "schema_generate", "apply_import_ops_json", "editor_restart", "editor_start",
})

# fx domains: core, material, niagara, metasound, editor.
FX_TOOLSET = frozenset({
    "core_cmd", "material_cmd", "niagara_cmd", "metasound_cmd", "editor_cmd",
    "material_compose", "material_instance_compose", "editor_restart", "editor_start",
})

# level domains: core, level, object, editor.
LEVEL_TOOLSET = frozenset({
    "core_cmd", "level_cmd", "object_cmd", "editor_cmd", "level_compose",
    "editor_restart", "editor_start",
})

# ``all`` (the default) is the full registered surface for a project without optional domains.
DEFAULT_TOOLSET_SURFACE = frozenset(
    {f"{domain}_cmd" for domain in CORE_DOMAINS}
    | {
        "blueprint_compose", "material_compose", "material_instance_compose",
        "widget_compose", "level_compose", "scenario_compose", "statetree_compose",
        "editor_restart", "editor_start", "profile_operation_schema", "qa_test_step", "schema_generate",
        "apply_import_ops_json",
    }
    | REFLECT_STANDALONE_TOOL_NAMES
)


def _resolve_toolset(name, registered_domains):
    from cortex_mcp.capabilities import resolve_toolset

    return resolve_toolset(name, registered_domains)


def test_resolve_toolset_all_is_no_filter():
    assert _resolve_toolset("all", CORE_DOMAINS) is None


def test_resolve_toolset_returns_the_exact_design_presets():
    assert _resolve_toolset("ui", CORE_DOMAINS) == UI_TOOLSET
    assert _resolve_toolset("blueprint", CORE_DOMAINS) == BLUEPRINT_TOOLSET
    assert _resolve_toolset("data", CORE_DOMAINS) == DATA_TOOLSET
    assert _resolve_toolset("fx", CORE_DOMAINS) == FX_TOOLSET
    assert _resolve_toolset("level", CORE_DOMAINS) == LEVEL_TOOLSET


def test_resolve_toolset_refuses_an_unknown_name():
    with pytest.raises(ValueError, match=r"all, blueprint, data, fx, level, ui"):
        _resolve_toolset("bogus", CORE_DOMAINS)


class TestDescriptionToolReferences:
    """Validate that summaries and guides only reference real public tool names."""

    def _known_tools(self) -> set[str]:
        return (
            {f"{domain}_cmd" for domain in CORE_DOMAINS + ("gen", "anim", "replay")}
            | set(TOOL_DOMAINS)
        )

    def test_summaries_reference_existing_tools(self):
        known = self._known_tools()
        all_domains = CORE_DOMAINS + ("gen", "anim", "replay")
        for domain, description in router_descriptions(all_domains).items():
            for tool_name in re.findall(r"(\w+_(?:cmd|compose))", description):
                assert tool_name in known, (
                    f"router summary '{domain}' references unknown tool '{tool_name}'"
                )

    def test_pages_reference_existing_tools(self):
        known = self._known_tools()
        for page in wiki.page_names():
            for tool_name in re.findall(r"(\w+_(?:cmd|compose))", wiki.page_body(page)):
                assert tool_name in known, f"page '{page}' references unknown tool '{tool_name}'"
