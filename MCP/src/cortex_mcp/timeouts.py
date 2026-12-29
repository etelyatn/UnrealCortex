"""How long to wait for the editor's reply, per command. Used by the MCP routers and the client."""

from __future__ import annotations

import math
from typing import Any

# Deferred editor commands answer after the native work completes, which can outlast the 60 s default
# socket window: wait_ready waits up to its own `timeout` (default 120 s); live_coding_compile blocks the
# editor until the patch is built (native transport bound 1800 s). compile_all and export_class_instances
# are synchronous natively and scale with the project (a 829-Blueprint compile_all measured 177 s), so
# they get a long fixed window; the whole-project reads export_migration_analysis, export_dependency_graph,
# find_duplicate_graphs and find_name_lookups load every Blueprint of their prefixes and share it;
# core.import_files and core.reimport run the importer on the game thread, which scales with the files;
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
_RUN_STEPS_DEFAULT_SECONDS = 60.0
_SAMPLE_RUNTIME_POSE_DEFAULT_SECONDS = 60.0
_CAPTURE_STATS_DEFAULT_SECONDS = 30.0
_PERF_CAPTURE_DEFAULT_SECONDS = 30.0
_TRACE_STOP_DEFAULT_SECONDS = 15.0
_WAIT_FOR_TRANSITIONS_DEFAULT_SECONDS = 5.0
_NIAGARA_COMPILE_DEFAULT_SECONDS = 60.0
# `observe`: the native chain allows the action 60 s on top of its wait (default 5 s) or settle (0.3 s).
_OBSERVED_ACTION_SECONDS = 60.0
_WAIT_FOR_DEFAULT_SECONDS = 5.0
_OBSERVE_SETTLE_DEFAULT_SECONDS = 0.3
_TAP_DEFAULT_MS = 100.0
_DEFERRED_TIMEOUT_MARGIN = 30.0
_LIVE_CODING_COMPILE_WINDOW = 1830.0
_LONG_SYNCHRONOUS_WINDOW = 1800.0
_LONG_SYNCHRONOUS_COMMANDS = frozenset({
    "anim.rebind_function",
    "core.import_files",
    "core.reimport",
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


def dispatch_timeout(qualified: str, params: dict) -> float | None:
    """Per-command receive window in seconds, or None to keep the connection default."""
    observe = params.get("observe")
    if isinstance(observe, dict):
        # An observed command answers after the action and then its wait or settle.
        wait = observe.get("wait")
        if isinstance(wait, dict):
            budget = requested_seconds(wait.get("timeout"), _WAIT_FOR_DEFAULT_SECONDS)
        else:
            budget = requested_seconds(observe.get("settle"), _OBSERVE_SETTLE_DEFAULT_SECONDS)
        # A key tap answers before its release; the chain sits that out as well.
        if qualified == "editor.inject_key" and str(params.get("action", "tap")).lower() == "tap":
            budget += requested_seconds(params.get("duration_ms"), _TAP_DEFAULT_MS) / 1000.0
        return _OBSERVED_ACTION_SECONDS + budget + _DEFERRED_TIMEOUT_MARGIN
    if qualified in ("run_steps", "core.run_steps"):
        return requested_seconds(params.get("timeout_seconds"), _RUN_STEPS_DEFAULT_SECONDS) + _DEFERRED_TIMEOUT_MARGIN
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
        return requested_seconds(budget, _WAIT_READY_DEFAULT_SECONDS) + _DEFERRED_TIMEOUT_MARGIN
    if qualified == "anim.sample_runtime_pose":
        return (
            requested_seconds(params.get("timeout_seconds"), _SAMPLE_RUNTIME_POSE_DEFAULT_SECONDS)
            + _DEFERRED_TIMEOUT_MARGIN
        )
    if qualified == "editor.capture_stats":
        return (
            requested_seconds(params.get("timeout_seconds"), _CAPTURE_STATS_DEFAULT_SECONDS)
            + _DEFERRED_TIMEOUT_MARGIN
        )
    if qualified in {"editor.get_frame_timing", "editor.capture_gpu", "editor.csv_profile"}:
        return (
            requested_seconds(params.get("timeout_seconds"), _PERF_CAPTURE_DEFAULT_SECONDS)
            + _DEFERRED_TIMEOUT_MARGIN
        )
    if qualified == "editor.trace_stop":
        return (
            requested_seconds(params.get("timeout_seconds"), _TRACE_STOP_DEFAULT_SECONDS)
            + _DEFERRED_TIMEOUT_MARGIN
        )
    if qualified == "niagara.compile" and params.get("wait") is not False:
        # niagara.compile is deferred: the editor answers after the engine compile or its own
        # `timeout_seconds` budget (default 60, max 600), so the socket cannot use the 60 s default.
        return (
            requested_seconds(params.get("timeout_seconds"), _NIAGARA_COMPILE_DEFAULT_SECONDS)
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
            requested_seconds(params.get("transition_timeout"), _WAIT_FOR_TRANSITIONS_DEFAULT_SECONDS)
            + _DEFERRED_TIMEOUT_MARGIN
        )
    return None


def requested_seconds(requested: Any, default: float) -> float:
    """A caller-requested deferred budget, or the command default when it is not a finite non-negative number."""
    if (
        isinstance(requested, bool)
        or not isinstance(requested, (int, float))
        or not math.isfinite(requested)
        or requested < 0
    ):
        return default
    return float(requested)
