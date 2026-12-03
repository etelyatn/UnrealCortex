# Issue 322 implementation plan

Design: [2026-12-03-issue322-mcp-socket-rediscovery-design.md](2026-12-03-issue322-mcp-socket-rediscovery-design.md).

## Files modified

1. `MCP/src/cortex_mcp/tcp_client.py`
   - Add `_DROP_WATCH_INTERVAL = 0.25`, `_REAL_SOCKET_TYPE = socket.socket`, and `_is_socket_closed(sock)`.
   - Add `_needs_rediscovery` flag, `_refresh_discovered_target() -> bool` (retaining current target when `_discover_port()` returns `None`), `_start_drop_watcher()`, and `_watch_idle_socket()`.
   - Check `_is_socket_closed(self._socket)` in `connect()` before returning early; run `_refresh_discovered_target()` when `self.port == 0` or `self._needs_rediscovery`.
   - Signal watcher stop in `disconnect()`; add `*, pin: bool = True` to `retarget()` and clear `_needs_rediscovery = False`.
   - Share `_refresh_discovered_target()` in `send_command()` retry loop and mark `_needs_rediscovery = True` on post-dispatch `ConnectionError` in `send_command_once()`.
2. `MCP/src/tools/editor/composites.py`
   - Pass `pin=False` to `connection.retarget(...)` at the end of `do_restart_editor()`.
3. `MCP/tests/test_tcp_client.py` & `MCP/tests/test_editor_lifecycle.py`
   - Add real loopback TCP socket tests (`_LoopbackEditorStub`) for idle `CLOSE_WAIT` cleanup, `send_command_once` following a fallback port after peer close, unpinned `retarget(..., pin=False)` preserving auto-discovery and keeping its target when `_discover_port()` returns `None` or a rival port exists, timeout disconnects not hopping editors, and explicit port pinning.
   - Update `RestartHarness._retarget` and `test_restart_full_flow_uses_running_editor_engine` for `pin=False`.
