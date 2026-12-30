"""The compact command index behind ``core_cmd capabilities`` and ``cortex://capabilities``.

The index is a map, not a schema: every registered command with its required parameter names,
one line per command in the text form. It is projected from the same authoritative
``get_capabilities`` document the live schema is built from, and it stays available (marked
unavailable) when the editor is down by reading the Saved capabilities cache or the generated
fallback metadata.
"""

from __future__ import annotations

import json
from pathlib import Path
from unittest.mock import MagicMock

import pytest

from cortex_mcp import wiki
from cortex_mcp._fallback_generated import FALLBACK_COMMANDS
from cortex_mcp.capability_index import (
    available_domains,
    build_payload,
    fallback_document,
    load_capability_document,
    project_commands,
)
from cortex_mcp.response import MAX_RESPONSE_CHARS, compact_json
from cortex_mcp.tools.routers import make_router

FIXTURES_DIR = Path(__file__).parent / "fixtures"
FIXTURE_TEXT = (FIXTURES_DIR / "capabilities_cache_full.json").read_text(encoding="utf-8")
DOCUMENT = json.loads(FIXTURE_TEXT)


def _commands(document: dict) -> dict[str, list[dict]]:
    return {
        domain: body["commands"] for domain, body in document["domains"].items()
    }


def _required_names(command: dict) -> list[str]:
    return [param["name"] for param in command.get("params", []) if param.get("required")]


def _live_connection(document: dict = DOCUMENT) -> MagicMock:
    connection = MagicMock()
    connection.send_command_cached.return_value = {"success": True, "data": document}
    return connection


def _editor_down_connection() -> MagicMock:
    connection = MagicMock()
    connection.send_command_cached.side_effect = ConnectionError("editor unavailable")
    return connection


def _resolve(payload: dict) -> dict:
    return json.loads(payload)


# --- projection -------------------------------------------------------------------------


def test_projection_lists_every_command_with_its_required_params():
    projected = project_commands(DOCUMENT)

    assert list(projected) == list(DOCUMENT["domains"])
    for domain, commands in _commands(DOCUMENT).items():
        assert [entry["name"] for entry in projected[domain]] == [c["name"] for c in commands]
        assert [entry["required"] for entry in projected[domain]] == [
            _required_names(command) for command in commands
        ]
        assert all(set(entry) == {"name", "required"} for entry in projected[domain])


def test_projection_keeps_commands_without_required_params():
    projected = project_commands(DOCUMENT, domain="core")

    names = {entry["name"] for entry in projected["core"]}
    assert "list_dirty_packages" in names
    entry = next(entry for entry in projected["core"] if entry["name"] == "list_dirty_packages")
    assert entry["required"] == []


def test_unknown_projected_domain_is_absent():
    assert "not_a_domain" not in project_commands(DOCUMENT, domain="not_a_domain")


def test_available_domains_are_sorted_registered_names():
    assert available_domains(DOCUMENT) == sorted(DOCUMENT["domains"])
    assert available_domains({}) == []


# --- payloads and budgets ---------------------------------------------------------------


def test_json_payload_fits_the_response_budget():
    payload = build_payload(DOCUMENT)

    assert payload["format"] == "json"
    assert payload["source"] == "live_editor"
    assert payload["editor_available"] is True
    assert payload["requires_editor"] is True
    assert payload["domain_count"] == len(DOCUMENT["domains"])
    assert payload["command_count"] == sum(len(commands) for commands in _commands(DOCUMENT).values())
    assert payload["plugin_version"] == DOCUMENT["plugin_version"]
    assert len(compact_json(payload)) <= MAX_RESPONSE_CHARS


def test_text_payload_is_materially_smaller_than_the_full_inventory():
    payload = build_payload(DOCUMENT, format="text")
    text = payload["text"]
    full_inventory_chars = len(compact_json(DOCUMENT))

    assert payload["format"] == "text"
    assert payload["requires_editor"] is True
    assert "domains" not in payload, "the text form replaces the structured domain map"
    # The issue's target is under ~4k tokens for the whole surface; 16k characters is the
    # conservative 4-chars-per-token bound, and the ratio keeps the assertion falsifiable.
    assert len(text) <= 16_000
    assert len(text) <= full_inventory_chars * 0.08


