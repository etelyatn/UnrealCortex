"""Consolidated domain router tools."""

from __future__ import annotations

import json
import logging
import math
from typing import Annotated, Any, Callable

from mcp.server.fastmcp.utilities.func_metadata import ArgModelBase
from pydantic import ConfigDict, WithJsonSchema, create_model

from cortex_mcp.capabilities import CORE_DOMAINS
from cortex_mcp.editor_capture import (
    CAPTURE_COMMANDS as EDITOR_CAPTURE_COMMANDS,
    CaptureOptionError,
    InlineDeliveryError,
    build_inline_capture_result,
    inline_delivery_failure,
    split_capture_params,
)
from cortex_mcp import wiki
from cortex_mcp.capability_index import (
    COMMANDS_PAGE,
    INDEX_FORMATS,
    INDEX_PARAMS,
    LIVE_READ_TTL,
    available_domains,
    build_payload,
    load_capability_document,
)
from cortex_mcp.graph_patch_boundary import dispatch_graph_apply_patch
from cortex_mcp.graph_text_boundary import dispatch_graph_apply_text
from cortex_mcp.pagination import PaginationCache, decode_cursor, encode_cursor
from cortex_mcp.replay_boundary import _finalize, dispatch_replay_command
from cortex_mcp.response import (
    ANIMATION_AUTHORING_COMMANDS,
    MAX_RESPONSE_CHARS,
    TAG_AUTHORING_QUALIFIED_COMMANDS,
    bound_tag_authoring_data,
    compact_json,
    format_native_page,
    format_object_call_outcome,
    format_response,
    format_validate_assets_fix_outcome,
)
from cortex_mcp.schema_generator import (
    SCHEMA_VERSION,
    get_schema_dir,
    read_meta_from_file,
    read_schema_metadata,
)
from cortex_mcp.tcp_client import (
    CACHED_READ_COMMANDS,
    _discover_all_editors,
    _is_editor_alive,
    connected_editor_info,
)
from cortex_mcp.tcp_client import CALL_TIMEOUT, UECommandError, UECommandNotDispatchedError
from cortex_mcp.tool_output import CONNECTION_ERROR_CODE, canonical_failure, strip_schema_titles


logger = logging.getLogger(__name__)
_TTL_CATALOG = 600
_CACHED_READ_TTL = 300

# Deferred editor commands answer after the native work completes, which can outlast the 60 s default
# socket window: wait_ready waits up to its own `timeout` (default 120 s); live_coding_compile blocks the
# editor until the patch is built (native transport bound 1800 s). compile_all and export_class_instances
# are synchronous natively and scale with the project (a 829-Blueprint compile_all measured 177 s), so
# they get a long fixed window; the whole-project reads export_migration_analysis, export_dependency_graph,
# find_duplicate_graphs and find_name_lookups load every Blueprint of their prefixes and share it;
# find_interface_implementers and find_type_usages load every Blueprint that implements or references the type;
# data.plan_type_replacement classifies the referencers of a user type and exports a baseline of every affected
# DataTable/DataAsset, and data.verify_type_replacement loads, compiles, diffs and optionally resaves all of them.
# statetree.replace_node and anim.rebind_function compile (and on failure recompile) the tree or AnimBP they migrate,
# which scales with the asset; statetree.get_runtime_state reads the running PIE world, so it gets the same window.
# anim.sample_runtime_pose samples a PIE pose over game time and answers when done or when its own real-time
# budget `timeout_seconds` (default 60 s) is spent. editor.capture_stats and the editor perf captures
# (get_frame_timing, capture_gpu, csv_profile) answer after their frames/seconds or their own
# `timeout_seconds` deadline (default 30 s); editor.trace_stop waits for the writer flush (default 15 s).
_WAIT_READY_DEFAULT_SECONDS = 120.0
_SAMPLE_RUNTIME_POSE_DEFAULT_SECONDS = 60.0
_CAPTURE_STATS_DEFAULT_SECONDS = 30.0
_PERF_CAPTURE_DEFAULT_SECONDS = 30.0
_TRACE_STOP_DEFAULT_SECONDS = 15.0
_WAIT_FOR_TRANSITIONS_DEFAULT_SECONDS = 5.0
_NIAGARA_COMPILE_DEFAULT_SECONDS = 60.0
_DEFERRED_TIMEOUT_MARGIN = 30.0
_LIVE_CODING_COMPILE_WINDOW = 1830.0
_LONG_SYNCHRONOUS_WINDOW = 1800.0
_LONG_SYNCHRONOUS_COMMANDS = frozenset({
    "anim.rebind_function",
    "data.plan_type_replacement",
    "data.verify_type_replacement",
    "blueprint.compile_all",
    "blueprint.export_migration_analysis",
    "level.export_class_instances",
    "material.compile",
    "reflect.export_dependency_graph",
    "reflect.find_duplicate_graphs",
    "reflect.find_interface_implementers",
    "reflect.find_name_lookups",
    "reflect.find_type_usages",
    "statetree.get_runtime_state",
    "statetree.replace_node",
})


def _dispatch_timeout(qualified: str, params: dict) -> float | None:
    """Per-command receive window in seconds, or None to keep the connection default."""
    if qualified == "editor.live_coding_compile":
        return _LIVE_CODING_COMPILE_WINDOW
    if qualified in _LONG_SYNCHRONOUS_COMMANDS:
        return _LONG_SYNCHRONOUS_WINDOW
    if qualified == "material.get_statistics" and params.get("compile") is True:
        # A synchronous preview compile waits on the shader compiler; a cold DDC pass can exceed
        # the default receive window while the editor is still working.
        return _LONG_SYNCHRONOUS_WINDOW
    if qualified == "editor.wait_ready":
        # `timeout_s` is the wrapper's receive-window name; callers who put it inside params mean the
        # same readiness budget as `timeout` (#305).
        budget = params.get("timeout")
        if budget is None:
            budget = params.get("timeout_s")
        return _requested_seconds(budget, _WAIT_READY_DEFAULT_SECONDS) + _DEFERRED_TIMEOUT_MARGIN
    if qualified == "anim.sample_runtime_pose":
        return (
            _requested_seconds(params.get("timeout_seconds"), _SAMPLE_RUNTIME_POSE_DEFAULT_SECONDS)
            + _DEFERRED_TIMEOUT_MARGIN
        )
    if qualified == "editor.capture_stats":
        return (
            _requested_seconds(params.get("timeout_seconds"), _CAPTURE_STATS_DEFAULT_SECONDS)
            + _DEFERRED_TIMEOUT_MARGIN
        )
    if qualified in {"editor.get_frame_timing", "editor.capture_gpu", "editor.csv_profile"}:
        return (
            _requested_seconds(params.get("timeout_seconds"), _PERF_CAPTURE_DEFAULT_SECONDS)
            + _DEFERRED_TIMEOUT_MARGIN
        )
    if qualified == "editor.trace_stop":
        return (
            _requested_seconds(params.get("timeout_seconds"), _TRACE_STOP_DEFAULT_SECONDS)
            + _DEFERRED_TIMEOUT_MARGIN
        )
    if qualified == "niagara.compile" and params.get("wait") is not False:
        # niagara.compile is deferred: the editor answers after the engine compile or its own
        # `timeout_seconds` budget (default 60, max 600), so the socket cannot use the 60 s default.
        return (
            _requested_seconds(params.get("timeout_seconds"), _NIAGARA_COMPILE_DEFAULT_SECONDS)
            + _DEFERRED_TIMEOUT_MARGIN
        )
    if qualified == "umg.record_live_widgets":
        # Answers after the recording window; a missing or malformed duration is refused natively first.
        duration = params.get("duration")
        if isinstance(duration, bool) or not isinstance(duration, (int, float)) or not math.isfinite(duration) or duration <= 0:
            return None
        return float(duration) + _DEFERRED_TIMEOUT_MARGIN
    if qualified in {"umg.get_live_widgets", "umg.snapshot_live_widgets"} and params.get("wait_for_transitions") is True:
        return (
            _requested_seconds(params.get("transition_timeout"), _WAIT_FOR_TRANSITIONS_DEFAULT_SECONDS)
            + _DEFERRED_TIMEOUT_MARGIN
        )
    return None


def _requested_seconds(requested: Any, default: float) -> float:
    """A caller-requested deferred budget, or the command default when it is not a finite non-negative number."""
    if (
        isinstance(requested, bool)
        or not isinstance(requested, (int, float))
        or not math.isfinite(requested)
        or requested < 0
    ):
        return default
    return float(requested)


