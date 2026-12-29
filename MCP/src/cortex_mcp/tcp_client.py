"""TCP client for communicating with the UnrealCortex plugin's TCP server."""

import ctypes
import contextvars
import dataclasses
import functools
import os
import pathlib
import platform
import select
import socket
import json
import logging
import threading
import time
import uuid
from typing import Any

from .cache import ResponseCache
from .project import resolve_project_dir, resolve_saved_dir

if platform.system() == "Windows":
    from ctypes import wintypes

logger = logging.getLogger(__name__)

_CONNECT_TIMEOUT = 5.0
_RECV_TIMEOUT = 60.0
_RECONNECT_DELAY = 0.5
_DROP_WATCH_INTERVAL = 0.25
# Capture the OS socket class at import time so wrappers/mocks lacking fileno/MSG_PEEK are skipped.
_REAL_SOCKET_TYPE = socket.socket

# Reads whose responses the router caches for minutes. Invalidation is owned here rather than by
# each caller so composite tools and batch steps, which dispatch outside the router, cannot leave
# a stale entry behind.
CACHED_READ_COMMANDS = frozenset({
    ("blueprint", "list_scs_components"),
    ("blueprint", "list_inherited_properties"),
    ("blueprint", "list_settable_defaults"),
    ("graph", "list_event_handlers"),
    ("level", "list_actor_classes"),
    ("core", "get_operation_schema"),
})

# Read detection for write-triggered invalidation. Unknown commands count as writes: a read
# misclassified as a write costs one extra fetch, while the reverse serves stale data.
# batch_query is a write because its steps may mutate; class_hierarchy and blueprint_catalog are
# reads whose verbs do not follow the prefix convention.
_READ_COMMAND_PREFIXES = ("list_", "get_", "find_", "search_", "describe_", "query_", "trace_")
_READ_COMMAND_NAMES = frozenset({
    "schema_status",
    "ping",
    "class_hierarchy",
    "blueprint_catalog",
    "export_text",
    "diff_text",
})
_INVALIDATE_ON_WRITE_PREFIXES = tuple(
    f"{domain}.{command}:" for domain, command in sorted(CACHED_READ_COMMANDS)
) + ("data.get_data_catalog:",)


def _is_read_command(command: str) -> bool:
    """Return whether a qualified command leaves editor state unchanged."""
    bare = command.rsplit(".", 1)[-1]
    return bare in _READ_COMMAND_NAMES or bare.startswith(_READ_COMMAND_PREFIXES)


# Invocation-local command attribution. The public output adapter opens one scope per public
# invocation; `record_tool_invocation` records the qualified command routed inside that scope.
# A ContextVar keeps concurrent awaitable invocations isolated and is reset per invocation, so a
# call that never routes a command (e.g. a strict refusal) reports the explicit unknown state ""
# instead of inheriting a previous invocation's command.
INVOCATION_COMMAND: contextvars.ContextVar[str] = contextvars.ContextVar(
    "cortex_invocation_command", default=""
)

# Invocation-local receive window chosen by the caller (a router's `timeout_s`). When set, it
# replaces the per-command window for every editor round trip routed inside that invocation;
# connection handshakes keep their own window.
CALL_TIMEOUT: contextvars.ContextVar[float | None] = contextvars.ContextVar(
    "cortex_call_timeout", default=None
)


def _effective_timeout(timeout: float | None) -> float | None:
    override = CALL_TIMEOUT.get()
    return override if override is not None else timeout


def response_data(response) -> Any:
    """A native success envelope's data with non-empty envelope warnings forwarded.

    The native router reports recoverable problems beside ``data`` (a property write that could not
    apply every member, a value that fell back to a default); formatting ``data`` alone would hide
    them. A data-level ``warnings`` array always wins, and an empty envelope array adds nothing.
    """
    data = response.get("data") if isinstance(response, dict) else None
    if data is None:
        return {}
    if not isinstance(data, dict):
        return data
    envelope_warnings = response.get("warnings")
    if not isinstance(envelope_warnings, list) or not envelope_warnings or "warnings" in data:
        return data
    forwarded = dict(data)
    forwarded["warnings"] = envelope_warnings
    return forwarded


class UECommandError(RuntimeError):
    """Structured Unreal command failure with preserved error details."""

    def __init__(self, command: str, code: str, message: str, details: dict | None = None):
        super().__init__(f"UE command '{command}' failed: {message} (code: {code})")
        self.command = command
        self.code = code
        self.message = message
        self.details = details or {}


class UECommandNotDispatchedError(ConnectionError):
    """Connection failure before a one-shot command was sent."""


class UECommandTimeoutError(ConnectionError):
    """No response arrived in time for a command that was already sent.

    The editor may still execute the command once its game thread unblocks,
    so the command must not be replayed automatically.
    """


class UECommandDesyncError(UECommandTimeoutError):
    """The response stream stayed out of step with a command that was already sent.

    The command's own reply never arrived in order, so its outcome is unknown and it must not
    be replayed, exactly as after a timeout.
    """