def test_text_names_the_live_source_and_every_command():
    text = build_payload(DOCUMENT, format="text")["text"]

    assert "live editor" in text
    assert "every command requires the live editor" in text
    assert "core.get_operation_schema" in text
    for domain, commands in _commands(DOCUMENT).items():
        assert f"{domain}:" in text
        for command in commands:
            assert command["name"] in text


def test_text_lists_required_params_after_the_command_name():
    text = build_payload(DOCUMENT, format="text")["text"]

    assert "\ncreate name path\n" in text
    # Adjacent commands with the same required params share a line.
    assert "\nopen_asset|close_asset|reload_asset asset_path\n" in text
    assert "\nlist_dirty_packages\n" in text
    assert "  create name path" not in text


def test_full_command_map_has_no_pages_and_points_to_the_wiki():
    payload = build_payload(DOCUMENT, format="text")
    assert "notes" not in payload and "pages" not in payload
    assert (
        '# how to do a task: core.capabilities (wiki index), then {page: "<name>"}'
        in payload["text"]
    )
    assert "notes" not in build_payload(DOCUMENT)


@pytest.mark.parametrize("domain", ["core", "editor", "umg", "data", "reflect"])
def test_domain_scope_names_its_wiki_pages_without_repeating_them(domain):
    payload = build_payload(DOCUMENT, domain=domain)

    assert payload["pages"] == wiki.pages_for_domain(domain)
    assert payload["pages"]
    assert "notes" not in payload


def test_domain_pages_are_named_without_an_editor():
    payload = build_payload(
        fallback_document(), domain="blueprint", source="fallback", editor_available=False
    )
    assert "spec-blueprint_compose" in payload["pages"]


def test_domain_text_names_the_pages_and_how_to_open_one():
    payload = build_payload(DOCUMENT, domain="blueprint", format="text")

    assert "pages" not in payload
    assert '# wiki pages (core.capabilities {page: "<name>"}): ' in payload["text"]
    assert "spec-blueprint_compose" in payload["text"]
    assert "# notes" not in payload["text"]


def _document_with_anim() -> dict:
    anim = json.loads(
        (FIXTURES_DIR / "capabilities_anim_live.json").read_text(encoding="utf-8")
    )
    return {
        "plugin_version": DOCUMENT.get("plugin_version"),
        "domains": {**DOCUMENT["domains"], "anim": anim["domains"]["anim"]},
    }


def test_combined_fixture_and_anim_text_index_stays_within_budget():
    document = _document_with_anim()
    payload = build_payload(document, format="text")
    text = payload["text"]

    assert payload["command_count"] == 514
    # The whole live inventory, so it grows with every domain; 17k since the `ai` domain (#450).
    assert len(text) <= 17_000
    assert len(text) <= len(compact_json(document)) * 0.08


def test_domain_scoped_live_like_payloads_fit_the_response_budget():
    document = _document_with_anim()
    for domain in ("blueprint", "data", "reflect", "editor", "anim"):
        json_payload = build_payload(document, domain=domain)
        text_payload = build_payload(document, domain=domain, format="text")
        assert len(compact_json(json_payload)) <= MAX_RESPONSE_CHARS, domain
        assert len(compact_json(text_payload)) <= MAX_RESPONSE_CHARS, domain


def test_anim_domain_notes_follow_complete_live_families():
    document = _document_with_anim()
    payload = build_payload(document, domain="anim")
    assert payload["pages"] == ["animation"]
    notes = payload["notes"]["anim_cmd"]
    for command in (
        "add_named_notify", "set_curve_keys", "add_montage_section",
        "set_socket_transform", "add_notify", "update_notify_state",
        "rebind_function", "sample_runtime_pose", "get_sequence_info",
    ):
        assert command in notes
    assert "Callable commands:" in notes
    assert "save defaults to false" in notes

    partial = {
        "domains": {
            "anim": {
                "commands": [
                    command
                    for command in document["domains"]["anim"]["commands"]
                    if command["name"] != "remove_curve"
                ]
            }
        }
    }
    partial_notes = build_payload(partial, domain="anim")["notes"]["anim_cmd"]
    for command in ("add_curve", "set_curve_keys", "remove_curve"):
        assert command not in partial_notes
    assert "add_named_notify" in partial_notes