_pagination_cache = PaginationCache(max_entries=16, ttl_seconds=600.0)
# The connection owns which cached reads a write invalidates; router dispatch only reuses the set.
_CACHED_READ_COMMANDS = CACHED_READ_COMMANDS


# Native-owned reads consume limit/offset themselves. Their window is authoritative: a native
# limit above the Python cache maximum, or the native limit=0 "unlimited" sentinel, is forwarded
# unchanged and never reinterpreted as a Python pagination request. No Python cursor is ever added
# to a native page, and an oversized native page refuses instead of being shortened.
NATIVE_LIMIT_COMMANDS = frozenset({
    ("ai", "list_queries"),
    ("ai", "list_trees"),
    ("data", "query_datatable"),
    ("data", "search_datatable_content"),
    ("data", "search_assets"),
    ("level", "list_actors"),
    ("object", "find"),
    ("reflect", "find_overrides"),
    ("reflect", "find_usages"),
    ("reflect", "get_dependencies"),
    ("reflect", "get_referencers"),
    ("reflect", "search"),
    ("statetree", "list_assets"),
    # get_node_bindings pages its own `nodes` (total/offset/limit/returned_count/has_more) and refuses a limit above 200 with
    # LIMIT_EXCEEDED; a shortened page would keep those native fields while omitting rows.
    ("statetree", "get_node_bindings"),
    ("editor", "list_cvars"),
    ("editor", "get_recent_logs"),
    ("anim", "list_assets"),
    ("gen", "list_jobs"),
    # umg.list_animation_bindings declares limit/offset, validates them in C++ and emits its own
    # next_offset/is_complete continuation, so it owns its page like the other native readers.
    ("umg", "list_animation_bindings"),
    ("customizable_object", "list_instances"),
    ("customizable_object", "get_instance"),
    ("customizable_object", "get_graph"),
    ("customizable_object", "get_job"),
    ("customizable_object", "list_node_types"),
    ("customizable_object", "list_parameters"),
    # Read-only and dry-run validate_assets pages are native-owned; real fix has its own one-shot
    # branch before this set (see make_router).
    ("core", "validate_assets"),
})

# Cache-owned unbounded reads: qualified read command -> the owner's primary array. Only simple
# unbounded arrays appear here, with identities verified in the owner source. Native-owned
# commands, mixed object/edge reads, hierarchical trees, catalogs and object reads never enter the
# mapping, so no read is guessed into cached pagination.
CACHED_PAGE_ARRAYS = {
    "data.list_datatables": "datatables",
    "data.list_data_assets": "data_assets",
    "data.list_curve_tables": "curve_tables",
    "data.list_string_tables": "string_tables",
    "data.list_gameplay_tags": "tags",
    "level.find_actors": "matches",
    "level.list_actor_classes": "classes",
    "level.list_component_classes": "classes",
    "graph.list_graphs": "graphs",
    "graph.search_nodes": "results",
    "graph.list_event_handlers": "nodes",
    "graph.find_event_handler": "nodes",
    "graph.find_function_calls": "nodes",
    "blueprint.list": "blueprints",
    "blueprint.list_scs_components": "components",
    "material.list_materials": "materials",
    "material.list_instances": "instances",
    "material.list_collections": "collections",
    "material.list_nodes": "nodes",
    # core.batch_query and core.run_steps execute once; their step results are the paged array.
    "core.batch_query": "results",
    "core.run_steps": "results",
}

_MAX_LIMIT = 200


def _validate_limit(limit) -> tuple[int | None, str | None]:
    """Validate and coerce the limit parameter. Returns (limit, error_json) — one is always None."""
    try:
        limit = int(limit)
    except (TypeError, ValueError):
        return None, json.dumps(canonical_failure(
            "INVALID_LIMIT", f"limit must be an integer between 1 and {_MAX_LIMIT}.",
        ))
    if limit < 1 or limit > _MAX_LIMIT:
        return None, json.dumps(canonical_failure(
            "INVALID_LIMIT", f"limit must be between 1 and {_MAX_LIMIT}.",
        ))
    return limit, None


_BATCH_QUERY_COMMAND = "core.batch_query"
_RUN_STEPS_COMMAND = "core.run_steps"
# Both execute once and page their step results from a snapshot.
_EXECUTE_ONCE_COMMANDS = frozenset({_BATCH_QUERY_COMMAND, _RUN_STEPS_COMMAND})
_RUN_STEPS_DEFAULT_SECONDS = 60.0


def _execute_once_noun(qualified: str) -> str:
    return "chain" if qualified == _RUN_STEPS_COMMAND else "batch"


def _cursor_expired(qualified: str | None = None) -> str:
    if qualified in _EXECUTE_ONCE_COMMANDS:
        # A batch is not a re-runnable read: its steps already executed (and may have changed state).
        noun = _execute_once_noun(qualified)
        message = (
            f"This {noun} already executed and its stored results are no longer available "
            f"(the snapshot expired or was evicted). Do NOT re-send the {noun}: that would execute its "
            "steps again. Check the editor state or run read-only queries to observe the outcome."
        )
    else:
        message = "Cached results have expired. Re-send the original command with 'limit' to start a new pagination sequence."
    return json.dumps(canonical_failure("CURSOR_EXPIRED", message))


def _invalid_cursor(message: str) -> str:
    return json.dumps(canonical_failure("INVALID_CURSOR", message))


def _cached_refusal(array_key: str) -> str:
    return compact_json(canonical_failure(
        "RESPONSE_TOO_LARGE",
        f"No entry of '{array_key}' fits the {MAX_RESPONSE_CHARS}-character response budget; "
        "the page was refused.",
        {
            "reader_complete": False,
            "_suggestion": "Reduce the per-entry fields, or query with a smaller scope.",
        },
    ))


def _batch_oversized_step_refusal(
    qualified: str,
    array_key: str,
    cache_key: str,
    offset: int,
    limit: int,
    total: int,
) -> str:
    """Refusal for one executed batch step that alone exceeds the budget.

    The batch already ran (its steps may have mutated state), so the refusal says so, names the
    snapshot and the oversized step, and carries a cursor positioned after that step so the
    remaining step results stay retrievable without re-executing anything.
    """
    noun = _execute_once_noun(qualified)
    snapshot_id = _pagination_cache.snapshot_id(cache_key)
    next_offset = offset + 1
    has_more = next_offset < total
    next_cursor = (
        encode_cursor(
            cache_key, next_offset, limit,
            command=qualified, array=array_key, snapshot_id=snapshot_id,
        )
        if has_more
        else None
    )
    return compact_json(canonical_failure(
        "RESPONSE_TOO_LARGE",
        f"{noun.capitalize()} step at index {offset} alone exceeds the {MAX_RESPONSE_CHARS}-character "
        f"response budget and was not returned. The {noun} already executed (its steps may have "
        "changed state); do not re-run it.",
        {
            "reader_complete": False,
            "snapshot_id": snapshot_id,
            "oversized_step_index": offset,
            "_pagination": {
                "returned": 0,
                "total": total,
                "has_more": has_more,
                "snapshot_id": snapshot_id,
                "next_cursor": next_cursor,
            },
            "_suggestion": (
                f"Call {qualified} with cursor=_pagination.next_cursor to read the remaining step "
                f"results from the stored snapshot; this never re-executes the {noun}."
                if has_more
                else f"No further step results remain in the snapshot; do not re-run the {noun}."
            ),
        },
    ))