class _ProjectMismatchError(ConnectionError):
    """The connected editor serves a different project than the one this server targets."""


@dataclasses.dataclass(frozen=True)
class EditorConnection:
    """Metadata for a discovered Unreal Editor instance."""

    port: int
    pid: int
    started_at: str
    port_file: pathlib.Path
    project: str = ""
    project_path: str = ""


_PROCESS_QUERY_LIMITED_INFORMATION = 0x1000


def _is_editor_alive(pid: int) -> bool:
    """Check if PID is a live Unreal Editor process.

    Windows: OpenProcess + QueryFullProcessImageNameW to verify executable.
    Unix: os.kill(pid, 0) signal check.
    """
    if platform.system() == "Windows":
        handle = ctypes.windll.kernel32.OpenProcess(
            _PROCESS_QUERY_LIMITED_INFORMATION, False, pid
        )
        if not handle:
            error = ctypes.GetLastError()
            if error == 5:  # ERROR_ACCESS_DENIED - process exists
                return True
            return False
        try:
            buf = ctypes.create_unicode_buffer(1024)
            size = wintypes.DWORD(1024)
            ok = ctypes.windll.kernel32.QueryFullProcessImageNameW(
                handle, 0, buf, ctypes.byref(size)
            )
            if not ok:
                return False
            return "UnrealEditor" in buf.value
        finally:
            ctypes.windll.kernel32.CloseHandle(handle)
    else:
        try:
            os.kill(pid, 0)
            return True
        except ProcessLookupError:
            return False
        except PermissionError:
            return True


def _pid_from_port_filename(port_file: pathlib.Path) -> int:
    """Extract PID from a CortexPort-{PID}.txt filename. Returns 0 if not parseable."""
    stem = port_file.stem  # e.g. "CortexPort-51372"
    if stem.startswith("CortexPort-"):
        raw = stem[len("CortexPort-"):]
        if raw.isdigit():
            return int(raw)
    return 0


def _parse_port_file(
    port_file: pathlib.Path,
) -> EditorConnection | None:
    """Parse a CortexPort-{PID}.txt file into an EditorConnection."""
    pid_from_name = _pid_from_port_filename(port_file)
    try:
        content = port_file.read_text().strip()
        if content.startswith("{"):
            data = json.loads(content)
            port = int(data["port"])
            pid = data.get("pid")
            started_at = data.get("started_at", "")
            if pid is not None:
                pid = int(pid)
            else:
                pid = pid_from_name
            logger.info("Parsed port file %s: port=%d pid=%s", port_file.name, port, pid)
            return EditorConnection(
                port=port,
                pid=pid,
                started_at=started_at,
                port_file=port_file,
                project=data.get("project", ""),
                project_path=data.get("project_path", ""),
            )

        # Legacy plain integer format
        port = int(content)
        logger.info("Parsed legacy port file %s: port=%d", port_file.name, port)
        return EditorConnection(
            port=port,
            pid=pid_from_name,
            started_at="",
            port_file=port_file,
            project="",
        )
    except (ValueError, OSError, json.JSONDecodeError, KeyError) as e:
        logger.warning("Failed to read port file %s: %s", port_file, e)
        return None


def _find_project_root() -> pathlib.Path | None:
    """Walk up from this package to find the directory containing *.uproject.

    Delegates to :func:`project.resolve_project_dir` for the full resolution
    chain (CORTEX_PROJECT_DIR -> CLAUDE_PROJECT_DIR -> .uproject walk-up).
    """
    return resolve_project_dir()


def _get_expected_project() -> str:
    """Get expected project name from the .uproject filename."""
    root = resolve_project_dir()
    if root is None:
        return ""
    uprojects = list(root.glob("*.uproject"))
    if uprojects:
        return uprojects[0].stem
    return ""


def _get_expected_project_path() -> str:
    """Full path of the .uproject this server is configured for ("" if unknown)."""
    root = resolve_project_dir()
    if root is None:
        return ""
    uprojects = list(root.glob("*.uproject"))
    return str(uprojects[0]) if uprojects else ""


def _same_path(a: str, b: str) -> bool:
    """True when both strings name the same file, tolerating slash/case spelling, junctions and 8.3 names."""
    try:
        return os.path.samefile(a, b)
    except OSError:
        return os.path.normcase(os.path.normpath(a)) == os.path.normcase(os.path.normpath(b))


# Environment variables that identify the AI harness that launched this server.
_HARNESS_ENV = (("CLAUDECODE", "Claude Code"), ("OPENCODE", "OpenCode"))


def _client_hello_params() -> dict:
    """Identity sent to the editor on connect, shown in the editor's Cortex status widget."""
    # The editor compares paths by spelling only, so send the resolved path (junctions, subst drives).
    project_path = _get_expected_project_path()
    return {
        "client": "cortex_mcp",
        "harness": next((name for var, name in _HARNESS_ENV if os.environ.get(var)), ""),
        "project_path": os.path.realpath(project_path) if project_path else "",
        "pid": os.getpid(),
    }


