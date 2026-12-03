# Issue 322 design: MCP stale-socket cleanup and fallback port rediscovery

**Request:** [UnrealCortex#322](https://github.com/etelyatn/UnrealCortex/issues/322). When the Unreal Editor exits (`kill -TERM`) and restarts within seconds, the new Editor binds fallback port `8743` (`Saved/CortexPort-<pid>.txt`) while the MCP client socket sits in `CLOSE_WAIT` (leaving server `127.0.0.1:8742` in `FIN_WAIT_2`). Subsequent MCP tool calls stayed on `8742` and failed until the next restart.

## Root causes

1. **Idle `CLOSE_WAIT` socket lingers:** `UEConnection` only reads `self._socket` inside `_read_response_line()` during a command. While idle between MCP tool calls, peer `FIN` is never consumed, leaving the fd in `CLOSE_WAIT` indefinitely (observed >30 s).
2. **Silent permanent pinning after `editor_restart`:** `do_restart_editor` called `connection.retarget(new_port, new_pid, expected_project)`, which unconditionally set `self._explicit_port = True`, permanently disabling `_discover_port()` for the rest of the MCP session.
3. **No pre-connect liveness/rediscovery on `connect()`:** `connect()` returned immediately when `self._socket` was non-`None` (even in `CLOSE_WAIT`) and never refreshed the discovered port before connecting, so `send_command_once` (which does not retry) sent into a dead socket or stayed on `8742`.

## Decisions

### Keep `bInReuseAddress = false` in `CortexTcpServer`

`FTcpListener` in `Source/CortexCore/Private/CortexTcpServer.cpp` stays unchanged (`bInReuseAddress = false`). On macOS (`SocketSubsystemMac.h`) and Linux (`SocketsBSD.cpp`), UE's `SetReuseAddr(true)` also sets `SO_REUSEPORT`, and on Windows `SO_REUSEADDR` allows two live editors to bind the same port simultaneously. Preserving multi-editor isolation requires leaving `bInReuseAddress = false` and relying on auto-increment (`8742..8841`) plus MCP port-file following.

### Prompt drop detection in `UEConnection`

- `_is_socket_closed(sock)` checks real OS sockets (`_REAL_SOCKET_TYPE` captured at import time) with non-blocking `select` + `recv(1, MSG_PEEK)` for peer EOF (`b""`) or socket errors.
- `_start_drop_watcher()` spawns a per-socket daemon thread polling every `_DROP_WATCH_INTERVAL` (`0.25s`) under non-blocking `_socket_lock` acquisition. When peer EOF is observed on the idle socket, it marks `_needs_rediscovery = True`, calls `disconnect()`, and clears `_cache`. Each watcher owns its own `threading.Event` stop signal and verifies `self._socket is watched_sock` to avoid cross-reconnect races.

### Scoped rediscovery (`_needs_rediscovery`) and pin separation

- Rediscovery in `connect()` runs only when `self.port == 0` or `self._needs_rediscovery` is `True` — never after a `UECommandTimeoutError`, `UECommandDesyncError`, or a verified `retarget()`.
- `_needs_rediscovery` is set when a drop is detected by the watcher, by `connect()`'s stale-socket check, or by a `ConnectionError` in `send_command` / `send_command_once`.
- `_refresh_discovered_target()` leaves the existing `port`, `_pid`, and `_project_path` intact if `_discover_port()` returns `None` (for example, when `CORTEX_EDITOR_PID` points to a pre-restart PID).
- `retarget(..., pin=True)` keeps `switch_editor` (`pin=True`) and `CORTEX_PORT` pinned (`_explicit_port = True`), while `do_restart_editor` (`editor_restart`) passes `pin=False` so an auto-discovered session continues following port files across later external restarts.

## Non-goals

- No C++ socket option changes (`SO_REUSEADDR` / `SO_REUSEPORT`).
- On macOS/Linux, `TIME_WAIT` on the Editor's closed socket can still cause a rapid relaunch to bind `8743`; following the newest port file handles this directly.