def _format_cached_page(
    qualified: str,
    array_key: str,
    cache_key: str,
    offset: int,
    limit: int,
    page: list,
    total: int,
) -> str:
    """Emit the largest prefix of a cached page that fits the budget *including* its metadata.

    ``returned`` and the continuation are computed from the rows actually emitted, so a bounded
    page can never skip the rows it omitted. An exhausted snapshot (the offset is past the end) is
    a normal terminal empty page — zero rows, no continuation, verified against the real template
    budget — and a zero-row page never reports ``has_more``. An empty slice that is *not* exhausted
    (only reachable from a malformed cursor) refuses instead of claiming the read is complete, and
    if not even one row of a non-empty page fits it refuses likewise.
    """
    snapshot_id = _pagination_cache.snapshot_id(cache_key)
    if not page:
        if offset >= total:
            meta = {
                "returned": 0,
                "total": total,
                "has_more": False,
                "snapshot_id": snapshot_id,
                "next_cursor": None,
            }
            text = compact_json(_pagination_cache.rebuild_response(cache_key, [], meta))
            return text if len(text) <= MAX_RESPONSE_CHARS else _cached_refusal(array_key)
        return _cached_refusal(array_key)

    for count in range(len(page), 0, -1):
        next_offset = offset + count
        has_more = next_offset < total
        meta = {
            "returned": count,
            "total": total,
            "has_more": has_more,
            "snapshot_id": snapshot_id,
            "next_cursor": (
                encode_cursor(
                    cache_key, next_offset, limit,
                    command=qualified, array=array_key, snapshot_id=snapshot_id,
                )
                if has_more
                else None
            ),
        }
        text = compact_json(_pagination_cache.rebuild_response(cache_key, page[:count], meta))
        if len(text) <= MAX_RESPONSE_CHARS:
            return text
    if qualified in _EXECUTE_ONCE_COMMANDS:
        return _batch_oversized_step_refusal(qualified, array_key, cache_key, offset, limit, total)
    return _cached_refusal(array_key)


def _handle_cursor_request(cursor_token: str, qualified: str) -> str:
    """Handle a subsequent page for the cache-owned read ``qualified``.

    A cursor must agree with the route mapping **and** with the provenance stored for the snapshot
    it addresses: a token re-tagged for another read (or another array) refuses before anything is
    sliced, rebuilt or dispatched, so a foreign payload can never be returned through this read.
    """
    try:
        decoded = decode_cursor(cursor_token)
    except ValueError:
        return _invalid_cursor(
            "Cursor is malformed. Pass a cursor value returned from a previous response."
        )

    if decoded.get("command") != qualified or qualified not in CACHED_PAGE_ARRAYS:
        return _invalid_cursor(
            "Cursor does not belong to this read command. Start a new pagination sequence with 'limit'."
        )

    array_key = CACHED_PAGE_ARRAYS[qualified]
    key = decoded["key"]

    if decoded.get("snapshot_id") is None:
        return _invalid_cursor(
            "Cursor is malformed. Pass a cursor value returned from a previous response."
        )

    provenance = _pagination_cache.entry_provenance(key)
    if provenance is None:
        return _cursor_expired(qualified)
    stored_command, stored_array, stored_snapshot_id = provenance
    if (
        decoded.get("array") != array_key
        or stored_command != qualified
        or stored_array != array_key
        or decoded["snapshot_id"] != stored_snapshot_id
    ):
        return _invalid_cursor(
            "Cursor does not belong to this read command. Start a new pagination sequence with 'limit'."
        )

    offset = decoded["offset"]
    limit = decoded["limit"]  # embedded in cursor; re-validated against the minted contract
    if limit < 1 or limit > _MAX_LIMIT:
        return _invalid_cursor(
            "Cursor is malformed. Pass a cursor value returned from a previous response."
        )

    try:
        page, meta = _pagination_cache.get_page(key, offset, limit)
        return _format_cached_page(qualified, array_key, key, offset, limit, page, meta["total"])
    except KeyError:
        return _cursor_expired(qualified)


def _handle_limit_request(qualified: str, params: dict, limit: int, connection) -> str:
    """Handle the first page of a cache-owned read (or a re-request)."""
    # Strip limit/cursor from params sent to C++
    clean_params = {k: v for k, v in params.items() if k not in ("limit", "cursor")}
    array_key = CACHED_PAGE_ARRAYS[qualified]

    response = connection.send_command(qualified, clean_params)
    data = _response_data(response)

    full_list = data.get(array_key)
    if not isinstance(full_list, list):
        # The owner did not return its primary array: keep the read complete rather than guess.
        return format_response(
            data,
            f"{qualified.partition('.')[0]}_cmd",
            qualified_command=qualified,
            request_params=params,
            pages=True,
        )

    template = {k: v for k, v in data.items() if k != array_key}
    cache_key = _pagination_cache.store(qualified, clean_params, array_key, full_list, template)

    try:
        page, meta = _pagination_cache.get_page(cache_key, offset=0, limit=limit)
        return _format_cached_page(qualified, array_key, cache_key, 0, limit, page, meta["total"])
    except KeyError:
        return _cursor_expired(qualified)


def _serve_cached_first_page(qualified: str, data: dict, params: dict) -> str:
    """Serve an oversized cache-owned read without ``limit`` as page 1 plus a cursor.

    The read already executed, so its rows are snapshotted (mirroring ``core.batch_query``)
    instead of being truncated with a suggestion the caller must re-run the whole read to
    use. Page 1 is the largest page that fits the budget; ``next_cursor`` continuations
    retrieve the remaining rows from the snapshot without another native dispatch. A
    missing primary array never enters this path (the caller checks before dispatch).
    """
    array_key = CACHED_PAGE_ARRAYS[qualified]
    full_list = data.get(array_key)
    if not isinstance(full_list, list) or not full_list:
        return format_response(
            data,
            f"{qualified.partition('.')[0]}_cmd",
            qualified_command=qualified,
            request_params=params,
            pages=True,
        )

    template = {k: v for k, v in data.items() if k != array_key}
    clean_params = {k: v for k, v in params.items() if k not in ("limit", "cursor")}
    cache_key = _pagination_cache.store(qualified, clean_params, array_key, full_list, template)
    limit = min(len(full_list), _MAX_LIMIT)
    try:
        page, meta = _pagination_cache.get_page(cache_key, offset=0, limit=limit)
        text = _format_cached_page(qualified, array_key, cache_key, 0, limit, page, meta["total"])
    except KeyError:
        return _cursor_expired(qualified)
    if not _is_too_large_refusal(text):
        return text
    # The first row fits only without the continuation envelope. The generic truncation
    # returns the row with `_truncated` progress; a `limit` retry cannot help here because
    # every page carries the same envelope, so the hint names narrowing instead.
    return format_response(
        data,
        f"{qualified.partition('.')[0]}_cmd",
        qualified_command=qualified,
        request_params=params,
        pages=False,
    )


# Fields of the routed `detail="properties"` class view. Coverage/error metadata is not a
# presentation level: an unreadable CDO or a partial result must survive the projection.
_CLASS_DETAIL_PROPERTIES_FIELDS = frozenset({
    "name", "type", "parent", "module", "asset_path", "source_path",
    "blueprint_children_count", "interfaces", "properties", "components",
    "cdo_unavailable", "_message", "error", "error_code",
})


def _project_class_detail_properties(data: dict) -> dict:
    """Project a native full class_detail read down to the properties view (no functions)."""
    return {k: v for k, v in data.items() if k in _CLASS_DETAIL_PROPERTIES_FIELDS}


_EXECUTED_BATCH_NOTE = (
    "This batch already executed once (its steps may have changed state); do not re-run it. "
    "The page below holds the first step results; the remaining step results are available by "
    "calling core.batch_query with cursor=_pagination.next_cursor, which is served from the stored "
    "snapshot and never re-executes the batch."
)


def _is_too_large_refusal(text: str) -> bool:
    try:
        payload = json.loads(text)
    except ValueError:
        return False
    return isinstance(payload, dict) and payload.get("_error") == "RESPONSE_TOO_LARGE"


def _bound_batch_tag_authoring_results(data) -> None:
    """Bound oversized GameplayTag authoring step success or failure data in a batch."""
    results = data.get("results") if isinstance(data, dict) else None
    if not isinstance(results, list):
        return
    for entry in results:
        if not isinstance(entry, dict):
            continue
        if entry.get("command") not in TAG_AUTHORING_QUALIFIED_COMMANDS:
            continue
        if entry.get("success") is False:
            details = entry.get("details")
            pseudo = {
                "success": False,
                "_error": entry.get("error_code", "UNKNOWN"),
                "_message": entry.get("error_message", "Unknown error"),
            }
            if isinstance(details, dict):
                pseudo.update({k: v for k, v in details.items() if k not in ("success", "_error", "_message")})
            bounded = bound_tag_authoring_data(pseudo, max_chars=MAX_RESPONSE_CHARS - 2048)
            entry["error_code"] = bounded.get("_error", pseudo["_error"])
            entry["error_message"] = bounded.get("_message", pseudo["_message"])
            if isinstance(details, dict):
                entry["details"] = {
                    k: v for k, v in bounded.items() if k not in ("success", "_error", "_message")
                }
            continue
        step_data = entry.get("data")
        if isinstance(step_data, dict):
            entry["data"] = bound_tag_authoring_data(
                step_data, max_chars=MAX_RESPONSE_CHARS - 2048,
            )


