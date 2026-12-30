"""``scenario_compose``: run a saved or inline check as one ``core.run_steps`` chain."""

from __future__ import annotations

import base64
import json
from typing import Any

from mcp.types import CallToolResult, ImageContent, TextContent

from cortex_mcp import scenarios
from cortex_mcp.editor_capture import (
    SCREENSHOT_DEFAULT_MAX_WIDTH,
    CaptureInlineOptions,
    InlineDeliveryError,
    read_inline_png,
)
from cortex_mcp.response import MAX_RESPONSE_CHARS, compact_json, format_response
from cortex_mcp.tcp_client import UECommandError, UECommandNotDispatchedError
from cortex_mcp.timeouts import dispatch_timeout
from cortex_mcp.tool_output import CONNECTION_ERROR_CODE, canonical_failure
from cortex_mcp.tools.routers import run_steps_refusal

_MAX_ERRORS = 10
_MAX_ERROR_CHARS = 500
_MAX_NAME_CHARS = 200
# Per field of a failure, and for all step results of verbose=true; the reply stays under its size cap.
_MAX_FIELD_CHARS = 4_000
_MAX_RESULTS_CHARS = 20_000
_CONNECTION_ERRORS = (ConnectionError, RuntimeError, OSError)


def _refused(code: str, message: str) -> str:
    return json.dumps(canonical_failure(code, message))


def _run_chain(connection, steps: list[dict], **options) -> dict:
    """One ``run_steps``, sent once and never replayed; returns its data."""
    params = {"steps": steps, **{key: value for key, value in options.items() if value is not None}}
    response = connection.send_command_once(
        "run_steps", params, timeout=dispatch_timeout("core.run_steps", params)
    )
    return response.get("data", {})


def _bounded(value: Any) -> Any:
    text = compact_json(value)
    if len(text) <= _MAX_FIELD_CHARS:
        return value
    return {"truncated_from_chars": len(text), "start": text[:_MAX_FIELD_CHARS]}


def _results(results: list[dict]) -> dict:
    if len(compact_json(results)) <= _MAX_RESULTS_CHARS:
        return {"results": results}
    brief = [{key: r[key] for key in ("index", "command", "success", "error_code") if key in r} for r in results]
    return {"results": brief, "results_data_omitted": True}


def _fit(payload: dict) -> dict:
    """Leave out detail fields until the reply fits, so the verdict is never replaced."""
    for key in ("results", "state", "details", "params", "new_errors", "teardown_errors"):
        if len(compact_json(payload)) <= MAX_RESPONSE_CHARS:
            break
        if payload.pop(key, None) is not None:
            payload.setdefault("omitted", []).append(key)
    return payload


def _log_cursor(connection) -> int | None:
    try:
        response = connection.send_command_once(
            "editor.get_recent_logs", {"count_only": True, "since_seconds": -1}
        )
    except _CONNECTION_ERRORS:
        return None
    cursor = response.get("data", {}).get("latest_cursor")
    return int(cursor) if isinstance(cursor, (int, float)) else None


def _new_errors(connection, cursor: int | None) -> dict:
    """The first error lines logged since ``cursor``."""
    if cursor is None:
        return {"new_errors_unavailable": "the editor log could not be read before the run"}
    try:
        data = connection.send_command_once(
            "editor.get_recent_logs",
            {"severity": "error", "since_cursor": cursor, "since_seconds": -1, "limit": _MAX_ERRORS},
        ).get("data", {})
    except _CONNECTION_ERRORS as error:
        return {"new_errors_unavailable": str(error)[:_MAX_ERROR_CHARS]}
    lines = [
        f"{entry.get('category', '')}: {entry.get('message', '')}"[:_MAX_ERROR_CHARS]
        for entry in data.get("entries", [])
    ]
    found: dict = {"new_errors": lines}
    if data.get("has_more"):
        found["new_errors_truncated"] = True
    if data.get("lost_before_cursor"):
        found["new_errors_lost"] = True
    return found


def _screenshot(connection) -> tuple[dict, ImageContent | None]:
    try:
        data = connection.send_command("editor.capture_screenshot", {}, timeout=60.0).get("data", {})
        image = read_inline_png(data.get("path", ""), CaptureInlineOptions(max_width=SCREENSHOT_DEFAULT_MAX_WIDTH))
    except (*_CONNECTION_ERRORS, UECommandError, InlineDeliveryError) as error:
        return {"screenshot_error": str(error)[:_MAX_ERROR_CHARS]}, None
    content = ImageContent(type="image", data=base64.b64encode(image.data).decode("ascii"), mimeType="image/png")
    return {"screenshot": data["path"]}, content


