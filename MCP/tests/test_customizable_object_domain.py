"""CustomizableObject domain surface tests (no editor required)."""

from __future__ import annotations

import json
from pathlib import Path

from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capabilities import CORE_DOMAINS, get_registered_domains, router_descriptions
from cortex_mcp.response import MAX_RESPONSE_CHARS, compact_json, format_native_page
from cortex_mcp.tool_guides import TOOL_GUIDES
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
    "create_object",
    "create_instance",
    "list_node_types",
    "remove_node",
    "move_node",
    "list_parameters",
    "set_instance_state",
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


def test_customizable_object_fallback_exposes_all_eighteen_commands() -> None:
    assert {command["name"] for command in FALLBACK_COMMANDS["customizable_object"]} == CUSTOMIZABLE_OBJECT_COMMANDS


def test_customizable_object_mutators_require_a_fingerprint() -> None:
    for name in ("add_node", "link", "set_node_props", "remove_node", "move_node"):
        params = _params(name)
        assert params["expected_fingerprint"]["required"] is True
        assert params["dry_run"]["required"] is False
        assert params["save"]["required"] is False


def test_customizable_object_add_node_takes_class_or_node_type() -> None:
    params = _params("add_node")
    assert params["class"]["required"] is False
    assert params["node_type"]["required"] is False


def test_customizable_object_creators_and_state_command_contract() -> None:
    assert _params("create_object")["asset_path"]["required"] is True
    assert _params("create_object")["root_object_name"]["required"] is False
    create_instance = _params("create_instance")
    assert create_instance["asset_path"]["required"] is True
    assert create_instance["customizable_object"]["required"] is True
    assert _params("set_instance_state")["instance"]["required"] is True
    assert _params("set_instance_state")["state"]["required"] is True
    assert _params("compile")["options"]["required"] is False
    assert _params("bake")["options"]["required"] is False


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
    for name in ("list_instances", "get_instance", "get_graph", "get_job", "list_node_types", "list_parameters"):
        assert ("customizable_object", name) in NATIVE_LIMIT_COMMANDS
    assert {"limit", "offset", "search", "recommended_only"} <= set(_params("list_node_types"))
    assert {"limit", "offset", "parameter"} <= set(_params("list_parameters"))
    assert {"limit", "offset"} <= set(_params("list_instances"))
    assert {"limit", "offset", "parameter", "option_offset", "option_limit"} <= set(_params("get_instance"))
    assert {"limit", "offset", "node", "pin_offset", "pin_limit", "link_offset", "link_limit"} <= set(_params("get_graph"))
    assert {"field", "offset", "limit"} <= set(_params("get_job"))


def test_customizable_object_job_summary_is_bounded_and_field_paging_continues() -> None:
    diagnostics = [{"severity": "error", "message": "x" * 400} for _ in range(20)]
    summary = {
        "job_id": "11111111-2222-3333-4444-555555555555",
        "kind": "compile",
        "status": "failed",
        "target": "/Game/CO",
        "elapsed_seconds": 1.5,
        "result": {
            "compile_result": "errors",
            "compiled": False,
            "error_count": 123,
            "warning_count": 0,
            "diagnostics": diagnostics,
            "diagnostics_total": 123,
            "diagnostics_preview_truncated": True,
            "saved_packages_total": 0,
            "applied_total": 0,
            "ignored_total": 0,
            "components_total": 0,
        },
        "fields": {"diagnostics": 123},
    }
    assert len(compact_json(summary)) <= MAX_RESPONSE_CHARS

    page = {
        "job_id": summary["job_id"],
        "kind": "compile",
        "status": "failed",
        "field": "diagnostics",
        "items": [{"severity": "error", "message": "y" * 2000} for _ in range(50)],
        "total": 123,
        "offset": 0,
        "limit": 50,
        "returned_count": 50,
        "has_more": True,
        "next_offset": 50,
    }
    params = {"job_id": summary["job_id"], "field": "diagnostics", "offset": 0, "limit": 50}
    refused = json.loads(format_native_page(page, "customizable_object.get_job", params))
    assert refused["_error"] == "RESPONSE_TOO_LARGE"
    assert refused["_native_page_omitted"] is True
    assert refused["reader_complete"] is False
    assert "items" not in refused
    assert "next_offset" not in refused
    assert len(compact_json(refused)) <= MAX_RESPONSE_CHARS

    small_page = dict(page, items=page["items"][:2], returned_count=2, next_offset=50)
    accepted = json.loads(format_native_page(small_page, "customizable_object.get_job", params))
    assert accepted["next_offset"] == 50
    assert accepted["returned_count"] == 2


def test_customizable_object_router_summary_and_guide_cover_core_contract() -> None:
    summary = router_descriptions(CORE_DOMAINS)["customizable_object"]
    assert 'More: core_cmd capabilities {domain:"customizable_object"}.' in summary
    assert "job_id" in summary and "get_job" in summary

    guide = TOOL_GUIDES["customizable_object_cmd"]
    assert "expected_fingerprint" in guide
    for command in (
        "get_graph", "add_node", "link", "set_node_props", "compile",
        "update_instance", "bake", "set_parameter", "get_job",
        "create_object", "create_instance", "list_node_types", "remove_node", "move_node",
        "list_parameters", "set_instance_state",
    ):
        assert command in guide