def _batch_query(connection, route_params: dict) -> str:
    """core.batch_query: one native execution, optionally served as cached pages.

    With ``limit`` the single native ``batch`` result is snapshotted and its step results are paged
    from the cache; a ``cursor`` is served from that snapshot and never re-executes the batch (the
    steps may mutate). Without ``limit`` a response that fits is returned whole; an oversized one is
    never discarded or shortened: the executed results are snapshotted and the first page that fits
    is returned with a cursor and a note that the batch already ran.
    """
    qualified = _BATCH_QUERY_COMMAND
    cursor_token = route_params.get("cursor")
    if cursor_token is not None:
        return _handle_cursor_request(cursor_token, qualified)

    limit = None
    if route_params.get("limit") is not None:
        limit, error = _validate_limit(route_params["limit"])
        if error:
            return error

    commands = route_params.get("commands")
    if commands is None:
        commands = route_params.get("steps")
    if isinstance(commands, str):
        try:
            commands = json.loads(commands)
        except ValueError:
            return json.dumps(canonical_failure(
                "INVALID_FIELD",
                "commands must be a JSON array of step objects.",
            ))
    batch_params = {"commands": commands}
    for key in ("label", "stop_on_error", "rollback_on_error", "verify_rollback"):
        if key in route_params:
            batch_params[key] = route_params[key]
    if isinstance(commands, list) and any(
        isinstance(step, dict) and step.get("command") == "graph.apply_patch"
        for step in commands
    ):
        return json.dumps(canonical_failure(
            "INVALID_OPERATION",
            "graph.apply_patch is a standalone mutation and cannot run inside "
            "core_cmd(batch_query); call graph_cmd or blueprint_compose so the "
            "MCP prune response boundary can run before mutation.",
        ))
    if isinstance(commands, list) and any(
        isinstance(step, dict) and step.get("command") == "graph.apply_text"
        for step in commands
    ):
        return json.dumps(canonical_failure(
            "INVALID_OPERATION",
            "graph.apply_text is a standalone mutation and cannot run inside "
            "core_cmd(batch_query); call graph_cmd directly so the MCP one-shot "
            "boundary runs before mutation.",
        ))
    if _batch_contains_validate_assets_fix({"commands": commands}):
        return json.dumps(canonical_failure(
            "INVALID_OPERATION",
            "core.validate_assets with fix=true is a one-shot mutation and cannot run inside "
            "core_cmd(batch_query); call core_cmd validate_assets directly so the MCP one-shot "
            "boundary and bounded outcome formatter run before mutation.",
        ))

    response = connection.send_command("batch", batch_params)
    data = _response_data(response)
    return _format_executed_results(qualified, batch_params, data, limit, "batch_query")


def _format_executed_results(
    qualified: str, sent_params: dict, data, limit: int | None, format_name: str
) -> str:
    """Format an execute-once step result: whole when it fits, else paged from a stored snapshot."""
    _bound_batch_tag_authoring_results(data)
    array_key = CACHED_PAGE_ARRAYS[qualified]
    note = None
    results = data.get(array_key)
    if limit is None:
        # An oversized aggregate must page through the execute-once snapshot; generic formatting
        # may truncate the array prefix (dropping later applied steps) instead of refusing.
        if isinstance(results, list) and results and len(compact_json(data)) > MAX_RESPONSE_CHARS:
            limit = min(len(results), _MAX_LIMIT)
            note = _EXECUTED_BATCH_NOTE.replace(_BATCH_QUERY_COMMAND, qualified).replace(
                "batch", _execute_once_noun(qualified)
            )
        else:
            return format_response(data, format_name)
    if not isinstance(results, list):
        return format_response(data, format_name)
    template = {k: v for k, v in data.items() if k != array_key}
    if note is not None:
        template["_note"] = note
    cache_key = _pagination_cache.store(qualified, sent_params, array_key, results, template)
    try:
        page, meta = _pagination_cache.get_page(cache_key, offset=0, limit=limit)
        return _format_cached_page(qualified, array_key, cache_key, 0, limit, page, meta["total"])
    except KeyError:
        return _cursor_expired(qualified)


def _run_steps(connection, route_params: dict) -> str:
    """core.run_steps: dispatched once, never replayed (its steps may click or mutate)."""
    qualified = _RUN_STEPS_COMMAND
    cursor_token = route_params.get("cursor")
    if cursor_token is not None:
        return _handle_cursor_request(cursor_token, qualified)

    limit = None
    if route_params.get("limit") is not None:
        limit, error = _validate_limit(route_params["limit"])
        if error:
            return error

    steps = route_params.get("steps")
    if isinstance(steps, str):
        try:
            steps = json.loads(steps)
        except ValueError:
            steps = None
    if not isinstance(steps, list) or not steps:
        return json.dumps(canonical_failure(
            "INVALID_FIELD",
            "run_steps requires params.steps: a non-empty array of {command, params} or {wait} objects.",
        ))
    if any(
        isinstance(step, dict) and step.get("command") == "graph.apply_patch"
        for step in steps
    ):
        return json.dumps(canonical_failure(
            "INVALID_OPERATION",
            "graph.apply_patch is a standalone mutation and cannot run inside "
            "core_cmd(run_steps); call graph_cmd or blueprint_compose.",
        ))

    params = {
        key: value for key, value in route_params.items()
        if key not in ("limit", "cursor") and not key.startswith("_")
    }
    params["steps"] = steps
    window = (
        _requested_seconds(params.get("timeout_seconds"), _RUN_STEPS_DEFAULT_SECONDS)
        + _DEFERRED_TIMEOUT_MARGIN
    )
    try:
        response = connection.send_command_once("run_steps", params, timeout=window)
    except UECommandNotDispatchedError as exc:
        return json.dumps(canonical_failure(
            CONNECTION_ERROR_CODE, "run_steps was not dispatched; it is safe to retry. " + str(exc),
        ))
    except ConnectionError as exc:
        return json.dumps(canonical_failure(
            "UNKNOWN_OUTCOME",
            "run_steps was dispatched but its reply was lost, so some steps may have run. Do not "
            "re-send it before checking the editor state. " + str(exc),
        ))
    return _format_executed_results(qualified, params, _response_data(response), limit, "run_steps")


def _error_payload(code: str, message: str, details) -> dict:
    """Standard native error payload with non-reserved detail fields preserved."""
    return canonical_failure(code, message, details)


def _response_data(response) -> Any:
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


def _native_failure_payload(response) -> dict | None:
    """Convert a transport-returned native failure envelope into the standard error payload.

    EditorConnection raises UECommandError for failed commands; this keeps any non-raising
    failure envelope from being mistaken for absent data and reported as an empty success.
    """
    if not isinstance(response, dict) or response.get("success") is not False:
        return None
    error = response.get("error")
    if not isinstance(error, dict):
        error = {}
    return _error_payload(
        error.get("code", "UNKNOWN"),
        error.get("message", "Unknown error"),
        error.get("details"),
    )


def _format_ue_command_error(
    exc: UECommandError,
    command: str | None = None,
    *,
    qualified_command: str | None = None,
    request_params: dict | None = None,
) -> str:
    payload = _error_payload(exc.code, exc.message, exc.details)
    payload["_command"] = exc.command
    return format_response(
        payload,
        "ue_command_error",
        command=command,
        qualified_command=qualified_command or exc.command,
        request_params=request_params,
    )


_CANONICAL_ROUTER_SHAPE = {"command": "string", "params": "object"}


class _StrictRouterArguments(ArgModelBase):
    model_config = ConfigDict(arbitrary_types_allowed=True, extra="allow")

    def model_dump_one_level(self) -> dict[str, Any]:
        arguments = super().model_dump_one_level()
        arguments.update(self.model_extra or {})
        return arguments


def _invalid_invocation_shape(
    message: str, *, finalize: Callable[[Any], str] | None = None
) -> str:
    payload = canonical_failure(
        "INVALID_INVOCATION_SHAPE", message, {"canonical_shape": _CANONICAL_ROUTER_SHAPE}
    )
    if finalize is not None:
        return finalize(payload)
    return json.dumps(payload)


_ZERO_COMMAND_BATCH = "batch_query requires at least one command; zero-command batches are never successful."