def _failure(data: dict, steps: list[dict]) -> dict:
    """The step that failed, or the one the budget did not reach."""
    results = data.get("results", [])
    index = data.get("failed_index", len(results))
    entry = results[index] if index < len(results) else {}
    step = steps[index] if index < len(steps) else {}
    failure = {
        "failed_step": index,
        "command": str(entry.get("command") or step.get("command", "qa.wait_for"))[:_MAX_NAME_CHARS],
        "params": _bounded(step.get("wait", step.get("params", {}))),
        "error_code": entry.get("error_code", "TIMEOUT" if data.get("timed_out") else "UNKNOWN"),
        "error_message": str(entry.get(
            "error_message", "The run_steps budget elapsed before this step ran; see timeout_seconds"
        ))[:_MAX_FIELD_CHARS],
    }
    if "data" in entry:
        failure["state"] = _bounded(entry["data"])
    if "details" in entry:
        failure["details"] = _bounded(entry["details"])
    return failure


def _teardown(connection, steps: list[dict]) -> dict:
    """Run every teardown step; report the ones that failed."""
    if not steps:
        return {}
    try:
        data = _run_chain(connection, steps, stop_on_error=False)
    except (UECommandError, *_CONNECTION_ERRORS) as error:
        return {"teardown_errors": [f"teardown: {error}"[:_MAX_ERROR_CHARS]]}
    errors = [
        f"teardown[{entry.get('index')}] {entry.get('command')}: "
        f"{entry.get('error_code')} {entry.get('error_message')}"[:_MAX_ERROR_CHARS]
        for entry in data.get("results", [])
        if not entry.get("success")
    ]
    if data.get("timed_out"):
        errors.append("teardown: its time budget elapsed")
    if not errors:
        return {}
    listed: dict = {"teardown_errors": errors[:_MAX_ERRORS]}
    if len(errors) > _MAX_ERRORS:
        listed["teardown_errors_truncated"] = True
    return listed


def run_scenario(
    connection, name: str, steps: list[dict] | None, params: dict | None, verbose: bool
) -> Any:
    try:
        if steps is None:
            scenario = scenarios.load(name, params)
        elif params:
            raise scenarios.ScenarioError("params apply to a saved scenario; omit steps to run one.")
        else:
            scenario = scenarios.Scenario(scenarios.check_steps(steps, "steps"))
    except scenarios.ScenarioError as error:
        return _refused(error.code, error.message)
    refusal = run_steps_refusal(scenario.steps + scenario.teardown, "a scenario")
    if refusal:
        return _refused("INVALID_OPERATION", refusal)

    cursor = _log_cursor(connection)
    try:
        data = _run_chain(connection, scenario.steps, timeout_seconds=scenario.timeout_seconds)
    except UECommandNotDispatchedError as error:
        return _refused(CONNECTION_ERROR_CODE, f"The scenario was not sent; it is safe to retry. {error}")
    except UECommandError as error:
        # The chain was refused, at the start or midway (a breakpoint hit), so no teardown is sent.
        return json.dumps(canonical_failure(
            error.code,
            f"{error.message} No teardown was sent; steps may have run, so check the editor state.",
            error.details,
        ))
    except ConnectionError as error:
        return _refused(
            "UNKNOWN_OUTCOME",
            "The scenario was sent but its reply was lost, so steps may have run and no teardown was "
            f"sent. Check the editor state before running it again. {error}",
        )

    passed = bool(data.get("succeeded"))
    payload: dict = {"scenario": name[:_MAX_NAME_CHARS], "passed": passed}
    image = None
    if passed:
        payload.update(steps=data.get("count"), ms=round(data.get("total_timing_ms", 0)))
    else:
        payload.update(_failure(data, scenario.steps))
        payload.update(_new_errors(connection, cursor))
        shot, image = _screenshot(connection)
        payload.update(shot)
    if verbose:
        payload.update(_results(data.get("results", [])))
    payload.update(_teardown(connection, scenario.teardown))

    text = format_response(_fit(payload), "scenario_compose")
    if image is None:
        return text
    return CallToolResult(content=[TextContent(type="text", text=text), image], isError=False)


def register_scenario_compose_tools(mcp, connection) -> None:
    """Register the scenario tool under its explicit name."""

    @mcp.tool(
        name="scenario_compose",
        description=(
            "COMPOSITE tool — run a check in one call and get pass or fail; use it instead of re-sending "
            "steps or writing playtest scripts. Runs saved .cortex/scenarios/<scenario_name>.json with "
            "params, or inline steps (run_steps steps). Wiki page: scenarios.\n"
        ),
    )
    def scenario_compose(
        scenario_name: str,
        steps: list[dict] | None = None,
        params: dict | None = None,
        verbose: bool = False,
    ) -> str:
        return run_scenario(connection, scenario_name, steps, params, verbose)