def test_domain_scopes_both_formats():
    scoped_json = build_payload(DOCUMENT, domain="blueprint")
    scoped_text = build_payload(DOCUMENT, domain="blueprint", format="text")

    assert scoped_json["domain"] == "blueprint"
    assert list(scoped_json["domains"]) == ["blueprint"]
    assert scoped_json["domain_count"] == 1
    assert scoped_json["command_count"] == len(DOCUMENT["domains"]["blueprint"]["commands"])
    assert "spec-blueprint_compose" in scoped_json["pages"]
    assert "blueprint:" in scoped_text["text"]
    assert "# wiki pages" in scoped_text["text"]
    assert "material:" not in scoped_text["text"]


# --- source ladder -----------------------------------------------------------------------


def test_live_document_wins_and_reports_live_editor():
    document, source, editor_available = load_capability_document(_live_connection())

    assert document is DOCUMENT
    assert source == "live_editor"
    assert editor_available is True


def test_editor_down_uses_the_saved_cache(monkeypatch):
    monkeypatch.setattr(
        "cortex_mcp.capability_index.load_capabilities_cache", lambda: DOCUMENT
    )
    monkeypatch.setattr(wiki, "plugin_version", lambda: DOCUMENT["plugin_version"])

    document, source, editor_available = load_capability_document(_editor_down_connection())

    assert document is DOCUMENT
    assert source == "cache"
    assert editor_available is False


@pytest.mark.parametrize(
    ("cached_version", "installed_version", "expected_source"),
    [
        ("0.4.2", "0.4.2", "cache"),
        # Written by an Editor that ran before the plugin was updated: its commands are old.
        ("0.4.1", "0.4.2", "fallback"),
        ("0.4.1", None, "cache"),
    ],
)
def test_editor_down_skips_a_cache_from_another_plugin_version(
    monkeypatch, cached_version, installed_version, expected_source
):
    cached = {**DOCUMENT, "plugin_version": cached_version}
    monkeypatch.setattr("cortex_mcp.capability_index.load_capabilities_cache", lambda: cached)
    monkeypatch.setattr(wiki, "plugin_version", lambda: installed_version)

    _, source, _ = load_capability_document(_editor_down_connection())

    assert source == expected_source


def test_editor_down_without_a_cache_uses_the_generated_fallback(monkeypatch):
    monkeypatch.setattr("cortex_mcp.capability_index.load_capabilities_cache", lambda: None)

    document, source, editor_available = load_capability_document(_editor_down_connection())

    assert source == "fallback"
    assert editor_available is False
    assert set(document["domains"]) == set(FALLBACK_COMMANDS)
    assert document["plugin_version"] is None
    assert document["domains"]["core"]["commands"][0]["name"] == FALLBACK_COMMANDS["core"][0]["name"]


# --- router command ----------------------------------------------------------------------


def test_router_without_params_returns_the_wiki_index_as_plain_text():
    connection = _live_connection()
    router = make_router("core", connection, "core docs")

    text = router("capabilities", {})

    assert text == wiki.render_page("index")
    assert text.startswith("Cortex wiki, plugin ")
    connection.send_command_cached.assert_not_called()


def test_router_returns_a_named_page_without_an_editor():
    connection = _editor_down_connection()
    router = make_router("core", connection, "core docs")

    assert router("capabilities", {"page": "playtest"}) == wiki.render_page("playtest")
    connection.send_command_cached.assert_not_called()


def test_router_refuses_an_unknown_page_with_the_page_names():
    router = make_router("core", _live_connection(), "core docs")

    payload = _resolve(router("capabilities", {"page": "missing"}))

    assert payload["_error"] == "INVALID_FIELD"
    assert "playtest" in payload["_message"] and "commands" in payload["_message"]


@pytest.mark.parametrize("page", ["", 7, ["index"]])
def test_router_refuses_a_non_page_selector(page):
    router = make_router("core", _live_connection(), "core docs")

    assert _resolve(router("capabilities", {"page": page}))["_error"] == "INVALID_FIELD"