def _batch_shape_error(params) -> str | None:
    """Refusal message for a batch without a usable command list, else None."""
    if not isinstance(params, dict):
        return _ZERO_COMMAND_BATCH
    if params.get("cursor") is not None:
        return None  # a cursor page is served from its snapshot and carries no commands
    commands = params.get("commands")
    if commands is None:
        commands = params.get("steps")
    if commands is None:
        return (
            "batch_query requires params.commands (array of {command, params}); 'steps' is also "
            f"accepted. Received keys: {sorted(params)}"
        )
    if not isinstance(commands, list) or len(commands) == 0:
        return _ZERO_COMMAND_BATCH
    return None


def _is_validate_assets_command(command) -> bool:
    """Case-insensitive match for native validate_assets spellings (Unreal accepts mixed case)."""
    return isinstance(command, str) and command.lower() in {
        "validate_assets",
        "core.validate_assets",
    }


def _batch_contains_validate_assets_fix(route_params: dict) -> bool:
    """True when a core batch carries a real validate_assets fix step (one-shot mutation)."""
    raw = route_params.get("commands")
    if raw is None:
        raw = route_params.get("steps")
    if isinstance(raw, str):
        try:
            raw = json.loads(raw)
        except (TypeError, ValueError):
            return False
    if not isinstance(raw, list):
        return False
    for step in raw:
        if not isinstance(step, dict):
            continue
        command = step.get("command")
        if not _is_validate_assets_command(command):
            continue
        params = step.get("params")
        if isinstance(params, dict) and params.get("fix") is True and params.get("dry_run") is not True:
            return True
    return False


def _batch_contains_graph_text_apply(route_params: dict) -> bool:
    """True when a core batch carries a graph.apply_text step."""
    raw = route_params.get("commands")
    if raw is None:
        raw = route_params.get("steps")
    if isinstance(raw, str):
        try:
            raw = json.loads(raw)
        except ValueError:
            return False
    if not isinstance(raw, list):
        return False
    return any(
        isinstance(step, dict) and step.get("command") == "graph.apply_text"
        for step in raw
    )


def _batch_contains_automation_run(route_params: dict) -> bool:
    """True when a core batch carries a one-shot automation.run_tests step."""
    commands = route_params.get("commands")
    if commands is None:
        commands = route_params.get("steps")
    if isinstance(commands, str):
        try:
            commands = json.loads(commands)
        except (TypeError, ValueError):
            return False
    if not isinstance(commands, list):
        return False
    return any(
        isinstance(step, dict) and step.get("command") == "automation.run_tests"
        for step in commands
    )


def _batch_contains_replay_start(route_params: dict) -> bool:
    """True when a core batch carries a one-shot replay start step.

    Replay start must be dispatched directly; a generic batch may retry, so the
    start is refused before any run/request is allocated (matching the native
    ``FCortexCommandRouter::IsInBatch`` denial).
    """
    commands = route_params.get("commands")
    if commands is None:
        commands = route_params.get("steps")
    if isinstance(commands, str):
        try:
            commands = json.loads(commands)
        except (TypeError, ValueError):
            return False
    if not isinstance(commands, list):
        return False
    return any(
        isinstance(step, dict) and step.get("command") == "replay.start_replay"
        for step in commands
    )


_TIMEOUT_S_RANGE = (1.0, 3600.0)
_TIMEOUT_S_SCHEMA = {
    "type": "number",
    "description": "Per-call editor wait seconds (1-3600); overrides the command default window.",
}


def strict_router_tool(router, domain: str) -> Callable[..., str]:
    """Wrap a domain router with the strict {command, params} envelope contract."""

    # Replay owns a 39,000-byte encoded-UTF-8 budget for every reply path, including
    # pre-dispatch envelope rejections that never reach dispatch_replay_command.
    envelope_finalize = _finalize if domain == "replay" else None

    def reject(message: str) -> str:
        return _invalid_invocation_shape(message, finalize=envelope_finalize)

    def wrapped(command: str, params: dict | None = None, timeout_s: Any = None, **_extra) -> str:
        if _extra:
            return reject(
                f"Malformed {domain}_cmd envelope: unexpected top-level operation fields "
                f"{sorted(_extra)}. Pass all operation fields inside the params object."
            )
        if params is not None and not isinstance(params, dict):
            return reject(
                f"Malformed {domain}_cmd envelope: params must be an object, got {type(params).__name__}."
            )
        if timeout_s is not None and (
            isinstance(timeout_s, bool)
            or not isinstance(timeout_s, (int, float))
            or (isinstance(timeout_s, float) and not math.isfinite(timeout_s))
            or timeout_s <= 0
        ):
            return reject(
                f"Malformed {domain}_cmd envelope: timeout_s must be a positive number of seconds, "
                f"got {timeout_s!r}."
            )
        if domain == "core" and command in {"batch_query", "batch"}:
            shape_error = _batch_shape_error(params)
            if shape_error is not None:
                return reject(shape_error)
        if timeout_s is None:
            return router(command, params)
        low, high = _TIMEOUT_S_RANGE
        # Clamp before converting: a huge JSON integer does not fit a float.
        token = CALL_TIMEOUT.set(float(min(max(timeout_s, low), high)))
        try:
            return router(command, params)
        finally:
            CALL_TIMEOUT.reset(token)

    wrapped.__name__ = f"{domain}_cmd"
    wrapped.__doc__ = router.__doc__
    return wrapped


