"""The LLM wiki in ``docs/wiki``: the only reader of those pages (issue #528).

Each page is one Markdown file with a short front matter block (``domains:``). The files are the
single source: there is no registry to keep in step with them. Pages are read once per process.
"""

from __future__ import annotations

import json
import re
from functools import lru_cache
from pathlib import Path

_PACKAGE_DIR = Path(__file__).resolve().parent
_PLUGIN_DIR = _PACKAGE_DIR.parents[2]

# The plugin folder when the server runs from source (the normal install); the copy the wheel
# carries otherwise.
_CANDIDATE_DIRS: tuple[Path, ...] = (_PLUGIN_DIR / "docs" / "wiki", _PACKAGE_DIR / "_wiki")

_FRONT_MATTER = re.compile(r"\A---\n(.*?)\n---\n", re.DOTALL)
_PAGE_LINK = re.compile(r"\[([^\]]+)\]\(([A-Za-z0-9_-]+)\.md\)")


@lru_cache(maxsize=None)
def _pages() -> dict[str, tuple[tuple[str, ...], str]]:
    """``{name: (domains, body)}`` from the first candidate folder that holds pages."""
    for directory in _CANDIDATE_DIRS:
        files = sorted(directory.glob("*.md")) if directory.is_dir() else []
        if not files:
            continue
        pages = {}
        for path in files:
            text = path.read_text(encoding="utf-8").replace("\r\n", "\n")
            domains: tuple[str, ...] = ()
            match = _FRONT_MATTER.match(text)
            if match:
                text = text[match.end():]
                for line in match.group(1).splitlines():
                    key, _, value = line.partition(":")
                    if key.strip() == "domains":
                        domains = tuple(part.strip() for part in value.split(",") if part.strip())
            pages[path.stem] = (domains, text.strip())
        return pages
    return {}


def reload() -> None:
    """Forget the pages read so far."""
    _pages.cache_clear()
    plugin_version.cache_clear()


def page_names() -> list[str]:
    return sorted(_pages())


def page_domains(name: str) -> tuple[str, ...]:
    return _pages()[name][0]


def page_body(name: str) -> str:
    """The page as written, without front matter."""
    return _pages()[name][1]


def pages_for_domain(domain: str) -> list[str]:
    """Pages that cover ``domain``; the index is the default reply, not a domain page."""
    return [name for name in page_names() if name != "index" and domain in page_domains(name)]


@lru_cache(maxsize=None)
def plugin_version() -> str | None:
    """``VersionName`` of the plugin these pages ship in; None outside a plugin folder."""
    try:
        document = json.loads((_PLUGIN_DIR / "UnrealCortex.uplugin").read_text(encoding="utf-8-sig"))
    except (OSError, ValueError):
        return None
    version = document.get("VersionName") if isinstance(document, dict) else None
    return version if isinstance(version, str) else None


def render_page(name: str) -> str:
    """The page as served: version line first, links reduced to the page name."""
    body = _PAGE_LINK.sub(lambda match: match.group(2), page_body(name))
    version = plugin_version()
    header = f"Cortex wiki, plugin {version}" if version else "Cortex wiki"
    return f"{header}\n\n{body}"
