"""``cortex-call``: run Cortex commands from a shell. Usage notes: docs/wiki/scripting.md."""

from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path
from typing import Any

from .client import CortexClient, connect
from .tcp_client import UECommandError, UECommandNotDispatchedError

_EXIT_CODES = "exit codes: 1 the editor refused, 2 bad input, 3 nothing was sent, 4 sent but the reply was lost"
_STEP_KEYS = {"command", "params", "timeout"}


def _load_json(source: str) -> Any:
    """JSON given as text, ``@file`` or ``-`` for stdin."""
    if source == "-":
        buffer = getattr(sys.stdin, "buffer", None)
        source = buffer.read().decode("utf-8-sig") if buffer else sys.stdin.read()
    elif source.startswith("@"):
        source = Path(source[1:]).read_text(encoding="utf-8-sig")
    return json.loads(source)


def _is_seconds(value: object) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and 0 < value <= 3600


def _seconds(text: str) -> float:
    value = float(text)
    if not _is_seconds(value):
        raise argparse.ArgumentTypeError("must be between 0 and 3600 seconds")
    return value


def _read_steps(path: str) -> list[dict]:
    """The shape of the whole file is checked first, so a malformed late step leaves no half run behind."""
    steps = _load_json(path if path == "-" else f"@{path}")
    if not isinstance(steps, list) or not steps:
        raise ValueError("the steps file must hold a non-empty JSON array")
    for index, step in enumerate(steps):
        if (
            not isinstance(step, dict)
            or set(step) - _STEP_KEYS
            or not isinstance(step.get("command"), str)
            or not isinstance(step.get("params", {}), dict)
            or ("timeout" in step and not _is_seconds(step["timeout"]))
        ):
            raise ValueError(
                f"step {index}: expected {{\"command\", \"params\"?, \"timeout\"?}}; to wait, call qa.wait_for"
            )
    return steps


def _emit(value: Any) -> None:
    print(json.dumps(value, separators=(",", ":")), flush=True)


def _failure(exc: Exception) -> tuple[int, dict]:
    # Imported here because it loads the MCP SDK, which only a failure needs to pay for.
    from .tool_output import canonical_failure

    if isinstance(exc, UECommandError):
        return 1, canonical_failure(exc.code, exc.message, exc.details)
    if isinstance(exc, UECommandNotDispatchedError):
        return 3, canonical_failure("CONNECTION_ERROR", str(exc))
    return 4, canonical_failure(
        "UNKNOWN_OUTCOME",
        f"The command was sent but its reply was lost; read back before repeating it. {exc}",
    )


def _run_steps(cortex: CortexClient, steps: list[dict], timeout: float | None) -> int:
    for step in steps:
        command = step["command"]
        data = error = None
        started = time.perf_counter()
        try:
            data = cortex.call(command, step.get("params"), step.get("timeout", timeout))
        except (UECommandError, ConnectionError) as exc:
            error = exc
        elapsed = round((time.perf_counter() - started) * 1000, 1)
        code, outcome = (0, {"success": True, "data": data}) if error is None else _failure(error)
        _emit({"command": command, "ms": elapsed, **outcome})
        if code:
            return code
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="cortex-call",
        description="Run Cortex commands against this project's running editor. Prints JSON lines.",
        epilog=_EXIT_CODES,
    )
    parser.add_argument("command", nargs="?", help="domain.command, for example editor.get_pie_state")
    parser.add_argument("params", nargs="?", help="JSON object, @file.json, or - for stdin")
    parser.add_argument("--file", help="JSON array of {command, params, timeout} to run in order; - for stdin")
    parser.add_argument("--timeout", type=_seconds, help="seconds to wait for each reply")
    args = parser.parse_args(argv)

    if (args.command is None) == (args.file is None):
        parser.error("pass either a command or --file")
    try:
        if args.file is None:
            params = {} if args.params is None else _load_json(args.params)
            if not isinstance(params, dict):
                raise ValueError("params must be a JSON object")
        else:
            steps = _read_steps(args.file)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))

    try:
        with connect() as cortex:
            if args.file is not None:
                return _run_steps(cortex, steps, args.timeout)
            _emit(cortex.call(args.command, params, args.timeout))
    except (UECommandError, ConnectionError) as exc:
        code, payload = _failure(exc)
        _emit(payload)
        return code
    return 0


if __name__ == "__main__":
    sys.exit(main())
