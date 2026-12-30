"""The client setup the README and the wiki tell users to paste.

A console script (``cortex-mcp``) is a file that a running server keeps locked on Windows. The next
``uv run`` after a plugin update has to replace it and fails, so no second server starts.
"""

from __future__ import annotations

import json
import os
import re
import shutil
from pathlib import Path

import anyio
import pytest
from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

MCP_DIR = Path(__file__).resolve().parents[1]
PLUGIN_DIR = MCP_DIR.parent
DOCUMENTS = ("README.md", "docs/wiki/connect.md")


def documented_launch(document: str) -> list[str]:
    """The ``args`` of the ``cortex_mcp`` server in the document's JSON config block."""
    text = (PLUGIN_DIR / document).read_text(encoding="utf-8")
    blocks = [block for block in re.findall(r"```json\n(.*?)```", text, re.DOTALL)
              if "mcpServers" in block]
    assert len(blocks) == 1, f"{document}: expected one client config block"
    server = json.loads(blocks[0])["mcpServers"]["cortex_mcp"]
    assert server["command"] == "uv"
    assert server["args"][:2] == ["run", "--directory"]
    return server["args"][3:]


def console_scripts() -> set[str]:
    text = (MCP_DIR / "pyproject.toml").read_text(encoding="utf-8")
    section = text.split("[project.scripts]", 1)[1].split("\n[", 1)[0]
    return set(re.findall(r"(?m)^([\w-]+)\s*=", section))


@pytest.mark.parametrize("document", DOCUMENTS)
def test_documented_launch_holds_no_console_script(document):
    assert not console_scripts() & set(documented_launch(document))


@pytest.mark.parametrize("document", DOCUMENTS)
def test_documented_launch_starts_the_server(document, tmp_path):
    args = ["run", "--no-sync", "--directory", str(MCP_DIR), *documented_launch(document)]
    env = dict(os.environ, CORTEX_PROJECT_DIR=str(tmp_path), UV_NO_SYNC="1")

    async def server_name() -> str:
        params = StdioServerParameters(command=shutil.which("uv") or "uv", args=args, env=env)
        with anyio.fail_after(60):
            async with stdio_client(params) as (reader, writer):
                async with ClientSession(reader, writer) as session:
                    return (await session.initialize()).serverInfo.name

    assert anyio.run(server_name) == "cortex"