def make_router(domain: str, connection, docstring: str) -> Callable[[str, dict | None], str]:
    """Create a single router tool function for a domain."""

    def router(command: str, params: dict | None = None) -> str:
        route_params = params or {}
        command_key = command.lower() if isinstance(command, str) else command
        qualified = _qualify_command(domain, command)
        container = (
            "core_cmd(run_steps)" if command == "run_steps" else "core_cmd(batch/batch_query)"
        )
        record_tool = getattr(connection, "record_tool_invocation", None)
        if callable(record_tool):
            record_tool(
                f"{domain}_cmd",
                qualified,
                parallel=bool(route_params.get("_telemetry_parallel")),
            )

        try:
            # Replay start must be dispatched directly; refuse it inside a core batch before sending.
            if (
                domain == "core"
                and command in {"batch", "batch_query", "run_steps"}
                and _batch_contains_replay_start(route_params)
            ):
                return json.dumps(canonical_failure(
                    "INVALID_OPERATION",
                    "replay.start_replay is a one-shot operation and cannot run inside "
                    f"{container}; call replay_cmd directly so the MCP "
                    "one-shot boundary runs before dispatch.",
                ))
            if (
                domain == "core"
                and command in {"batch", "batch_query", "run_steps"}
                and _batch_contains_automation_run(route_params)
            ):
                return json.dumps(canonical_failure(
                    "INVALID_OPERATION",
                    "automation.run_tests is a one-shot operation and cannot run inside "
                    f"{container}; call automation_cmd directly so dispatch "
                    "is never replayed.",
                ))
            if (
                domain == "core"
                and command in {"batch", "batch_query", "run_steps"}
                and _batch_contains_graph_text_apply(route_params)
            ):
                return json.dumps(canonical_failure(
                    "INVALID_OPERATION",
                    "graph.apply_text is a standalone mutation and cannot run inside "
                    f"{container}; call graph_cmd directly so the MCP "
                    "one-shot boundary runs before mutation.",
                ))
            if (
                domain == "core"
                and command in {"batch", "batch_query", "run_steps"}
                and _batch_contains_validate_assets_fix(route_params)
            ):
                return json.dumps(canonical_failure(
                    "INVALID_OPERATION",
                    "core.validate_assets with fix=true is a one-shot mutation and cannot run inside "
                    f"{container}; call core_cmd validate_assets directly so the MCP "
                    "one-shot boundary and bounded outcome formatter run before mutation.",
                ))

            # Handle core special commands first (no pagination for these)
            if domain == "core":
                if command == "switch_editor":
                    return _switch_editor(connection, route_params)
                if command == "schema_status":
                    return _schema_status()
                if command == "get_status":
                    return _get_status(connection)
                if command == "get_data_catalog":
                    response = connection.send_command_cached(
                        "data.get_data_catalog",
                        route_params,
                        ttl=_TTL_CATALOG,
                    )
                    return format_response(
                        _response_data(response),
                        "get_data_catalog",
                        qualified_command="get_data_catalog",
                        request_params=route_params,
                    )
                if command == "get_capabilities":
                    return _get_capabilities(connection, route_params)
                if command == "capabilities":
                    return _capabilities(connection, route_params)
                if command in {"batch_query", "batch"}:
                    return _batch_query(connection, route_params)
                if command == "run_steps":
                    return _run_steps(connection, route_params)

            if domain == "automation":
                if command_key == "run_tests":
                    try:
                        response = connection.send_command_once(qualified, route_params)
                    except UECommandNotDispatchedError as exc:
                        return json.dumps(canonical_failure(
                            "CONNECTION_ERROR",
                            "automation.run_tests was not dispatched; it is safe to retry. " + str(exc),
                        ))
                    except UECommandError as exc:
                        return _format_ue_command_error(
                            exc,
                            command=command,
                            qualified_command=qualified,
                            request_params=route_params,
                        )
                    except ConnectionError as exc:
                        return json.dumps(canonical_failure(
                            "UNKNOWN_OUTCOME",
                            "automation.run_tests was dispatched but its reply was lost. Do not re-run "
                            "without a job_id; recover with automation.get_run using your chosen job_id "
                            "or list_reports. " + str(exc),
                        ))
                    failure = _native_failure_payload(response)
                    if failure is not None:
                        return format_response(
                            failure,
                            "ue_command_error",
                            command=command,
                            qualified_command=qualified,
                            request_params=route_params,
                        )
                    return format_response(
                        _response_data(response),
                        f"{domain}_cmd",
                        qualified_command=qualified,
                        request_params=route_params,
                    )
                try:
                    response = connection.send_command(qualified, route_params)
                except UECommandError as exc:
                    return _format_ue_command_error(
                        exc,
                        command=command,
                        qualified_command=qualified,
                        request_params=route_params,
                    )
                except ConnectionError as exc:
                    return json.dumps(canonical_failure(CONNECTION_ERROR_CODE, str(exc)))
                failure = _native_failure_payload(response)
                if failure is not None:
                    return format_response(
                        failure,
                        "ue_command_error",
                        command=command,
                        qualified_command=qualified,
                        request_params=route_params,
                    )
                data = _response_data(response)
                if command_key in {"list_tests", "get_run"}:
                    return format_native_page(data, qualified, route_params)
                return format_response(
                    data,
                    f"{domain}_cmd",
                    qualified_command=qualified,
                    request_params=route_params,
                )

            if domain == "graph" and command == "apply_patch":
                return dispatch_graph_apply_patch(
                    connection,
                    route_params,
                    tool_name="graph_cmd",
                )
            if domain == "graph" and command == "apply_text":
                return dispatch_graph_apply_text(
                    connection,
                    route_params,
                    tool_name="graph_cmd",
                )

            # Replay: validate and dispatch before the generic cursor/cache shortcuts.
            if domain == "replay":
                return dispatch_replay_command(connection, command, route_params)

            # Property-binding reads/writes must never be interpreted as cached pagination.
            property_binding_write = domain == "umg" and command == "set_property_binding"
            property_binding_read_command = domain == "umg" and command in {"get_tree", "get_widget"}
            if (
                property_binding_read_command
                and "include_property_bindings" in route_params
                and not isinstance(route_params["include_property_bindings"], bool)
            ):
                return json.dumps(canonical_failure(
                    "INVALID_FIELD", "include_property_bindings must be boolean."
                ))
            property_binding_read = (
                property_binding_read_command
                and route_params.get("include_property_bindings") is True
            )
            if property_binding_write or property_binding_read:
                if any(key in route_params for key in ("limit", "cursor", "offset")):
                    return json.dumps(canonical_failure(
                        "INVALID_FIELD",
                        "Pagination fields are unsupported for property binding operations.",
                    ))
                response = connection.send_command(qualified, route_params)
                return format_response(
                    _response_data(response),
                    f"{domain}_cmd",
                    qualified_command=qualified,
                    request_params=route_params,
                )

            # Animation authoring writes dispatch directly: any supplied cursor/limit/offset
            # field refuses before generic cached pagination, and native failures are
            # propagated instead of being reported as an empty success.
            if domain == "umg" and command in ANIMATION_AUTHORING_COMMANDS:
                if any(key in route_params for key in ("limit", "cursor", "offset")):
                    return json.dumps(canonical_failure(
                        "INVALID_FIELD", "Pagination fields are unsupported for animation authoring."
                    ))
                response = connection.send_command(qualified, route_params)
                failure = _native_failure_payload(response)
                if failure is not None:
                    return format_response(failure, "ue_command_error", command=command)
                return format_response(_response_data(response), f"{domain}_cmd", command=command)

            # UMG animation binding inspection and guarded removal
            if domain == "umg" and command in {"remove_animation_binding", "list_animation_bindings"}:
                if command == "remove_animation_binding":
                    if any(route_params.get(k) is not None for k in ("limit", "cursor", "offset")):
                        return json.dumps(canonical_failure(
                            "INVALID_FIELD",
                            "Pagination parameters (limit, cursor, offset) are not supported on remove_animation_binding.",
                        ))
                    detail = False
                else:
                    if (
                        "include_track_content" in route_params
                        and not isinstance(route_params["include_track_content"], bool)
                    ):
                        return json.dumps(canonical_failure(
                            "INVALID_FIELD", "include_track_content must be boolean."
                        ))
                    detail = route_params.get("include_track_content") is True
                    if route_params.get("cursor") is not None:
                        return _invalid_cursor(
                            f"cursor is unsupported for native-owned {qualified}; "
                            "pass native limit/offset instead."
                        )
                response = connection.send_command(qualified, route_params)
                failure = _native_failure_payload(response)
                if failure is not None:
                    return format_response(failure, "ue_command_error", command=command)
                if command == "list_animation_bindings" and not detail:
                    # A summary read is a native-owned page: its continuation was computed for the
                    # whole page, so it is complete-or-refuse rather than shortened here.
                    return format_native_page(_response_data(response), qualified, route_params)
                return format_response(
                    _response_data(response),
                    f"{domain}_cmd",
                    command=command,
                    detail=detail,
                )

            # object.call runs a gameplay function: never replay it after dispatch, and never turn
            # its executed outcome into a size refusal.
            if domain == "object" and command_key == "call":
                try:
                    response = connection.send_command_once(qualified, route_params)
                except UECommandNotDispatchedError as exc:
                    return json.dumps(canonical_failure(
                        "CONNECTION_ERROR",
                        "object.call was not dispatched; it is safe to retry. " + str(exc),
                    ))
                except UECommandError as exc:
                    return _format_ue_command_error(
                        exc,
                        command=command,
                        qualified_command=qualified,
                        request_params=route_params,
                    )
                except ConnectionError as exc:
                    return json.dumps(canonical_failure(
                        "UNKNOWN_OUTCOME",
                        "object.call was dispatched but its reply was lost, so the function may have "
                        "run. Do not re-run it before reading the state it changes. " + str(exc),
                    ))
                failure = _native_failure_payload(response)
                if failure is not None:
                    return format_response(
                        failure,
                        "ue_command_error",
                        command=command,
                        qualified_command=qualified,
                        request_params=route_params,
                    )
                return format_object_call_outcome(_response_data(response))

            # A real validate_assets fix is a one-shot mutation: never replay after dispatch, and
            # never replace its applied outcome with the read-page refusal/retry advice. Its
            # read-only forms (fix=false or dry_run=true) stay in NATIVE_LIMIT_COMMANDS below.
            if (
                domain == "core"
                and command_key == "validate_assets"
                and route_params.get("fix") is True
                and route_params.get("dry_run") is not True
            ):
                if "cursor" in route_params:
                    return _invalid_cursor(
                        "cursor is unsupported for native-owned core.validate_assets; "
                        "pass native limit/offset instead."
                    )
                try:
                    response = connection.send_command_once(qualified, route_params)
                except UECommandNotDispatchedError as exc:
                    return json.dumps(canonical_failure(
                        "CONNECTION_ERROR",
                        "core.validate_assets fix was not dispatched; no fixes were applied and the "
                        "command is safe to retry. " + str(exc),
                    ))
                except UECommandError as exc:
                    return _format_ue_command_error(
                        exc,
                        command=command,
                        qualified_command=qualified,
                        request_params=route_params,
                    )
                except ConnectionError as exc:
                    return json.dumps(canonical_failure(
                        "UNKNOWN_OUTCOME",
                        "core.validate_assets fix was dispatched but its outcome is unknown. Do not "
                        "re-run with fix=true; reconcile with core.list_dirty_packages and "
                        "core.validate_assets(fix=false). " + str(exc),
                    ))
                return format_validate_assets_fix_outcome(_response_data(response))

            # Native-owned pagination: the native window/selector is authoritative. A Python
            # cursor is unsupported for these reads and refuses before dispatch, and an oversized
            # native page is complete-or-refuse instead of being shortened.
            if (domain, command_key) in NATIVE_LIMIT_COMMANDS:
                if "cursor" in route_params:
                    # object.find has a limit but no offset.
                    window = "limit" if qualified == "object.find" else "limit/offset"
                    return _invalid_cursor(
                        f"cursor is unsupported for native-owned {qualified}; "
                        f"pass native {window} instead."
                    )
                response = connection.send_command(qualified, route_params)
                failure = _native_failure_payload(response)
                if failure is not None:
                    return format_response(
                        failure,
                        "ue_command_error",
                        command=command,
                        qualified_command=qualified,
                        request_params=route_params,
                    )
                return format_native_page(_response_data(response), qualified, route_params)

            # Cache-owned pagination only: a cursor means the read's primary array is explicit, so
            # any other read refuses before dispatch instead of returning an unrelated page.
            cursor_token = route_params.get("cursor")

            if cursor_token is not None:
                return _handle_cursor_request(cursor_token, qualified)

            # Check for limit (first page)
            limit_param = route_params.get("limit")
            if limit_param is not None:
                limit, error = _validate_limit(limit_param)
                if error:
                    return error
                if qualified in CACHED_PAGE_ARRAYS:
                    return _handle_limit_request(qualified, route_params, limit, connection)
                # Not a Python page owner: keep the parameter. Dropping it here would silently
                # discard what the caller sent and hide an undeclared `limit` from the native
                # declared-contract validator that exists to refuse it.

            # No pagination — normal dispatch. A cache-owned read that overflows without
            # `limit` is snapshotted and served as page 1 plus a cursor rather than truncated.
            pages = qualified in CACHED_PAGE_ARRAYS
            if (domain, command) in _CACHED_READ_COMMANDS:
                response = connection.send_command_cached(
                    qualified,
                    route_params,
                    ttl=_CACHED_READ_TTL,
                )
                data = _response_data(response)
                if pages and len(compact_json(data)) > MAX_RESPONSE_CHARS:
                    return _serve_cached_first_page(qualified, data, route_params)
                return format_response(
                    data,
                    f"{domain}_cmd",
                    qualified_command=qualified,
                    request_params=route_params,
                    pages=pages,
                )
            # The routed class-detail read keeps the former wrapper's `properties` view: the
            # native owner implements summary/full only, so `properties` is a native full read
            # with function signatures projected out before response budgeting.
            project_class_detail = False
            caller_params = route_params
            if (domain, command) == ("reflect", "class_detail") and route_params.get("detail") == "properties":
                route_params = {**route_params, "detail": "full"}
                project_class_detail = True

            if domain == "editor" and command_key in EDITOR_CAPTURE_COMMANDS:
                try:
                    native_params, inline_options = split_capture_params(route_params)
                except CaptureOptionError as exc:
                    return format_response(
                        canonical_failure("INVALID_FIELD", str(exc)),
                        f"{domain}_cmd",
                        qualified_command=qualified,
                        request_params=caller_params,
                    )
                response = connection.send_command(qualified, native_params)
                failure = _native_failure_payload(response)
                if failure is not None:
                    return format_response(
                        failure,
                        "ue_command_error",
                        command=command,
                        qualified_command=qualified,
                        request_params=caller_params,
                    )
                data = _response_data(response)
                if inline_options is None:
                    return format_response(
                        data,
                        f"{domain}_cmd",
                        qualified_command=qualified,
                        request_params=caller_params,
                    )
                try:
                    return build_inline_capture_result(data, inline_options)
                except InlineDeliveryError as exc:
                    return format_response(
                        inline_delivery_failure(data, str(exc)),
                        f"{domain}_cmd",
                        qualified_command=qualified,
                        request_params=caller_params,
                    )

            dispatch_timeout = _dispatch_timeout(qualified, route_params)
            if dispatch_timeout is None:
                response = connection.send_command(qualified, route_params)
            else:
                response = connection.send_command(qualified, route_params, timeout=dispatch_timeout)
            data = _response_data(response)
            if project_class_detail:
                data = _project_class_detail_properties(data)
            if domain == "core" and command in {"batch", "batch_query"}:
                _bound_batch_tag_authoring_results(data)
            if pages and len(compact_json(data)) > MAX_RESPONSE_CHARS:
                return _serve_cached_first_page(qualified, data, route_params)
            return format_response(
                data,
                f"{domain}_cmd",
                qualified_command=qualified,
                request_params=caller_params,
                pages=pages,
            )
        except UECommandError as exc:
            return _format_ue_command_error(
                exc,
                command=command,
                qualified_command=qualified,
                request_params=route_params,
            )
        except ConnectionError as exc:
            return json.dumps(canonical_failure(CONNECTION_ERROR_CODE, str(exc)))

    router.__name__ = f"{domain}_cmd"
    router.__doc__ = docstring
    return router


