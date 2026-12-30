"""The LLM wiki in docs/wiki: loading, and the checks that keep it truthful (issue #528)."""

from __future__ import annotations

import json
import sys
from pathlib import Path

import pytest

from cortex_mcp import wiki

MCP_DIR = Path(__file__).resolve().parents[1]
PLUGIN_DIR = MCP_DIR.parent
WIKI_DIR = PLUGIN_DIR / "docs" / "wiki"
sys.path.insert(0, str(MCP_DIR / "scripts"))

import check_wiki  # noqa: E402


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


def test_error_fixes_come_from_the_error_table():
    fixes = wiki.error_fixes()

    assert fixes["UNSAVED_CHANGES"] == ("Save, or `force: true` to discard", "saving")
    assert fixes["INVALID_FIELD"] == ("`core.get_operation_schema`", "")
    assert {page for _, page in fixes.values() if page} <= set(wiki.page_names())


def test_the_wiki_folder_holds_only_pages():
    assert [path.name for path in WIKI_DIR.iterdir() if path.suffix != ".md"] == []


# --- the checks of scripts/check_wiki.py ---------------------------------------------------


@pytest.mark.parametrize("check", check_wiki.CHECKS, ids=lambda check: check.__name__)
def test_the_wiki_passes(check):
    assert check(check_wiki.load_pages()) == []


def _task_page(body: str) -> str:
    return f"# Title\n\n## Use it for\nA goal.\n\n{body}"


@pytest.mark.parametrize(
    "check, pages, expected",
    [
        ("check_commands", {"a": 'core_cmd(command="nope")'}, "core.nope"),
        ("check_parameters", {"a": 'ai_cmd(command="get_tree", params={})'}, "omits asset_path"),
        ("check_parameters", {"a": 'ai_cmd(command="get_tree")'}, "omits asset_path"),
        ("check_errors", {"errors": "| `NO_SUCH_CODE` | c | w | |"}, "NO_SUCH_CODE"),
        ("check_domains", {"a": ""}, "a: no domains line"),
        ("check_spec_pages", {}, "spec-level_compose"),
        ("check_saves", {"saving": ""}, "sequencer.create saves by default"),
        ("check_saves", {"saving": ""}, "level_compose saves by default"),
        ("check_parameters", {"a": 'qa_cmd(command="wait_for", params={"nope": 1})'}, "no parameter nope"),
        ("check_tool_arguments", {"a": 'impact_analysis(nope="x")'}, "no argument nope"),
        ("check_links", {"index": "[b](b.md)"}, "b.md does not exist"),
        ("check_links", {"index": "[b](../plans/b.md)"}, "only link to pages"),
        ("check_links", {"index": "[b](https://example.com)"}, "only link to pages"),
        ("check_links", {"index": "", "a": ""}, "a: not reachable from index"),
        ("check_layout", {"a": "# Title\n\n## Traps\n- x"}, "first section"),
        ("check_layout", {"a": _task_page("## S\n" * 7)}, "sections"),
        ("check_layout", {"a": _task_page("## Traps\n" + "- x\n" * 13)}, "bullets"),
        (
            "check_repeats",
            {"a": "- The same long fact about saving an asset.", "b": "- The same long fact about saving an asset."},
            "also in a",
        ),
        ("check_size", {"a": "x" * 4_501}, "4500"),
        ("check_history", {"a": "Fixed by #500."}, "#500"),
        ("check_history", {"a": "Previously this saved."}, "Previously"),
        ("check_history", {"a": "Since 0.4.145."}, "0.4.145"),
        ("check_private", {"a": "Open C:/Projects/Game."}, "a: names a machine or project"),
    ],
)
def test_a_check_catches(check, pages, expected):
    problems = getattr(check_wiki, check)(pages)

    assert any(expected in problem for problem in problems), problems


def test_pages_within_budget_have_no_total_limit():
    pages = {f"p{n}": "x" * 4_000 for n in range(30)}

    assert check_wiki.check_size(pages) == []


def test_an_unknown_domain_is_reported(monkeypatch):
    monkeypatch.setattr(wiki, "page_domains", lambda name: ("nope",))

    assert check_wiki.check_domains({"index": ""}) == ["index: unknown domain nope"]


def test_repeats_ignore_code_and_the_copied_tool_specs():
    line = "material_cmd(command=\"list_parameters\", params={\"asset_path\": \"/Game/M\"})"
    code = f"```\n{line}\n```"
    spec = "A long line that two tool descriptions happen to share."

    assert check_wiki.check_repeats({"a": code, "b": code, "spec-a": spec, "spec-b": spec}) == []


def test_the_script_reports_size_and_growth(capsys):
    assert check_wiki.main([]) == 0

    out = capsys.readouterr().out
    assert "index" in out
    assert "total" in out


def test_plugin_docs_hold_only_the_wiki():
    """The plugin ships to consumers: plans and reports belong to the development project."""
    docs = PLUGIN_DIR / "docs"
    extra = sorted(
        path.relative_to(docs).as_posix()
        for path in docs.rglob("*")
        if path.is_file() and WIKI_DIR not in path.parents and path != docs / "wiki-rules.md"
    )
    assert extra == []


def test_plugin_holds_no_plan_documents():
    skipped = {".venv", "Binaries", "Intermediate"}
    plans = []
    for path in PLUGIN_DIR.rglob("*.md"):
        relative = path.relative_to(PLUGIN_DIR)
        if skipped.intersection(relative.parts):
            continue
        if "plans" in relative.parts or path.stem.endswith(("-design", "-impl")):
            plans.append(relative.as_posix())
    assert plans == []
