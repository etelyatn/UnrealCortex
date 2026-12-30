"""Saved checks: ``<project>/.cortex/scenarios/<name>.json``, run by ``scenario_compose``.

File format and reply: docs/wiki/scenarios.md.
"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from .project import resolve_project_dir

_NAME = re.compile(r"[A-Za-z0-9_-]+")
_PARAM = re.compile(r"\$\{([A-Za-z_]\w*)\}")
_FILE_KEYS = ("description", "params", "steps", "teardown", "timeout_seconds")
_MAX_STEPS = 200
_MAX_SECONDS = 600
_CONTAINER_COMMANDS = ("batch", "batch_query", "run_steps")


class ScenarioError(Exception):
    """A scenario that cannot be run; nothing has been sent to the editor."""

    def __init__(self, message: str, code: str = "INVALID_FIELD"):
        super().__init__(message)
        self.message = message
        self.code = code


@dataclass
class Scenario:
    steps: list[dict]
    teardown: list[dict] = field(default_factory=list)
    timeout_seconds: float | None = None


def check_steps(steps: Any, label: str) -> list[dict]:
    """Refuse a malformed step list up front, so a broken teardown never leaves a half run behind."""
    if not isinstance(steps, list) or not 0 < len(steps) <= _MAX_STEPS:
        raise ScenarioError(f"{label} must be an array of 1 to {_MAX_STEPS} steps.")
    for index, step in enumerate(steps):
        if not _is_step(step):
            raise ScenarioError(
                f"{label}[{index}] must be {{command, params?, expect?}} or {{wait: {{...}}}}."
            )
        command = step.get("command", "")
        if command.removeprefix("core.") in _CONTAINER_COMMANDS:
            raise ScenarioError(f"{label}[{index}]: {command} cannot be a step.", "INVALID_OPERATION")
    return steps


def _is_step(step: Any) -> bool:
    if not isinstance(step, dict):
        return False
    if set(step) == {"wait"}:
        return isinstance(step["wait"], dict)
    command = step.get("command")
    return (
        set(step) <= {"command", "params", "expect"}
        and isinstance(command, str)
        and bool(command)
        and isinstance(step.get("params", {}), dict)
        and ("expect" not in step or (isinstance(step["expect"], dict) and bool(step["expect"])))
    )


def load(name: str, params: dict | None) -> Scenario:
    """The saved scenario ``name`` with ``params`` applied."""
    if not _NAME.fullmatch(name):
        raise ScenarioError("scenario_name is letters, digits, _ or -, without a path or extension.")
    root = resolve_project_dir()
    if root is None:
        raise ScenarioError("No Unreal project directory; set CORTEX_PROJECT_DIR.", "SCENARIO_NOT_FOUND")
    folder = root / ".cortex" / "scenarios"
    path = folder / f"{name}.json"
    if not path.is_file():
        saved = ", ".join(sorted(p.stem for p in folder.glob("*.json"))) or "none"
        raise ScenarioError(f"No scenario '{name}' in {folder}. Saved: {saved}.", "SCENARIO_NOT_FOUND")
    return _parse(path, params or {})


def _parse(path: Path, passed: dict) -> Scenario:
    try:
        body = json.loads(path.read_text(encoding="utf-8-sig"))
    except (OSError, ValueError) as error:
        raise ScenarioError(f"{path.name} is not valid JSON: {error}") from error
    if not isinstance(body, dict):
        raise ScenarioError(f"{path.name} must hold a JSON object.")
    unknown = sorted(set(body) - set(_FILE_KEYS))
    if unknown:
        raise ScenarioError(f"{path.name} has unknown keys {unknown}; it takes {', '.join(_FILE_KEYS)}.")

    values = _param_values(path.name, body.get("params", {}), passed)
    # Checked as they will be sent: a param can leave a step the chain would refuse.
    steps = check_steps(_substitute(body.get("steps"), values), "steps")
    teardown = []
    if "teardown" in body:
        teardown = check_steps(_substitute(body["teardown"], values), "teardown")

    timeout = body.get("timeout_seconds")
    if timeout is not None and (
        isinstance(timeout, bool) or not isinstance(timeout, (int, float)) or not 0 < timeout <= _MAX_SECONDS
    ):
        raise ScenarioError(f"timeout_seconds must be above 0 and at most {_MAX_SECONDS}.")
    return Scenario(steps, teardown, timeout)


def _param_values(file_name: str, declared: Any, passed: dict) -> dict:
    """Declared names with their defaults, overridden by the caller's; a null default is required."""
    if not isinstance(declared, dict):
        raise ScenarioError(f"params in {file_name} must be an object of name to default.")
    unknown = sorted(set(passed) - set(declared))
    if unknown:
        raise ScenarioError(f"{file_name} declares no params {unknown}; it declares {sorted(declared)}.")
    values = {**declared, **passed}
    missing = sorted(name for name, value in values.items() if value is None)
    if missing:
        raise ScenarioError(f"Pass params {missing}: {file_name} has no default for them.")
    return values


def _substitute(value: Any, values: dict) -> Any:
    """``"${x}"`` becomes the value with its type; inside a longer string, its text."""
    if isinstance(value, dict):
        return {key: _substitute(item, values) for key, item in value.items()}
    if isinstance(value, list):
        return [_substitute(item, values) for item in value]
    if not isinstance(value, str):
        return value
    whole = _PARAM.fullmatch(value)
    if whole:
        return _value_of(whole.group(1), values)

    def text(match: re.Match) -> str:
        found = _value_of(match.group(1), values)
        return found if isinstance(found, str) else json.dumps(found)

    return _PARAM.sub(text, value)


def _value_of(name: str, values: dict) -> Any:
    if name not in values:
        raise ScenarioError(f"${{{name}}} is used but not declared in params.")
    return values[name]
