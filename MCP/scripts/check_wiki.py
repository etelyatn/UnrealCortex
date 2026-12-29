"""Validate the agent wiki in docs/wiki; exit 1 and list the problems when it is inconsistent.

    uv run python scripts/check_wiki.py [--base origin/main]

``--base`` adds how much each page grew or shrank since that revision. The writing rules are in
docs/wiki-rules.md; tests/test_wiki.py runs the same checks on pull requests.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import re
import subprocess
import sys
from pathlib import Path

MCP_DIR = Path(__file__).resolve().parents[1]
PLUGIN_DIR = MCP_DIR.parent
sys.path.insert(0, str(MCP_DIR / "src"))

from cortex_mcp import wiki  # noqa: E402

# Budgets in characters, about 3.5 per token. Raising one needs the maintainer's approval.
INDEX_LIMIT = 5_250
PAGE_LIMIT = 4_500
TOTAL_LIMIT = 60_000
MAX_SECTIONS = 7
MAX_BULLETS = 12
# Shorter lines repeat by chance; longer ones are the same fact written twice.
REPEAT_LENGTH = 40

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

Pages = dict[str, str]


def load_pages() -> Pages:
    return {name: wiki.page_body(name) for name in wiki.page_names()}


# --- commands, parameters and tool arguments ------------------------------------------------


def known_commands() -> dict[str, dict[str, set[str] | None]]:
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
        document = json.loads((MCP_DIR / "tests" / "fixtures" / fixture).read_text(encoding="utf-8"))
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
    domains["editor"]["capture_screenshot"] |= {"frames", "interval_ms", "compare_to", "tolerance"}
    return domains


def required_parameters() -> dict[tuple[str, str], set[str]]:
    from cortex_mcp._fallback_generated import FALLBACK_COMMANDS

    return {
        (domain, command["name"]): {p["name"] for p in command.get("params") or [] if p.get("required")}
        for domain, commands in FALLBACK_COMMANDS.items()
        for command in commands
    }


def _without_link_targets(body: str) -> str:
    return re.sub(r"\]\([^)\s]*\)", "]", body)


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


def _enclosed(text: str, start: int, opening: str, closing: str) -> str:
    """The text inside the block that opens at ``start``; quoted brackets do not count."""
    depth, quote = 0, ""
    for position in range(start, len(text)):
        char = text[position]
        if quote:
            quote = "" if char == quote else quote
        elif char == '"':
            quote = char
        else:
            depth += char == opening
            depth -= char == closing
            if depth == 0:
                return text[start + 1:position]
    return text[start + 1:]


def _keys(text: str, start: int) -> dict[str, str]:
    """``{key: value text}`` of the brace block at ``start``; a bare word is a key without a value."""
    result = {}
    for part in _split_top_level(_enclosed(text, start, "{", "}")):
        key, _, value = part.partition(":")
        result[key.strip().strip("\"'")] = value.strip()
    return result


def _calls(text: str):
    """Every ``(domain, command, params or None)`` a page shows."""
    for match in re.finditer(r'\b([a-z_]+)_cmd\(command="(\w+)"(,\s*params=)?', text):
        params = _keys(text, text.index("{", match.end())) if match.group(3) else None
        yield match.group(1), match.group(2), params
    for match in re.finditer(r'"command":\s*"([a-z_]+)\.(\w+)"(,\s*"params":\s*)?', text):
        params = _keys(text, text.index("{", match.end())) if match.group(3) else None
        yield match.group(1), match.group(2), params
    for match in re.finditer(r'"wait":\s*(?=\{)', text):
        yield "qa", "wait_for", _keys(text, match.end())


def _dotted(domains) -> str:
    """Matches ``domain.command`` in prose."""
    return r"(?<![\w.\]$/])(" + "|".join(sorted(domains)) + r")\.([a-z][a-z0-9_]*)"


def check_commands(pages: Pages) -> list[str]:
    known = known_commands()
    problems = []
    for name, body in pages.items():
        text = _without_link_targets(body)
        found = {(m.group(1), m.group(2)) for m in re.finditer(_dotted(known) + r"\b", text)}
        found |= {(domain, command) for domain, command, _ in _calls(text)}
        problems += [
            f"{name}: {domain}.{command} is not a command"
            for domain, command in sorted(found)
            if command not in known.get(domain, {})
        ]
    return problems


def check_parameters(pages: Pages) -> list[str]:
    known = known_commands()
    required = required_parameters()
    problems = []
    for name, body in pages.items():
        text = _without_link_targets(body)
        calls = list(_calls(text))
        # A call shown with its tool is copied as it is, so it carries every required parameter.
        for domain, command, params in calls:
            missing = required.get((domain, command), set()) - set(params or {})
            problems += [f"{name}: {domain}.{command} example omits {key}" for key in sorted(missing)]
        calls += [
            (m.group(1), m.group(2), _keys(text, m.end()))
            for m in re.finditer(_dotted(known) + r"\s*(?=\{)", text)
        ]
        for domain, command, params in calls:
            allowed = known.get(domain, {}).get(command)
            if params is None or allowed is None:
                continue
            problems += [
                f"{name}: {domain}.{command} has no parameter {key}" for key in sorted(set(params) - allowed)
            ]
    return problems


def check_tool_arguments(pages: Pages) -> list[str]:
    """Examples such as ``impact_analysis(symbol=...)`` name arguments the tool declares."""
    import cortex_mcp.server as server

    schemas = {tool.name: tool.inputSchema for tool in asyncio.run(server.mcp.list_tools())}
    problems = []
    for name, body in pages.items():
        for match in re.finditer(r"\b([a-z_]+)\((?=\s*[a-z_]+=)", body):
            tool = match.group(1)
            if tool not in schemas or tool.endswith("_cmd"):
                continue
            used = {
                part.split("=", 1)[0].strip()
                for part in _split_top_level(_enclosed(body, match.end() - 1, "(", ")"))
                if re.match(r"\s*[a-z_]+\s*=", part)
            }
            declared = set(schemas[tool]["properties"])
            required = set(schemas[tool].get("required", []))
            problems += [f"{name}: {tool} has no argument {key}" for key in sorted(used - declared)]
            problems += [f"{name}: {tool} example omits {key}" for key in sorted(required - used)]
    return problems


def check_errors(pages: Pages) -> list[str]:
    """Every code in the errors table is one the plugin raises."""
    types = (PLUGIN_DIR / "Source" / "CortexCore" / "Public" / "CortexTypes.h").read_text(encoding="utf-8")
    raised = set(re.findall(r'TEXT\("([A-Z_]+)"\)', types))
    for source in (MCP_DIR / "src").rglob("*.py"):
        raised |= set(re.findall(r'"([A-Z]+(?:_[A-Z]+)+)"', source.read_text(encoding="utf-8")))
    listed = re.findall(r"^\| `([A-Z_]+)` \|", pages.get("errors", ""), re.MULTILINE)
    return [f"errors: {code} is not raised by the plugin" for code in listed if code not in raised]


def saves_by_default() -> list[str]:
    """Commands and tools that write to disk when ``save`` is left out."""
    import cortex_mcp.server as server

    found = []
    for fixture in ("capabilities_cache_full.json", "capabilities_anim_live.json"):
        document = json.loads((MCP_DIR / "tests" / "fixtures" / fixture).read_text(encoding="utf-8"))
        found += [
            f"{domain}.{command['name']}"
            for domain, body in document["domains"].items()
            for command in body.get("commands") or []
            for param in command.get("params") or []
            if param["name"] == "save" and re.search(r"default:? true", param.get("description", ""))
        ]
    found += [
        tool.name
        for tool in asyncio.run(server.mcp.list_tools())
        if tool.inputSchema["properties"].get("save", {}).get("default") is True
    ]
    return sorted(set(found))


def check_saves(pages: Pages) -> list[str]:
    """The saving page names everything that saves without being asked."""
    text = pages.get("saving")
    if text is None:
        return []
    return [f"saving: {name} saves by default and is not named" for name in saves_by_default() if f"`{name}`" not in text]


# --- structure ------------------------------------------------------------------------------


def check_links(pages: Pages) -> list[str]:
    problems, links = [], {}
    for name, body in pages.items():
        links[name] = set()
        for target in re.findall(r"\]\(([^)\s]*)\)", body):
            page = re.fullmatch(r"([A-Za-z0-9_-]+)\.md", target)
            if not page:
                problems.append(f"{name}: {target}: only link to pages, as [name](name.md)")
            elif page.group(1) not in pages:
                problems.append(f"{name}: {target} does not exist")
            else:
                links[name].add(page.group(1))
    if "index" in pages:
        seen, queue = {"index"}, ["index"]
        while queue:
            for target in links[queue.pop()] - seen:
                seen.add(target)
                queue.append(target)
        problems += [f"{name}: not reachable from index" for name in sorted(set(pages) - seen)]
    return problems


def check_layout(pages: Pages) -> list[str]:
    """Task pages start with "Use it for" and cannot keep collecting sections and bullets."""
    problems = []
    for name, body in pages.items():
        if name.startswith("spec-"):
            continue
        sections = re.split(r"^## (.+)$", body, flags=re.MULTILINE)
        titles = [title.strip() for title in sections[1::2]]
        if name != "index" and titles[:1] != ["Use it for"]:
            problems.append(f"{name}: the first section must be Use it for")
        if len(titles) > MAX_SECTIONS:
            problems.append(f"{name}: {len(titles)} sections, at most {MAX_SECTIONS}")
        for title, text in zip(titles, sections[2::2]):
            bullets = len(re.findall(r"^- ", text, re.MULTILINE))
            if bullets > MAX_BULLETS:
                problems.append(f"{name}: {title} has {bullets} bullets, at most {MAX_BULLETS}")
    return problems


def check_domains(pages: Pages) -> list[str]:
    known = set(known_commands())
    problems = []
    for name in pages:
        domains = wiki.page_domains(name) if name in wiki.page_names() else ()
        if not domains and name not in ("index", "errors"):
            problems.append(f"{name}: no domains line")
        problems += [f"{name}: unknown domain {domain}" for domain in domains if domain not in known]
    return problems


def check_spec_pages(pages: Pages) -> list[str]:
    from cortex_mcp.capabilities import TOOL_DOMAINS

    problems = []
    for tool in COMPOSITES:
        page = f"spec-{tool}"
        if page not in pages or TOOL_DOMAINS[tool] not in wiki.page_domains(page):
            problems.append(f"{page}: missing, or not listed under domain {TOOL_DOMAINS[tool]}")
    return problems


# --- keeping it small and current -----------------------------------------------------------


def check_repeats(pages: Pages) -> list[str]:
    """One fact, one place. Code blocks and the copied tool specs are left out."""
    problems, seen = [], {}
    for name, body in pages.items():
        if name.startswith("spec-"):
            continue
        prose = re.sub(r"^```.*?^```", "", body, flags=re.MULTILINE | re.DOTALL)
        for line in prose.splitlines():
            line = line.strip()
            if len(line) < REPEAT_LENGTH or line.startswith("#"):
                continue
            if line in seen:
                problems.append(f"{name}: repeats a line also in {seen[line]}: {line}")
            seen.setdefault(line, name)
    return problems


def check_size(pages: Pages) -> list[str]:
    problems = []
    for name, body in pages.items():
        limit = INDEX_LIMIT if name == "index" else PAGE_LIMIT
        if len(body) > limit:
            problems.append(f"{name}: {len(body)} characters, at most {limit}")
    total = sum(map(len, pages.values()))
    if total > TOTAL_LIMIT:
        problems.append(f"whole wiki: {total} characters, at most {TOTAL_LIMIT}")
    return problems


def check_history(pages: Pages) -> list[str]:
    """Pages describe the plugin as it is: no issue numbers, versions or change notes."""
    history = re.compile(
        r"(?<![\w&])#\d{2,}|\b(?:previously|as of|new in|recently|TODO|TBD|FIXME)\b|\b\d+\.\d+\.\d+\b",
        re.IGNORECASE,
    )
    return [f"{name}: history or a note to self: {m.group(0)}" for name, body in pages.items() for m in history.finditer(body)]


def check_private(pages: Pages) -> list[str]:
    private = re.compile(r"\b[A-Za-z]:[\\/]|[\\/](Users|home)[\\/]|CortexSandbox|Devspace")
    return [f"{name}: names a machine or project" for name, body in pages.items() if private.search(body)]


CHECKS = (
    check_commands,
    check_parameters,
    check_tool_arguments,
    check_errors,
    check_saves,
    check_links,
    check_layout,
    check_domains,
    check_spec_pages,
    check_repeats,
    check_size,
    check_history,
    check_private,
)


# --- command line ---------------------------------------------------------------------------


def _size_at(revision: str, name: str) -> int:
    """Characters of a page at a revision, 0 when it did not exist."""
    shown = subprocess.run(
        ["git", "-C", str(PLUGIN_DIR), "show", f"{revision}:docs/wiki/{name}.md"],
        capture_output=True,
        encoding="utf-8",
    )
    if shown.returncode != 0:
        return 0
    return len(re.sub(r"\A---\n.*?\n---\n+", "", shown.stdout, flags=re.DOTALL))


def report(pages: Pages, base: str | None = None) -> str:
    lines = [f"{'page':32}{'chars':>7}{'limit':>7}" + ("  change" if base else "")]
    total = change = 0
    for name, body in pages.items():
        size = len(body)
        total += size
        line = f"{name:32}{size:>7}{INDEX_LIMIT if name == 'index' else PAGE_LIMIT:>7}"
        if base:
            delta = size - _size_at(base, name)
            change += delta
            line += f"{delta:>+8}" if delta else ""
        lines.append(line)
    lines.append(f"{'total':32}{total:>7}{TOTAL_LIMIT:>7}" + (f"{change:>+8}" if base else ""))
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Validate the agent wiki.")
    parser.add_argument("--base", help="git revision to compare page sizes with, e.g. origin/main")
    args = parser.parse_args(argv)

    pages = load_pages()
    print(report(pages, args.base))
    problems = [problem for check in CHECKS for problem in check(pages)]
    for problem in problems:
        print(f"PROBLEM {problem}")
    print(f"{len(problems)} problem(s)" if problems else "OK: the wiki is consistent")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
