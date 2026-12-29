"""The LLM wiki in docs/wiki: loading, and the checks that keep it truthful (issue #528)."""

from __future__ import annotations

import json
import re
from pathlib import Path

import pytest

from cortex_mcp import wiki

MCP_DIR = Path(__file__).resolve().parents[1]
PLUGIN_DIR = MCP_DIR.parent
WIKI_DIR = PLUGIN_DIR / "docs" / "wiki"


# --- loader ------------------------------------------------------------------------------


def test_every_markdown_file_is_a_page():
    assert wiki.page_names() == sorted(path.stem for path in WIKI_DIR.glob("*.md"))
    assert "index" in wiki.page_names()


def test_front_matter_names_domains_and_is_not_served():
    text = wiki.render_page("playtest")

    assert wiki.page_domains("playtest") == ("editor", "qa")
    assert "domains:" not in text
    assert not text.startswith("---")


def test_served_page_states_the_plugin_version_it_ships_with():
    version = json.loads((PLUGIN_DIR / "UnrealCortex.uplugin").read_text(encoding="utf-8-sig"))[
        "VersionName"
    ]

    assert wiki.render_page("index").startswith(f"Cortex wiki, plugin {version}\n\n")


def test_served_links_are_bare_page_names():
    text = wiki.render_page("index")

    assert "(playtest.md)" not in text
    assert "| playtest |" in text


def test_pages_for_a_domain():
    assert "playtest" in wiki.pages_for_domain("qa")
    assert "index" not in wiki.pages_for_domain("core")
    assert wiki.pages_for_domain("no_such_domain") == []


def test_unknown_page_is_an_error():
    with pytest.raises(KeyError):
        wiki.render_page("../README")


def test_packaged_copy_is_used_when_the_plugin_folder_has_no_wiki(tmp_path, monkeypatch):
    packaged = tmp_path / "_wiki"
    packaged.mkdir()
    (packaged / "index.md").write_text("# Packaged\n", encoding="utf-8")
    monkeypatch.setattr(wiki, "_CANDIDATE_DIRS", (tmp_path / "missing", packaged))
    wiki.reload()
    try:
        assert wiki.page_names() == ["index"]
    finally:
        monkeypatch.undo()
        wiki.reload()


# --- checks that keep the pages truthful (issue #528) ------------------------------------

FIXTURES_DIR = MCP_DIR / "tests" / "fixtures"
# Characters at 3.5 per token: index 1,500 tokens, page 2,000 tokens.
INDEX_LIMIT = 5_250
PAGE_LIMIT = 7_000
# Commands the Python server answers itself; the editor registration does not list them.
PYTHON_CORE_COMMANDS = {
    "get_status": set(),
    "get_capabilities": {"detail", "domain"},
    "capabilities": {"page", "domain", "format"},
    "switch_editor": {"pid"},
    "schema_status": set(),
    "get_data_catalog": {"sections", "include_asset_paths", "include_row_count"},
}
COMPOSITES = (
    "blueprint_compose",
    "material_compose",
    "material_instance_compose",
    "widget_compose",
    "level_compose",
    "statetree_compose",
)


def _known_commands() -> dict[str, dict[str, set[str] | None]]:
    """``{domain: {command: parameter names}}``; None when the parameters are not listed."""
    from cortex_mcp._fallback_generated import FALLBACK_COMMANDS

    domains: dict[str, dict] = {}

    def add(domain, commands):
        target = domains.setdefault(domain, {})
        for command in commands:
            target[command["name"]] = {p["name"] for p in command.get("params") or []}

    for domain, commands in FALLBACK_COMMANDS.items():
        add(domain, commands)
    for fixture in ("capabilities_cache_full.json", "capabilities_anim_live.json"):
        document = json.loads((FIXTURES_DIR / fixture).read_text(encoding="utf-8"))
        for domain, body in document["domains"].items():
            add(domain, body.get("commands") or [])
    # CortexGen is optional and in no fixture: take its names from the handler.
    handler = PLUGIN_DIR / "Source" / "CortexGen" / "Private" / "CortexGenCommandHandler.cpp"
    for name in re.findall(r'FCortexCommandInfo\{TEXT\("(\w+)"\)', handler.read_text(encoding="utf-8")):
        domains.setdefault("gen", {})[name] = None
    domains.setdefault("core", {}).update(PYTHON_CORE_COMMANDS)
    # The MCP layer adds these to the two captures to shape the inline image.
    for command in ("capture_screenshot", "capture_editor_panel"):
        domains["editor"][command] |= {"inline", "max_width", "max_bytes"}
    return domains


def _text_without_link_targets(name: str) -> str:
    return re.sub(r"\]\([A-Za-z0-9_-]+\.md\)", "]", wiki.page_body(name))


def _split_top_level(body: str) -> list[str]:
    parts, depth, current = [], 0, ""
    for char in body:
        depth += char in "{[("
        depth -= char in "}])"
        if char == "," and depth == 0:
            parts.append(current)
            current = ""
        else:
            current += char
    return [part.strip() for part in parts + [current] if part.strip()]


