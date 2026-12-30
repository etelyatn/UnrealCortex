"""Compact command index projected from the authoritative capabilities document.

The command map answers "what is possible here, and which inputs must I have ready" in one
bounded read. How to do a task is in the wiki pages (``wiki.py``). It is not a schema: optional parameters and descriptions stay in the live operation schema
(``core.get_operation_schema``), and every entry is projected from the same ``get_capabilities``
document that the schema is built from, so the two cannot disagree about required parameters.

When no editor is connected, the Saved capabilities cache and then the generated fallback metadata
keep the map readable, and the payload reports which source produced it.
"""

from __future__ import annotations

from itertools import groupby
from typing import Any

from . import wiki
from ._fallback_generated import FALLBACK_COMMANDS
from .capabilities import anim_notes, load_capabilities_cache

INDEX_FORMATS = ("json", "text")
INDEX_PARAMS = frozenset({"page", "domain", "format"})
# The page name that returns the command map instead of a wiki page.
COMMANDS_PAGE = "commands"
LIVE_READ_TTL = 300.0


def fallback_document() -> dict:
    """The generated editor-free metadata in the live capabilities document shape."""
    return {
        "plugin_version": None,
        "domains": {
            domain: {"commands": commands} for domain, commands in FALLBACK_COMMANDS.items()
        },
    }


def _from_another_version(cached: dict) -> bool:
    """True for a cache the Editor wrote before the plugin was updated; the fallback ships with it."""
    written_by, installed = cached.get("plugin_version"), wiki.plugin_version()
    return bool(written_by and installed and written_by != installed)


def load_capability_document(connection, ttl: float = LIVE_READ_TTL) -> tuple[dict, str, bool]:
    """Return ``(document, source, editor_available)`` from the live editor, Saved cache, or fallback.

    A connection failure is the only editor-down signal; a native command error from a reachable
    editor propagates to the caller instead of being misreported as an unavailable editor.
    """
    try:
        response = connection.send_command_cached("get_capabilities", {}, ttl=ttl)
    except ConnectionError:
        cached = load_capabilities_cache()
        if (
            isinstance(cached, dict)
            and isinstance(cached.get("domains"), dict)
            and cached["domains"]
            and not _from_another_version(cached)
        ):
            return cached, "cache", False
        return fallback_document(), "fallback", False

    data = response.get("data") if isinstance(response, dict) else None
    if isinstance(data, dict):
        return data, "live_editor", True
    return {"domains": {}}, "live_editor", True


def available_domains(document: Any) -> list[str]:
    """Registered domain names in a capabilities document, sorted; empty for a malformed document."""
    domains = document.get("domains") if isinstance(document, dict) else None
    return sorted(domains) if isinstance(domains, dict) else []


def project_commands(document: Any, domain: str | None = None) -> dict[str, list[dict]]:
    """Project the document to ``{domain: [{name, required}]}``; the map, never the schema."""
    domains = document.get("domains") if isinstance(document, dict) else None
    if not isinstance(domains, dict):
        return {}

    selected = [domain] if domain is not None else list(domains)
    projected: dict[str, list[dict]] = {}
    for name in selected:
        body = domains.get(name)
        commands = body.get("commands") if isinstance(body, dict) else None
        if not isinstance(commands, list):
            continue
        projected[name] = [
            {
                "name": command["name"],
                "required": [
                    param["name"]
                    for param in command.get("params") or []
                    if isinstance(param, dict) and param.get("required") is True
                ],
            }
            for command in commands
            if isinstance(command, dict) and isinstance(command.get("name"), str)
        ]
    return projected


def _command_count(projected: dict[str, list[dict]]) -> int:
    return sum(len(commands) for commands in projected.values())


def domain_notes(domain: str, document: Any) -> dict[str, str]:
    """Notes computed from the live commands; written guidance lives in the wiki pages."""
    if domain != "anim":
        return {}
    commands = project_commands(document, domain).get(domain, [])
    return {"anim_cmd": anim_notes([command["name"] for command in commands])}


def _header(source: str, editor_available: bool, plugin_version: str | None) -> str:
    if editor_available:
        suffix = f" {plugin_version}" if plugin_version else ""
        return f"# cortex capabilities — live editor{suffix}:"
    if source == "cache":
        return "# cortex capabilities — saved capabilities cache:"
    return "# cortex capabilities — built-in fallback metadata:"


def render_text(
    projected: dict[str, list[dict]],
    *,
    source: str,
    editor_available: bool,
    plugin_version: str | None,
    domain: str | None = None,
    notes: dict[str, str] | None = None,
    pages: list[str] | None = None,
) -> str:
    """The minimum-token map: command names with their required params, no descriptions.

    Adjacent commands that require the same params share one ``a|b params`` line.
    """
    lines = [_header(source, editor_available, plugin_version)]
    if not editor_available:
        lines.append("# editor unavailable: listed commands cannot run until it reconnects")
    if domain is not None:
        lines.append(f"# domain: {domain}")
    domain_count = len(projected)
    command_count = _command_count(projected)
    lines.append(
        f"# {domain_count} {'domain' if domain_count == 1 else 'domains'}, "
        f"{command_count} {'command' if command_count == 1 else 'commands'}; "
        "every command requires the live editor; required params follow each command (a|b share them)"
    )
    lines.append('# exact contracts: core.get_operation_schema {operation: "domain.command"}')
    if domain is None:
        lines.append('# how to do a task: core.capabilities (wiki index), then {page: "<name>"}')
    elif pages:
        lines.append(f'# wiki pages (core.capabilities {{page: "<name>"}}): {", ".join(pages)}')

    for name, commands in projected.items():
        lines.append(f"{name}:")
        for required, group in groupby(commands, key=lambda command: " ".join(command["required"])):
            names = [command["name"] for command in group]
            if required:
                lines.append(f"{'|'.join(names)} {required}")
            else:
                lines.extend(names)
    if notes:
        lines.append("# notes")
        for tool_name, note in notes.items():
            lines.append(f"## {tool_name}")
            lines.append(note)
    return "\n".join(lines)


def build_payload(
    document: Any,
    *,
    domain: str | None = None,
    format: str = "json",
    source: str = "live_editor",
    editor_available: bool = True,
) -> dict:
    """Build the ``core.capabilities`` payload in the requested representation."""
    projected = project_commands(document, domain)
    plugin_version = document.get("plugin_version") if isinstance(document, dict) else None
    payload = {
        "format": format,
        "source": source,
        "editor_available": editor_available,
        "requires_editor": True,
        "plugin_version": plugin_version,
        "domain_count": len(projected),
        "command_count": _command_count(projected),
    }
    notes = domain_notes(domain, document) if domain is not None else {}
    pages = wiki.pages_for_domain(domain) if domain is not None else []
    if domain is not None:
        payload["domain"] = domain
    if format == "text":
        payload["text"] = render_text(
            projected,
            source=source,
            editor_available=editor_available,
            plugin_version=plugin_version,
            domain=domain,
            notes=notes,
            pages=pages,
        )
    else:
        payload["domains"] = {
            name: {"commands": commands} for name, commands in projected.items()
        }
        if domain is not None:
            payload["pages"] = pages
        if notes:
            payload["notes"] = notes
    return payload
