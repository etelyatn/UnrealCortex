"""Pre-dispatch boundary for graph.apply_text pagination and one-shot real applies."""

from __future__ import annotations

import json
from typing import Any

from .response import compact_json, format_response
from .tcp_client import UECommandError, UECommandNotDispatchedError
from .tool_output import CONNECTION_ERROR_CODE, canonical_failure

_GRAPH_TEXT_COMMAND = "graph.apply_text"


def reject_apply_text_pagination(request: dict[str, Any]) -> str | None:
    fields = [key for key in ("limit", "cursor", "offset", "page") if key in request]
    if fields:
        return (
            "Pagination parameters (" + ", ".join(fields)
            + ") are not supported on graph.apply_text."
        )
    return None


def _native_error(exc: UECommandError, request: dict[str, Any]) -> str:
    payload = canonical_failure(exc.code, exc.message, exc.details)
    payload["_command"] = exc.command
    return format_response(
        payload,
        "ue_command_error",
        qualified_command=_GRAPH_TEXT_COMMAND,
        request_params=request,
    )


def _connection_error(exc: ConnectionError) -> str:
    return json.dumps(canonical_failure(CONNECTION_ERROR_CODE, str(exc)))


def _unknown_outcome(exc: ConnectionError, request: dict[str, Any]) -> str:
    payload = canonical_failure(
        "UNKNOWN_OUTCOME",
        (
            "The apply_text request was dispatched but its outcome is unknown. "
            "Reconcile by exporting the graph or inspecting asset state before any retry. "
            + str(exc)
        ),
        {
            "_command": _GRAPH_TEXT_COMMAND,
            "reconciliation_required": True,
            "_reconciliation_guidance": (
                "Read back graph state with graph.export_text before any retry; "
                "native execution may have changed the asset."
            ),
        },
    )
    payload["_command"] = _GRAPH_TEXT_COMMAND
    if isinstance(request.get("asset_path"), str):
        payload["asset_path"] = request["asset_path"]
    return compact_json(payload)


def dispatch_graph_apply_text(
    connection,
    request: dict[str, Any],
    *,
    tool_name: str = "graph_cmd",
) -> str:
    pagination_error = reject_apply_text_pagination(request)
    if pagination_error:
        return json.dumps(canonical_failure("INVALID_FIELD", pagination_error))

    applying = request.get("dry_run") is False
    if not applying:
        try:
            response = connection.send_command(_GRAPH_TEXT_COMMAND, request)
        except UECommandError as exc:
            return _native_error(exc, request)
        except ConnectionError as exc:
            return _connection_error(exc)
        return format_response(
            response.get("data", {}),
            tool_name,
            qualified_command=_GRAPH_TEXT_COMMAND,
            request_params=request,
        )

    try:
        result = connection.send_command_once(_GRAPH_TEXT_COMMAND, request)
    except UECommandNotDispatchedError as exc:
        return _connection_error(exc)
    except UECommandError as exc:
        return _native_error(exc, request)
    except ConnectionError as exc:
        return _unknown_outcome(exc, request)
    return format_response(
        result.get("data", {}),
        tool_name,
        qualified_command=_GRAPH_TEXT_COMMAND,
        request_params=request,
    )