@pytest.mark.parametrize(
    "params",
    [
        {"page": "playtest", "domain": "umg"},
        {"page": "playtest", "format": "text"},
        {"format": "text"},
    ],
)
def test_router_refuses_selectors_that_would_be_ignored(params):
    router = make_router("core", _live_connection(), "core docs")

    assert _resolve(router("capabilities", params))["_error"] == "INVALID_FIELD"


def test_router_commands_page_returns_the_live_map_without_forwarding_python_selectors():
    connection = _live_connection()
    router = make_router("core", connection, "core docs")

    payload = _resolve(router("capabilities", {"page": "commands"}))

    assert payload["source"] == "live_editor"
    assert payload["command_count"] == sum(len(c) for c in _commands(DOCUMENT).values())
    call = connection.send_command_cached.call_args
    assert call.args == ("get_capabilities", {})
    assert call.kwargs["ttl"] == 300


def test_router_text_format_returns_the_text_map():
    router = make_router("core", _live_connection(), "core docs")

    payload = _resolve(router("capabilities", {"page": "commands", "format": "text"}))

    assert payload["format"] == "text"
    assert "live editor" in payload["text"]
    assert "create name path" in payload["text"]


def test_router_domain_scopes_the_index():
    router = make_router("core", _live_connection(), "core docs")

    payload = _resolve(router("capabilities", {"domain": "material"}))

    assert payload["domain"] == "material"
    assert list(payload["domains"]) == ["material"]
    assert "spec-material_compose" in payload["pages"]


def test_router_refuses_an_unknown_domain_with_the_available_domains():
    router = make_router("core", _live_connection(), "core docs")

    payload = _resolve(router("capabilities", {"domain": "missing"}))

    assert payload["_error"] == "INVALID_FIELD"
    assert "blueprint" in payload["_message"] and "sequencer" in payload["_message"]


@pytest.mark.parametrize("domain", ["", 7, ["core"]])
def test_router_refuses_a_non_domain_selector(domain):
    router = make_router("core", _live_connection(), "core docs")

    payload = _resolve(router("capabilities", {"domain": domain}))

    assert payload["_error"] == "INVALID_FIELD"


def test_router_refuses_an_invalid_format():
    router = make_router("core", _live_connection(), "core docs")

    payload = _resolve(router("capabilities", {"page": "commands", "format": "yaml"}))

    assert payload["_error"] == "INVALID_FIELD"
    assert "format" in payload["_message"]


def test_router_refuses_an_undeclared_parameter():
    router = make_router("core", _live_connection(), "core docs")

    payload = _resolve(router("capabilities", {"detail": "names"}))

    assert payload["_error"] == "INVALID_FIELD"
    assert "detail" in payload["_message"]


def test_router_ignores_router_owned_underscore_parameters():
    router = make_router("core", _live_connection(), "core docs")

    assert router("capabilities", {"_telemetry_parallel": True}) == wiki.render_page("index")


def test_router_marks_the_index_unavailable_when_the_editor_is_down(monkeypatch):
    monkeypatch.setattr(
        "cortex_mcp.capability_index.load_capabilities_cache", lambda: DOCUMENT
    )
    monkeypatch.setattr(wiki, "plugin_version", lambda: DOCUMENT["plugin_version"])
    router = make_router("core", _editor_down_connection(), "core docs")

    payload = _resolve(router("capabilities", {"page": "commands", "format": "text"}))

    assert payload["source"] == "cache"
    assert payload["editor_available"] is False
    assert payload["requires_editor"] is True
    assert "editor unavailable" in payload["text"]
    assert "create name path" in payload["text"]


# --- resource ----------------------------------------------------------------------------


class _ResourceMCP:
    def __init__(self) -> None:
        self.resources: dict[str, dict] = {}

    def resource(self, uri, **kwargs):
        def decorator(fn):
            self.resources[uri] = {"fn": fn, "options": kwargs}
            return fn

        return decorator


def test_resource_is_the_wiki_index():
    from cortex_mcp.tools.standalone.capabilities import register_capability_resource

    mcp = _ResourceMCP()
    register_capability_resource(mcp)

    entry = mcp.resources["cortex://capabilities"]
    assert entry["options"]["mime_type"] == "text/plain"
    assert "wiki" in entry["options"]["description"]
    assert entry["fn"]() == wiki.render_page("index")
