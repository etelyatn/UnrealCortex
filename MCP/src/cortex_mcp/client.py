"""Scripting client for Cortex commands: ``from cortex_mcp import connect``.

Same editor discovery and project check as the MCP server. Every command is sent once: a lost
reply raises instead of running the command a second time.
"""

from __future__ import annotations

from typing import Any

from .tcp_client import UECommandNotDispatchedError, UEConnection, response_data
from .timeouts import dispatch_timeout

# Names the MCP tools use for commands the editor registers without the ``core.`` prefix.
_BUILT_IN = {
    "core.get_status": "get_status",
    "core.get_capabilities": "get_capabilities",
    "core.batch": "batch",
    "core.batch_query": "batch",
}


class CortexClient:
    """One connection to this project's editor."""

    def __init__(self) -> None:
        self._connection = UEConnection()
        try:
            self._connection.connect()
        except ConnectionError as exc:
            raise UECommandNotDispatchedError(str(exc)) from exc

    def call(self, command: str, params: dict | None = None, timeout: float | None = None) -> Any:
        """Run ``domain.command`` and return its ``data``.

        ``timeout`` is in seconds; without it long commands get the same window as in the MCP
        server. Raises UECommandError when the editor refuses, UECommandNotDispatchedError when
        nothing was sent, and any other ConnectionError when the command may have run.
        """
        name = _BUILT_IN.get(command, command)
        params = params or {}
        if timeout is None:
            timeout = dispatch_timeout(name, params)
        return response_data(self._connection.send_command_once(name, params, timeout=timeout))

    def close(self) -> None:
        self._connection.disconnect()

    def __enter__(self) -> CortexClient:
        return self

    def __exit__(self, *exc_info: object) -> None:
        self.close()


def connect() -> CortexClient:
    """Connect to the running editor of this project."""
    return CortexClient()