def register_router_tools(mcp, connection, docstrings: dict[str, str], domains: tuple[str, ...] = CORE_DOMAINS) -> None:
    """Register one explicit router tool per domain."""
    for domain in domains:
        router = strict_router_tool(make_router(domain, connection, docstrings.get(domain, "")), domain)
        _register_strict_router(mcp, domain, router)


def _register_strict_router(mcp, domain: str, strict_router) -> None:
    """Register the strict wrapper behind a FastMCP-safe (command, params) facade.

    FastMCP refuses tool parameters whose names start with an underscore, so the
    strict wrapper's `**_extra` rejection hook cannot be registered directly.
    The facade keeps the canonical {command, params} envelope exposed to callers.
    """
    docstring = strict_router.__doc__ or ""

    def registered(command: str, params: dict | None = None, timeout_s: Any = None, **extra) -> str:
        return strict_router(command, params, timeout_s, **extra)

    registered.__name__ = f"{domain}_cmd"
    registered.__doc__ = docstring
    # Replay replies are budgeted as one encoded envelope. The SDK's default auto-detection wraps a
    # string-returning router into both text and structuredContent.result, which would count the
    # same payload twice against that budget, so Replay opts out and every other domain keeps the
    # existing behaviour.
    mcp.tool(
        name=f"{domain}_cmd",
        description=docstring,
        structured_output=False if domain == "replay" else None,
    )(registered)

    tool_manager = getattr(mcp, "_tool_manager", None)
    tool = tool_manager.get_tool(f"{domain}_cmd") if tool_manager is not None else None
    if tool is not None:
        argument_model = create_model(
            f"{domain.title()}RouterArguments",
            __base__=_StrictRouterArguments,
            command=(str, ...),
            params=(Annotated[Any, WithJsonSchema({"type": "object"})], None),
            timeout_s=(Annotated[Any, WithJsonSchema(_TIMEOUT_S_SCHEMA)], None),
        )
        tool.fn_metadata.arg_model = argument_model
        tool.parameters = strip_schema_titles(argument_model.model_json_schema(by_alias=True))


# Mirrors the native router's aliases (CortexCommandRouter.cpp) so per-command policies here apply.
COMMAND_ALIASES = {
    "core.get_referencers": "reflect.get_referencers",
    "graph.get_node": "graph.get_subgraph",
    "graph.list_nodes": "graph.search_nodes",
    "object.get_property": "object.get",
}


def _qualify_command(domain: str, command: str) -> str:
    if domain == "core" and command in {"get_status", "get_capabilities"}:
        return command
    qualified = f"{domain}.{command}"
    return COMMAND_ALIASES.get(qualified, qualified)


_CAPABILITIES_DETAIL_VALUES = ("names", "full")


def _project_capability_names(document: dict) -> dict:
    """Names-only projection of an authoritative capabilities document.

    Each domain keeps its non-command fields; its ``commands`` become the bare command names, so
    the whole surface fits the response budget. A NEW document is built, so the authoritative
    response — and the Saved cache it was read from — is never mutated in place.
    """
    if not isinstance(document, dict):
        return document

    domains = document.get("domains")
    if not isinstance(domains, dict):
        return document

    projected_domains: dict[str, Any] = {}
    for domain, body in domains.items():
        if not isinstance(body, dict) or not isinstance(body.get("commands"), list):
            projected_domains[domain] = body
            continue
        projected_body = {k: v for k, v in body.items() if k != "commands"}
        projected_body["commands"] = [
            command.get("name") if isinstance(command, dict) else command
            for command in body["commands"]
        ]
        projected_domains[domain] = projected_body

    projected = {k: v for k, v in document.items() if k != "domains"}
    projected["domains"] = projected_domains
    return projected


