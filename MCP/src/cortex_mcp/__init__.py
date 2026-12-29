"""The Cortex MCP server, and the client for scripting Cortex commands (``connect``)."""

from .client import CortexClient, connect
from .tcp_client import UECommandError, UECommandNotDispatchedError, UECommandTimeoutError

__all__ = [
    "CortexClient",
    "UECommandError",
    "UECommandNotDispatchedError",
    "UECommandTimeoutError",
    "connect",
]