def _braced(text: str, start: int) -> str:
    """The text inside the brace block that opens at ``start``."""
    depth = 0
    for position in range(start, len(text)):
        depth += text[position] == "{"
        depth -= text[position] == "}"
        if depth == 0:
            return text[start + 1:position]
    raise AssertionError(f"unclosed brace: {text[start:start + 60]!r}")


def _keys(body: str) -> dict[str, str]:
    """``{key: value text}`` of one brace block; a bare word is a key without a value."""
    result = {}
    for part in _split_top_level(body):
        key, _, value = part.partition(":")
        result[key.strip().strip("\"'")] = value.strip()
    return result


def _calls(text: str):
    """Every ``(domain, command, params or None)`` a page shows."""
    for match in re.finditer(r'\b([a-z_]+)_cmd\(command="(\w+)"(,\s*params=)?', text):
        params = _keys(_braced(text, text.index("{", match.end()))) if match.group(3) else None
        yield match.group(1), match.group(2), params
    for match in re.finditer(r'"command":\s*"([a-z_]+)\.(\w+)"(,\s*"params":\s*)?', text):
        params = _keys(_braced(text, text.index("{", match.end()))) if match.group(3) else None
        yield match.group(1), match.group(2), params
    for match in re.finditer(r'"wait":\s*(?=\{)', text):
        yield "qa", "wait_for", _keys(_braced(text, match.end()))


def test_every_command_a_page_names_exists():
    known = _known_commands()
    reference = re.compile(r"(?<![\w.\]$/])(" + "|".join(sorted(known)) + r")\.([a-z][a-z0-9_]*)\b")
    missing = []
    for name in wiki.page_names():
        body = _text_without_link_targets(name)
        found = {(m.group(1), m.group(2)) for m in reference.finditer(body)}
        found |= {(domain, command) for domain, command, _ in _calls(body)}
        for domain, command in sorted(found):
            if command not in known.get(domain, {}):
                missing.append(f"{name}: {domain}.{command}")
    assert missing == []


def test_example_parameters_exist():
    known = _known_commands()
    reference = re.compile(r"(?<![\w.\]$/])(" + "|".join(sorted(known)) + r")\.([a-z][a-z0-9_]*)\s*(?=\{)")
    wrong = []
    for name in wiki.page_names():
        body = _text_without_link_targets(name)
        calls = list(_calls(body))
        calls += [
            (m.group(1), m.group(2), _keys(_braced(body, m.end()))) for m in reference.finditer(body)
        ]
        for domain, command, params in calls:
            allowed = known.get(domain, {}).get(command)
            if params is None or allowed is None:
                continue
            for key in sorted(set(params) - allowed):
                wrong.append(f"{name}: {domain}.{command} has no parameter {key}")
    assert wrong == []


def test_links_resolve_and_every_page_is_reachable_from_the_index():
    names = set(wiki.page_names())
    links = {
        name: set(re.findall(r"\]\(([A-Za-z0-9_-]+)\.md\)", wiki.page_body(name))) for name in names
    }
    assert {target for targets in links.values() for target in targets} <= names

    seen, queue = {"index"}, ["index"]
    while queue:
        for target in links[queue.pop()]:
            if target not in seen:
                seen.add(target)
                queue.append(target)
    assert names - seen == set()


def test_pages_stay_within_their_size_limits():
    too_long = {
        name: len(wiki.render_page(name))
        for name in wiki.page_names()
        if len(wiki.render_page(name)) > (INDEX_LIMIT if name == "index" else PAGE_LIMIT)
    }
    assert too_long == {}


def test_pages_name_no_machine_or_project():
    private = re.compile(r"\b[A-Za-z]:[\\/]|[\\/](Users|home)[\\/]|CortexSandbox|Devspace")
    offending = [name for name in wiki.page_names() if private.search(wiki.page_body(name))]
    assert offending == []


def test_every_composite_has_a_spec_page():
    from cortex_mcp.capabilities import TOOL_DOMAINS

    for tool in COMPOSITES:
        assert TOOL_DOMAINS[tool] in wiki.page_domains(f"spec-{tool}")


def test_every_error_code_in_the_errors_page_is_one_the_plugin_raises():
    types = (PLUGIN_DIR / "Source" / "CortexCore" / "Public" / "CortexTypes.h").read_text(encoding="utf-8")
    raised = set(re.findall(r'TEXT\("([A-Z_]+)"\)', types))
    for source in (MCP_DIR / "src").rglob("*.py"):
        raised |= set(re.findall(r'"([A-Z]+(?:_[A-Z]+)+)"', source.read_text(encoding="utf-8")))
    listed = re.findall(r"^\| `([A-Z_]+)` \|", wiki.page_body("errors"), re.MULTILINE)

    assert listed
    assert [code for code in listed if code not in raised] == []