def _get_capabilities(connection, params: dict) -> str:
    """Agent-facing capability inventory: ``detail=names`` (default) or ``detail=full``, optionally
    narrowed to one ``domain``.

    ``detail`` and ``domain`` are Python-owned presentation only. They are validated and removed
    before the native call, and the native ``get_capabilities`` command never receives them. The
    selection runs after the authoritative response arrives, so a projected view is never written
    back to the Saved capabilities cache and a following ``detail=full`` read still carries the
    signatures.
    """
    detail = params.get("detail", "names")
    if detail not in _CAPABILITIES_DETAIL_VALUES:
        return json.dumps(canonical_failure(
            "INVALID_FIELD", "detail must be 'names' (default) or 'full'."
        ))

    selector_keys = ("detail", "domain")
    native_params = {k: v for k, v in params.items() if k not in selector_keys}
    response = connection.send_command_cached(
        "get_capabilities",
        native_params,
        ttl=_CACHED_READ_TTL,
    )
    failure = _native_failure_payload(response)
    if failure is not None:
        return format_response(failure, "ue_command_error", command="get_capabilities")

    data = _response_data(response)
    request_params = dict(native_params)
    if "domain" in params:
        domain = params["domain"]
        domains = data.get("domains") if isinstance(data, dict) else None
        available = sorted(domains) if isinstance(domains, dict) else []
        if not isinstance(domain, str) or domain not in available:
            return json.dumps(canonical_failure(
                "INVALID_FIELD",
                f"domain must be one of the registered domains: {', '.join(available)}.",
            ))
        data = {**data, "domains": {domain: domains[domain]}}
        request_params["domain"] = domain

    if detail == "names":
        data = _project_capability_names(data)
    return format_response(
        data,
        "get_capabilities",
        qualified_command="get_capabilities",
        request_params=request_params,
    )


def _capabilities(connection, params: dict) -> str:
    """The wiki pages and the command map (``core.capabilities``).

    With no selector this returns the wiki index, and ``page`` returns one page, both as plain
    Markdown and without an editor. ``page="commands"`` and ``domain`` return the command map
    projected from the same authoritative ``get_capabilities`` document ``get_capabilities``
    reads; the native command never receives the selectors. When no editor is connected the map is
    served from the Saved cache or the generated fallback, marked unavailable.
    """
    # Router-owned parameters (a leading underscore) are never refused by the native contract.
    allowed = INDEX_PARAMS | {key for key in params if key.startswith("_")}
    unknown = sorted(set(params) - allowed)
    if unknown:
        return json.dumps(canonical_failure(
            "INVALID_FIELD",
            f"capabilities takes only page, domain and format; unexpected: {', '.join(unknown)}.",
        ))

    page = params.get("page")
    domain = params.get("domain")
    if page is not None and domain is not None:
        return json.dumps(canonical_failure("INVALID_FIELD", "pass page or domain, not both."))

    if page is None and domain is None:
        page = "index"
    if page is not None and page != COMMANDS_PAGE:
        if "format" in params:
            return json.dumps(canonical_failure(
                "INVALID_FIELD", "format applies to page 'commands' or a domain."
            ))
        names = wiki.page_names()
        if not isinstance(page, str) or page not in names:
            return json.dumps(canonical_failure(
                "INVALID_FIELD",
                f"page must be '{COMMANDS_PAGE}' or one of: {', '.join(names)}.",
            ))
        return wiki.render_page(page)

    output_format = params.get("format", "json")
    if output_format not in INDEX_FORMATS:
        return json.dumps(canonical_failure(
            "INVALID_FIELD", "format must be 'json' (default) or 'text'."
        ))

    document, source, editor_available = load_capability_document(connection, LIVE_READ_TTL)

    if domain is not None:
        registered = available_domains(document)
        if not isinstance(domain, str) or domain not in registered:
            return json.dumps(canonical_failure(
                "INVALID_FIELD",
                f"domain must be one of the registered domains: {', '.join(registered)}.",
            ))

    payload = build_payload(
        document,
        domain=domain,
        format=output_format,
        source=source,
        editor_available=editor_available,
    )
    return format_response(
        payload,
        "capabilities",
        qualified_command="core.capabilities",
        request_params=params,
    )


def _switch_editor(connection, params: dict) -> str:
    editors = _discover_all_editors()
    if not editors:
        return json.dumps(canonical_failure("EDITOR_NOT_FOUND", "No live editors found"))

    pid = params.get("pid")
    if pid is not None:
        try:
            pid = int(pid)
        except (TypeError, ValueError):
            return json.dumps(canonical_failure(
                "INVALID_FIELD",
                f"pid must be an integer, got {pid!r}.",
            ))
        if not _is_editor_alive(pid):
            return json.dumps(canonical_failure(
                "EDITOR_NOT_FOUND",
                f"PID {pid} is not a live Unreal Editor",
            ))
        target = next((editor for editor in editors if editor.pid == pid), None)
        if target is None:
            return json.dumps(canonical_failure(
                "EDITOR_NOT_FOUND",
                f"No port file found for PID {pid}",
            ))
    else:
        editors.sort(key=lambda editor: editor.started_at, reverse=True)
        target = editors[0]

    connection.retarget(target.port, target.pid, target.project)
    logger.info("Switched to editor PID %d on port %d", target.pid, target.port)

    return json.dumps(
        {
            "port": target.port,
            "pid": target.pid,
            "started_at": target.started_at,
            "message": f"Now targeting editor PID {target.pid} on port {target.port}",
        }
    )


def _get_status(connection) -> str:
    from cortex_mcp.schema_generator import _decode_data

    response = connection.send_command("get_status")
    data = _decode_data(response)

    editors = _discover_all_editors()
    data["connected_editor"] = connected_editor_info(editors, connection.port, connection._pid)
    data["available_editors"] = [
        {"pid": editor.pid, "port": editor.port, "started_at": editor.started_at}
        for editor in editors
    ]
    return format_response(data, "get_status")


def _schema_status() -> str:
    try:
        schema_dir = get_schema_dir()
    except FileNotFoundError:
        return json.dumps(canonical_failure("INVALID_OPERATION", "Cannot find project root"))

    if not schema_dir.exists():
        return json.dumps(
            {
                "exists": False,
                "suggestion": "Run schema_generate to create schema files.",
            }
        )

    file_timestamps = read_schema_metadata(schema_dir).get("files", {})

    def generated_time(md_file) -> str:
        relative_path = md_file.relative_to(schema_dir).as_posix()
        return file_timestamps.get(relative_path, "unknown")

    domains = {}
    for md_file in sorted(schema_dir.glob("*.md")):
        if md_file.name.startswith("_") or md_file.name == "README.md":
            continue
        meta = read_meta_from_file(md_file)
        domain_name = md_file.stem
        if meta:
            version = int(meta.get("schema_version", "0"))
            domains[domain_name] = {
                "file": md_file.name,
                "generated": generated_time(md_file),
                "schema_version": version,
                "version_current": version == SCHEMA_VERSION,
            }
        else:
            domains[domain_name] = {
                "file": md_file.name,
                "generated": "unknown",
                "error": "No meta block found",
            }

    for subdir in sorted(schema_dir.iterdir()):
        if not subdir.is_dir() or subdir.name.startswith("_"):
            continue
        files = {}
        generated_values = []
        version = 0
        first_file_seen = False
        for md_file in sorted(subdir.glob("*.md")):
            meta = read_meta_from_file(md_file)
            if meta:
                generated = generated_time(md_file)
                files[md_file.name] = generated
                if generated != "unknown":
                    generated_values.append(generated)
                if not first_file_seen:
                    version = int(meta.get("schema_version", "0"))
                    first_file_seen = True
        if files:
            domains[subdir.name] = {
                "files": files,
                "generated": min(generated_values) if generated_values else "unknown",
                "schema_version": version,
                "version_current": version == SCHEMA_VERSION,
            }

    catalog_file = schema_dir / "_catalog.md"
    return json.dumps(
        {
            "exists": True,
            "schema_dir": str(schema_dir),
            "catalog": {
                "generated": generated_time(catalog_file) if catalog_file.exists() else "missing",
            },
            "domains": domains,
            "current_schema_version": SCHEMA_VERSION,
        },
        indent=2,
    )