def _find_saved_dir() -> pathlib.Path | None:
    """Find the Saved/ directory for the current project.

    Delegates to :func:`project.resolve_saved_dir` which handles relative
    CORTEX_PROJECT_DIR, CLAUDE_PROJECT_DIR fallback, and .uproject walk-up.
    """
    return resolve_saved_dir()


def _no_editor_error() -> ConnectionError:
    """The one error for "no live Cortex editor of this project", naming what was searched."""
    saved_dir = _find_saved_dir()
    project_dir_env = os.environ.get("CORTEX_PROJECT_DIR", "(not set)")
    lines = [
        "No running Unreal Editor found.",
        f"  CORTEX_PROJECT_DIR: {project_dir_env}",
        f"  Searched for port files in: {saved_dir or '(directory not found)'}",
        "  Is the editor running with UnrealCortex plugin enabled?",
    ]
    pinned_pid = os.environ.get("CORTEX_EDITOR_PID")
    if pinned_pid:
        lines.append(f"  CORTEX_EDITOR_PID is set to {pinned_pid}; discovery only accepts that process.")
    lines.append(
        "  If the editor was just relaunched it may still be starting: its "
        "Saved/CortexPort-<pid>.txt appears once the Cortex TCP server binds."
    )
    return ConnectionError("\n".join(lines))


def _discover_all_editors() -> list[EditorConnection]:
    """Discover all live Unreal Editor instances from port files.

    Returns list of EditorConnection for all editors whose PIDs are alive.
    """
    saved_dir = _find_saved_dir()
    if saved_dir is None:
        return []

    port_files = list(saved_dir.glob("CortexPort-*.txt"))
    if not port_files:
        return []

    expected_path = _get_expected_project_path()
    editors = []
    for pf in port_files:
        conn = _parse_port_file(pf)
        if conn is None:
            continue
        if expected_path and conn.project_path and not _same_path(conn.project_path, expected_path):
            # A port file copied or shared from another workspace instance must never win discovery.
            logger.warning(
                "Ignoring %s: it belongs to '%s', not '%s'", pf.name, conn.project_path, expected_path
            )
            continue
        if conn.pid and not _is_editor_alive(conn.pid):
            logger.debug("Skipping stale port file %s (PID %d dead)", pf.name, conn.pid)
            continue
        editors.append(conn)

    if len(editors) > 1:
        logger.warning(
            "Multiple live editors detected: %s",
            ", ".join(f"PID {e.pid} on port {e.port}" for e in editors),
        )

    return editors


def connected_editor_info(
    editors: list[EditorConnection], port: int, fallback_pid: int | None
) -> dict:
    """Describe the editor a connection targets for get_status.

    ``project_path`` is included when the port file recorded it, so agents can
    tell apart editors of different workspace instances that share a project name.
    """
    connected = next((editor for editor in editors if editor.port == port), None)
    if connected is None:
        return {"pid": fallback_pid, "port": port}
    info: dict = {"pid": connected.pid, "port": connected.port}
    if connected.project_path:
        info["project_path"] = connected.project_path
    return info


def _read_project_path(editor: EditorConnection) -> str | None:
    """Read project_path from an EditorConnection's port file."""
    try:
        content = editor.port_file.read_text().strip()
        if content.startswith("{"):
            data = json.loads(content)
            return data.get("project_path")
    except (OSError, json.JSONDecodeError):
        pass
    return None


def _discover_port() -> tuple[int, int | None, str | None, str] | None:
    """Discover the Cortex TCP port from per-PID port files.

    Selection priority:
    1. CORTEX_EDITOR_PID env var - select matching PID
    2. Most recently started editor (by started_at field)

    Returns:
        Tuple of (port, pid, project_path, project_name), or None if not found.
    """
    editors = _discover_all_editors()
    if not editors:
        return None

    target_pid_str = os.environ.get("CORTEX_EDITOR_PID")
    if target_pid_str:
        try:
            target_pid = int(target_pid_str)
        except ValueError:
            logger.warning("Invalid CORTEX_EDITOR_PID: %s", target_pid_str)
            target_pid = None

        if target_pid:
            for editor in editors:
                if editor.pid == target_pid:
                    logger.info("Selected editor PID %d (via CORTEX_EDITOR_PID)", target_pid)
                    return editor.port, editor.pid, _read_project_path(editor), editor.project
            logger.warning("CORTEX_EDITOR_PID=%d not found among live editors", target_pid)
            return None

    editors.sort(key=lambda e: e.started_at, reverse=True)
    selected = editors[0]
    logger.info("Selected most recent editor: PID %d on port %d", selected.pid, selected.port)
    return selected.port, selected.pid, _read_project_path(selected), selected.project


def _is_socket_closed(sock: object) -> bool:
    """Return True when a real idle socket has received peer EOF (CLOSE_WAIT) or errored."""
    if not isinstance(sock, _REAL_SOCKET_TYPE):
        return False
    try:
        if sock.fileno() < 0:
            return True
        readable, _, exceptional = select.select([sock], [], [sock], 0)
    except (OSError, ValueError):
        return True
    if sock in exceptional:
        return True
    if sock in readable:
        try:
            return sock.recv(1, socket.MSG_PEEK) == b""
        except (BlockingIOError, InterruptedError):
            return False
        except OSError:
            return True
    return False


class UEConnection:
    """Manages TCP connection to the UnrealCortex plugin."""

    def __init__(self, host: str = "127.0.0.1", port: int | None = None):
        self.host = host
        self._pid: int | None = None
        self._project_path: str | None = None
        self._expected_project: str = ""
        self._expected_project_path: str = ""
        # An explicit port pins the connection; reconnects must not rediscover.
        self._explicit_port = port is not None
        if port is not None:
            # Explicit port — caller knows what they're connecting to
            self.port = port
        else:
            # Auto-discovery — validate project to prevent cross-project connections
            self._expected_project = _get_expected_project()
            self._expected_project_path = _get_expected_project_path()
            discovered = _discover_port()
            if discovered is not None:
                self.port, self._pid, self._project_path, discovered_project = discovered
                if discovered_project:
                    self._expected_project = discovered_project
            else:
                self.port = 0  # No editor found — connect() will raise
        self._socket: socket.socket | None = None
        self._cache = ResponseCache()
        self._recv_buffer = b""
        self._socket_lock = threading.Lock()
        self._watcher_stop: threading.Event | None = None
        self._needs_rediscovery = port is None and self.port == 0
        # Bumped by every deliberate retarget; a retry never crosses it.
        self._target_generation = 0
        self._loaded_file_cache = False
        self._telemetry = {
            "logical_tool_calls": 0,
            "tcp_calls": 0,
            "python_cache_hits": 0,
            "parallel_tool_calls": 0,
            "sequential_tool_calls": 0,
            "repeat_reads": 0,
            "observed_reads": 0,
        }
        self._metric_events: list[dict] = []
        self._seen_read_keys: set[str] = set()
        self._response_sizes: dict = {
            "total": {"json_chars": 0, "utf8_bytes": 0, "calls": 0},
            "by_tool": {},
            "by_command": {},
        }

    @property
    def connected(self) -> bool:
        return self._socket is not None

    def refresh_target(self) -> bool:
        """Update port/pid/project from port-file discovery when not explicitly pinned.

        Returns True when discovery produced a live target; leaves the current target
        unchanged when discovery returns None (e.g. stale CORTEX_EDITOR_PID).
        """
        if self._explicit_port:
            return False
        result = _discover_port()
        if result is None:
            return False
        new_port, new_pid, new_project_path, new_project = result
        if new_port != self.port:
            logger.info("Port changed %d → %d, updating", self.port, new_port)
            self.port = new_port
        self._pid = new_pid
        self._project_path = new_project_path
        if new_project:
            self._expected_project = new_project
        return True

    def _start_drop_watcher(self) -> None:
        """Monitor a real idle socket so peer EOF closes it promptly instead of lingering in CLOSE_WAIT."""
        sock = self._socket
        if not isinstance(sock, _REAL_SOCKET_TYPE):
            return
        if self._watcher_stop is not None:
            self._watcher_stop.set()
        stop_event = threading.Event()
        self._watcher_stop = stop_event
        thread = threading.Thread(
            target=self._watch_idle_socket,
            args=(stop_event, sock),
            name="cortex-tcp-drop-watcher",
            daemon=True,
        )
        thread.start()

    def _watch_idle_socket(self, stop_event: threading.Event, watched_sock: socket.socket) -> None:
        while not stop_event.wait(_DROP_WATCH_INTERVAL):
            if not self._socket_lock.acquire(blocking=False):
                continue
            try:
                if self._socket is not watched_sock:
                    return
                if _is_socket_closed(watched_sock):
                    logger.info(
                        "Unreal Editor closed connection on %s:%d; closing idle socket",
                        self.host,
                        self.port,
                    )
                    self._needs_rediscovery = True
                    self.disconnect()
                    self._cache.invalidate(None)
                    return
            finally:
                self._socket_lock.release()

    def connect(self) -> None:
        """Connect to the UE plugin TCP server. Raises ConnectionError if unavailable."""
        if self._socket is not None:
            if _is_socket_closed(self._socket):
                logger.info("Closing dropped socket to %s:%d before connecting", self.host, self.port)
                self._needs_rediscovery = True
                self.disconnect()
                self._cache.invalidate(None)
            else:
                return

        if not self._explicit_port and (self.port == 0 or self._needs_rediscovery):
            self._needs_rediscovery = not self.refresh_target()
            if self._needs_rediscovery:
                # The recorded target is gone and no live port file of this project replaced it. Dialing
                # the old port could attach to whatever editor holds it now (another workspace instance).
                raise _no_editor_error()

        if self.port == 0:
            raise _no_editor_error()

        logger.debug("Connecting to Unreal Editor at %s:%d", self.host, self.port)
        try:
            sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            sock.settimeout(_CONNECT_TIMEOUT)
            sock.connect((self.host, self.port))
            sock.settimeout(_RECV_TIMEOUT)
            self._socket = sock
            try:
                self._validate_project()
                # Liveness handshake that also tells the editor who is connected (its status widget
                # lists it). Editors without client_hello answer with an error, which still proves
                # liveness. _validate_project already exchanged get_status, so a full capabilities
                # payload here is a wasted round trip (issue #224 item 12).
                self._send_and_receive("client_hello", _client_hello_params())
            except _ProjectMismatchError:
                raise
            except ConnectionError as e:
                # Socket connected but no response — game thread is likely stalled
                # (e.g., modal dialog, shader compilation). Distinguish from hard fail.
                # Plain ConnectionError on purpose: no user command was sent yet, so the
                # caller may retry (a UECommandTimeoutError would forbid that).
                raise ConnectionError(
                    f"Connected to Unreal Editor at {self.host}:{self.port} but it is not "
                    f"responding (game thread may be stalled by a modal dialog or heavy "
                    f"operation). The editor process is running but cannot process commands. "
                    f"Dismiss any dialogs and retry."
                ) from e
            except Exception as e:
                logger.warning("Handshake request failed: %s", e)
            if not self._loaded_file_cache:
                self.load_file_caches()
                self._loaded_file_cache = True
            self._start_drop_watcher()
            logger.info("Connected to Unreal Editor at %s:%d", self.host, self.port)
        except ConnectionRefusedError as e:
            self._socket = None
            raise ConnectionError(
                f"Connection refused at {self.host}:{self.port}. "
                f"The editor process may have exited or the TCP server is not running. "
                f"Error: {e}"
            ) from e
        except TimeoutError as e:
            self._socket = None
            raise ConnectionError(
                f"Connection timed out to {self.host}:{self.port}. "
                f"The editor may be starting up or the game thread is stalled. "
                f"Error: {e}"
            ) from e
        except OSError as e:
            self._socket = None
            raise ConnectionError(
                f"Cannot connect to Unreal Editor at {self.host}:{self.port}. "
                f"Is the editor running with UnrealCortex plugin enabled? Error: {e}"
            ) from e

    def disconnect(self) -> None:
        """Close the TCP connection."""
        if self._watcher_stop is not None:
            self._watcher_stop.set()
            self._watcher_stop = None
        if self._socket:
            try:
                self._socket.close()
            except OSError:
                pass
            self._socket = None
        self._recv_buffer = b""

    def retarget(self, port: int, pid: int, project: str, *, pin: bool = True) -> None:
        """Pin or retarget the connection to another editor once any round trip in flight has finished.

        Closing the socket under a request that is still being read would make it retry, and
        the retry would run the command again on the new editor.
        """
        with self._socket_lock:
            self.disconnect()
            self.port = port
            self._pid = pid
            self._project_path = None
            # Adopt the chosen target's project so validation checks it, not the previous editor.
            # A legacy port file without a project keeps the existing key instead of disabling
            # the guard.
            if project:
                self._expected_project = project
            # A deliberate switch_editor pins the target; editor_restart keeps existing discovery mode.
            if pin:
                self._explicit_port = True
            self._needs_rediscovery = False
            self._target_generation += 1

    def drop_target(self) -> None:
        """Forget the editor this connection points at so the next command re-resolves one.

        Used when the editor behind the target was shut down: its port is free and may already belong
        to another editor (a different workspace instance, say), so the address must not be reused.
        The explicit port or ``switch_editor`` pin dies with the editor it named. The expected project
        stays enforced for whatever editor discovery finds next.
        """
        with self._socket_lock:
            self.disconnect()
            self._pid = None
            self._project_path = None
            self._explicit_port = False
            self._needs_rediscovery = True
            self._target_generation += 1
            if not self._expected_project:
                self._expected_project = _get_expected_project()
            if not self._expected_project_path:
                self._expected_project_path = _get_expected_project_path()

    def _invalidate_cached_reads(self) -> None:
        """Drop cached reads that a write may have made stale."""
        for prefix in _INVALIDATE_ON_WRITE_PREFIXES:
            self._cache.invalidate(prefix)

    def send_command(
        self,
        command: str,
        params: dict | None = None,
        timeout: float | None = None,
    ) -> dict:
        """Send a command to the UE plugin and return the response.

        On connection failure, automatically retries once after a brief delay.
        A response timeout is not retried: the request is already queued in the
        editor and replaying it would run the command twice.
        Timeout applies to the total operation (including deferred ack + final).
        Raises ConnectionError if not connected after retry.
        Raises UECommandTimeoutError if a sent command got no response in time.
        Raises RuntimeError if the command fails.

        Args:
            command: Command name
            params: Optional command parameters
            timeout: Optional timeout in seconds for this command (overrides default)
        """
        last_error: Exception | None = None
        timeout = _effective_timeout(timeout)
        target_generation: int | None = None

        try:
            for attempt in range(2):
                # Every socket mutation, including the cleanup after a failure, happens under the
                # lock: closing "the" socket after releasing it would close a request another
                # thread has since sent on a fresh connection.
                with self._socket_lock:
                    if target_generation is None:
                        target_generation = self._target_generation
                    elif target_generation != self._target_generation:
                        # A deliberate switch happened during the reconnect delay: the retry
                        # would run this command on another editor.
                        break
                    try:
                        self.connect()
                        self._telemetry["tcp_calls"] += 1
                        self._record_metric("tcp_call", {"command": command, "attempt": attempt + 1})
                        return self._send_and_receive(command, params, timeout=timeout)
                    except UECommandTimeoutError:
                        # The request reached the editor and may still run when the game
                        # thread unblocks. Replaying it would execute the command twice.
                        self.disconnect()
                        raise
                    except ConnectionError as e:
                        last_error = e
                        self.disconnect()
                        if attempt == 1:
                            break
                        logger.debug(
                            "Connection lost during '%s', reconnecting in %.1fs",
                            command,
                            _RECONNECT_DELAY,
                        )
                        # Connection dropped - clear all caches (editor may have restarted)
                        cleared = self._cache.invalidate(None)
                        if cleared > 0:
                            logger.info(
                                "Cleared %d cache entries on reconnect", cleared
                            )
                        # Re-discover port in case editor restarted on a different port.
                        # An explicit port (CORTEX_PORT or switch_editor) skips rediscovery.
                        self._needs_rediscovery = not self.refresh_target()
                time.sleep(_RECONNECT_DELAY)

            raise last_error
        finally:
            # A write may still have applied in part even when it raised, so invalidate on every
            # outcome. Composite tools and batch steps dispatch here too, not only through routers.
            if not _is_read_command(command):
                self._invalidate_cached_reads()

    def send_command_once(
        self,
        command: str,
        params: dict | None = None,
        timeout: float | None = None,
    ) -> dict:
        """Send one command attempt without replaying after dispatch."""
        try:
            with self._socket_lock:
                try:
                    self.connect()
                except ConnectionError as exc:
                    raise UECommandNotDispatchedError(str(exc)) from exc
                self._telemetry["tcp_calls"] += 1
                self._record_metric("tcp_call", {"command": command, "attempt": 1})
                try:
                    return self._send_and_receive(command, params, timeout=_effective_timeout(timeout))
                except ConnectionError:
                    self._needs_rediscovery = True
                    self.disconnect()
                    raise
        finally:
            if not _is_read_command(command):
                self._invalidate_cached_reads()

    def send_command_cached(
        self,
        command: str,
        params: dict | None = None,
        ttl: float = 300.0,
        timeout: float | None = None,
    ) -> dict:
        """Send a command with response caching.

        Returns cached response if available and not expired.
        Otherwise sends the command and caches the successful response.
        """
        self._record_repeat_read_metric(command, params)
        if self._should_bypass_cache_for_fingerprint(params):
            self._record_metric("cache_bypass", {"command": command, "reason": "expected_fingerprint"})
            return self.send_command(command, params, timeout=timeout)

        key = ResponseCache.make_key(command, params)
        cached = self._cache.get(key)
        if cached is not None:
            self._telemetry["python_cache_hits"] += 1
            self._record_metric("cache_hit", {"command": command, "layer": "python"})
            return cached

        generation = self._cache.generation
        response = self.send_command(command, params, timeout=timeout)
        self._cache.set(key, response, ttl, expected_generation=generation)
        return response

    def invalidate_cache(self, pattern: str | None) -> int:
        """Invalidate cache entries. None clears all."""
        return self._cache.invalidate(pattern)

    def record_tool_invocation(
        self,
        tool_name: str,
        command: str,
        *,
        parallel: bool = False,
    ) -> None:
        """Record one logical MCP tool invocation.

        The routed command is recorded in the invocation-local attribution scope opened by the
        public output adapter, so it describes this invocation only. A refusal that never reaches
        the router leaves the scope's explicit unknown state in place.
        """
        self._telemetry["logical_tool_calls"] += 1
        key = "parallel_tool_calls" if parallel else "sequential_tool_calls"
        self._telemetry[key] += 1
        INVOCATION_COMMAND.set(command)
        self._record_metric(
            "tool_invocation",
            {"tool": tool_name, "command": command, "parallel": parallel},
        )

    def record_response_size(
        self,
        tool_name: str,
        qualified_command: str,
        json_chars: int,
        utf8_bytes: int,
    ) -> None:
        """Aggregate one public return's emitted body size.

        `json_chars` and `utf8_bytes` count the emitted compact JSON body only, excluding
        `_meta.cortex` telemetry itself. Totals and per-tool/command aggregates are exposed
        through :meth:`get_call_metrics` as a stable `response_sizes` object. An empty
        `qualified_command` is the explicit unknown/refused state: the return is still counted in
        `total` and `by_tool`, but it is not attributed to a command.
        """
        total = self._response_sizes["total"]
        total["calls"] += 1
        total["json_chars"] += json_chars
        total["utf8_bytes"] += utf8_bytes
        self._accumulate_response_size(self._response_sizes["by_tool"], tool_name or "", json_chars, utf8_bytes)
        if qualified_command:
            self._accumulate_response_size(
                self._response_sizes["by_command"], qualified_command, json_chars, utf8_bytes
            )

    @staticmethod
    def _accumulate_response_size(bucket: dict, key: str, json_chars: int, utf8_bytes: int) -> None:
        entry = bucket.setdefault(key, {"json_chars": 0, "utf8_bytes": 0, "calls": 0})
        entry["calls"] += 1
        entry["json_chars"] += json_chars
        entry["utf8_bytes"] += utf8_bytes

    def get_call_metrics(self) -> dict:
        """Return aggregated session call-count and response-size telemetry.

        `response_sizes` is a stable object owned by this method:
        `{"total": {...}, "by_tool": {name: {...}}, "by_command": {qualified: {...}}}`
        where each entry is `{"json_chars": int, "utf8_bytes": int, "calls": int}`.
        Sizes count the emitted compact JSON body only, excluding `_meta.cortex`.
        `total` and `by_tool` count every recorded return; `by_command` only holds returns whose
        invocation actually routed a known qualified command, so refusals and other
        unattributed returns appear in the first two but in no command bucket.
        """
        parallel_total = (
            self._telemetry["parallel_tool_calls"] + self._telemetry["sequential_tool_calls"]
        )
        observed_reads = self._telemetry["observed_reads"]
        return {
            "logical_tool_calls": self._telemetry["logical_tool_calls"],
            "tcp_calls": self._telemetry["tcp_calls"],
            "python_cache_hits": self._telemetry["python_cache_hits"],
            "parallel_sequential_ratio": (
                self._telemetry["parallel_tool_calls"] / parallel_total
                if parallel_total > 0
                else 0.0
            ),
            "repeat_read_ratio": (
                self._telemetry["repeat_reads"] / observed_reads
                if observed_reads > 0
                else 0.0
            ),
            "response_sizes": {
                "total": dict(self._response_sizes["total"]),
                "by_tool": {
                    tool: dict(entry) for tool, entry in self._response_sizes["by_tool"].items()
                },
                "by_command": {
                    command: dict(entry)
                    for command, entry in self._response_sizes["by_command"].items()
                },
            },
        }

    def _record_metric(self, name: str, payload: dict) -> None:
        """Capture a small in-memory metric event stream for debugging/tests."""
        self._metric_events.append({"name": name, "payload": payload, "timestamp": time.time()})
        if len(self._metric_events) > 200:
            self._metric_events.pop(0)

    def _record_repeat_read_metric(self, command: str, params: dict | None) -> None:
        """Track repeated reads before the cache short-circuit returns."""
        key = ResponseCache.make_key(command, params)
        self._telemetry["observed_reads"] += 1
        if key in self._seen_read_keys:
            self._telemetry["repeat_reads"] += 1
        else:
            self._seen_read_keys.add(key)

        self._record_metric(
            "repeat_read_ratio",
            {
                "command": command,
                "ratio": self.get_call_metrics()["repeat_read_ratio"],
            },
        )

    def _should_bypass_cache_for_fingerprint(self, params: dict | None) -> bool:
        """Fingerprint-guarded requests should not be satisfied from Python cache."""
        if not params:
            return False
        if "expected_fingerprint" in params:
            return True

        items = params.get("items")
        if isinstance(items, list):
            for item in items:
                if isinstance(item, dict) and "expected_fingerprint" in item:
                    return True
        return False

    def _find_cache_dir(self) -> pathlib.Path | None:
        """Find Saved/Cortex/ directory."""
        saved = _find_saved_dir()
        if saved is None:
            return None
        cortex_dir = saved / "Cortex"
        return cortex_dir if cortex_dir.exists() else None

    def load_file_caches(self) -> None:
        """Load cached responses from Saved/Cortex/ files if fresh."""
        cache_dir = self._find_cache_dir()
        if cache_dir is None:
            return

        reflect_file = cache_dir / "reflect-cache.json"
        if not reflect_file.exists():
            return

        try:
            cache = json.loads(reflect_file.read_text())
            age = time.time() - reflect_file.stat().st_mtime
            if age > 3600:
                logger.info("Reflect cache too old (%ds), skipping", int(age))
                return

            data = cache.get("data", {})
            if data.get("total_classes") is None or "name" not in data:
                logger.warning("Reflect cache has unexpected shape, skipping")
                return

            params = cache.get(
                "params",
                {
                    "root": "AActor",
                    "depth": 10,
                    "max_results": 5000,
                    "include_engine": False,
                },
            )
            key = self._cache.make_key("reflect.class_hierarchy", params)
            self._cache.set(
                key,
                {"success": True, "data": data},
                ttl=max(1, 3600 - int(age)),
            )
            logger.info(
                "Loaded reflect cache from file (age: %ds, %d classes)",
                int(age),
                data.get("total_classes", 0),
            )
        except (json.JSONDecodeError, OSError) as e:
            logger.warning("Failed to load reflect cache: %s", e)

    def _read_response_line(self, deadline: float) -> str:
        """Read one newline-delimited JSON response line from the socket."""
        while b"\n" not in self._recv_buffer:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise UECommandTimeoutError("Timed out waiting for Unreal Editor response")

            self._socket.settimeout(remaining)
            chunk = self._socket.recv(65536)
            if not chunk:
                self.disconnect()
                raise ConnectionError("Connection closed by Unreal Editor")
            self._recv_buffer += chunk

        line, self._recv_buffer = self._recv_buffer.split(b"\n", 1)
        return line.decode("utf-8")

    def _send_and_receive(
        self,
        command: str,
        params: dict | None = None,
        timeout: float | None = None,
    ) -> dict:
        """Send a command and read the response. Internal method, no retry logic.

        Args:
            command: Command name
            params: Optional parameters
            timeout: Optional timeout in seconds (overrides default recv timeout)
        """
        request_id = uuid.uuid4().hex[:8]
        request = json.dumps(
            {"id": request_id, "command": command, "params": params or {}}
        ) + "\n"
        start = time.monotonic()
        timeout_seconds = timeout if timeout is not None else _RECV_TIMEOUT
        deadline = start + timeout_seconds
        try:
            self._socket.sendall(request.encode("utf-8"))
            response = json.loads(self._read_response_line(deadline))

            # Validate response ID for non-deferred responses to catch TCP stream desyncs.
            # If the IDs don't match, read one more line; a stream still out of step after that
            # is more than one response behind and must not answer with another command's reply.
            if response.get("status") != "deferred":
                resp_id = response.get("id")
                if resp_id and resp_id != request_id:
                    logger.warning(
                        "TCP stream desync detected: sent '%s' (id=%s) but received response for id=%s. "
                        "Reading next line to recover.",
                        command, request_id, resp_id,
                    )
                    response = json.loads(self._read_response_line(deadline))
                    recovered_id = response.get("id")
                    if recovered_id and recovered_id != request_id:
                        raise UECommandDesyncError(
                            f"TCP stream desync: '{command}' (id={request_id}) received responses "
                            f"for ids {resp_id} and {recovered_id}; its own result is unknown."
                        )

            # Deferred protocol: first line is ack; final line contains command result.
            if response.get("status") == "deferred":
                while True:
                    response = json.loads(self._read_response_line(deadline))
                    if response.get("id") and response.get("id") != request_id:
                        logger.warning(
                            "Ignoring mismatched deferred response id '%s' for '%s'",
                            response.get("id"),
                            command,
                        )
                        continue
                    if response.get("status") in ("", None, "complete"):
                        break

            elapsed = time.monotonic() - start
            logger.debug("Command '%s' completed in %.3fs", command, elapsed)

            if not response.get("success"):
                error = response.get("error", {})
                raise UECommandError(
                    command,
                    error.get("code", "UNKNOWN"),
                    error.get("message", "Unknown error"),
                    error.get("details", {}),
                )

            return response

        except UECommandTimeoutError:
            self.disconnect()
            raise
        except TimeoutError as e:
            # socket.timeout is TimeoutError; keep it distinct from a dropped connection.
            self.disconnect()
            raise UECommandTimeoutError(
                f"Timed out waiting for Unreal Editor response to '{command}': {e}"
            ) from e
        except (BrokenPipeError, ConnectionResetError, OSError, json.JSONDecodeError) as e:
            self.disconnect()
            raise ConnectionError(f"Lost connection to Unreal Editor: {e}") from e

    def _validate_project(self) -> None:
        """Verify connected editor matches expected project.

        Uses the identified request path, so a reply that arrives late cannot be taken as the
        answer to a later request, and a silent editor fails the connect instead of skipping
        the check. Raises _ProjectMismatchError to prevent operating on the wrong editor.
        """
        if self._socket is None or not (self._expected_project or self._expected_project_path):
            return

        response = self._send_and_receive("get_status", {})
        actual_project = response.get("data", {}).get("project_name", "")
        actual_path = response.get("data", {}).get("project_path", "")
        if (
            actual_path
            and self._expected_project_path
            and not _same_path(actual_path, self._expected_project_path)
        ):
            self.disconnect()
            raise _ProjectMismatchError(
                f"Connected to the editor of '{actual_path}' but this server is configured for "
                f"'{self._expected_project_path}' (port {self.port}). Another Unreal Editor instance "
                f"(for example another workspace copy of the same project) is listening on this port; "
                f"this MCP server only talks to its own project."
            )
        if actual_project and self._expected_project and actual_project != self._expected_project:
            self.disconnect()
            raise _ProjectMismatchError(
                f"Connected to editor for '{actual_project}' but expected "
                f"'{self._expected_project}' on port {self.port}. "
                f"Another editor is listening on this port — check for a second editor instance "
                f"or a stale port file in Saved/."
            )
