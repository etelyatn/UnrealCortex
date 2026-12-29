"""Response size guard for MCP tool results."""

import json
import logging

logger = logging.getLogger(__name__)

MAX_RESPONSE_CHARS = 40_000
_MIN_LIST_SIZE = 10


def compact_json(value) -> str:
    """The single emitted and budget-counted JSON representation.

    Compact separators and no ASCII escaping: this is the text a caller receives, so
    every size decision must be measured against it, not against a padded/escaped form.
    Durable artifacts, hashes and protocol input serialization keep their own encoding.
    """
    return json.dumps(value, separators=(",", ":"), ensure_ascii=False)


# Animation authoring writes are bounded by a dedicated formatter: an applied outcome is never
# replaced by a generic size refusal, and cached-array pagination never applies to them.
ANIMATION_AUTHORING_COMMANDS = frozenset({
    "ensure_animation_binding",
    "set_animation_property_track",
})

_AUTHORED_TRACK_REFERRAL = (
    "Detailed authored track omitted because the response exceeds "
    f"{MAX_RESPONSE_CHARS} characters. Use umg.list_animation_bindings with "
    "include_track_content=true to inspect the stored animation content."
)

# The compact live tree refuses depth, include_hidden and out_path, so its refusal names none of them.
_COMPACT_LIVE_TREE_SELECTOR = (
    "Lower 'max_nodes', or use umg.find_live with name/class/text filters; 'compact': false "
    "with 'out_path' writes the full tree to a file."
)

# Reads whose owner exposes an explicit selector are complete-or-refuse: an oversized page is
# refused with the applicable selector instead of being silently shortened by the generic array
# truncator, and the refusal never advertises a limit the read cannot consume. The selector
# itself is implemented in the native owners (Tasks 5/10); until then the refusal is the whole
# truthful answer. Reads that fit the budget are never policed.
_PROPERTIES_DISCOVERY_SELECTOR = (
    "Select only the needed 'properties', or use include_values=false / discovery_limit for "
    "metadata discovery."
)
_CATALOG_SECTION_SELECTOR = (
    "Request only the needed 'sections', and keep include_asset_paths=false for the default view."
)
_REFLECT_DETAIL_SELECTOR = "Request detail=summary, or narrow the class you inspect."
_REFLECT_CONTEXT_SELECTOR = (
    "Request detail=summary, or read the parent properties only instead of the whole context."
)
# Both extended material reads can also refuse; the supported narrowing is their own caller-side
# selectors, never a limit the read does not consume.
_MATERIAL_INPUT_STATE_SELECTOR = (
    "Select fewer 'properties', omit include_input_state, or read the root state separately "
    "through material.get_material."
)
_MATERIAL_CONNECTIONS_SELECTOR = (
    "Omit include_input_state, or read the root state separately through material.get_material."
)
_COMPLETE_OR_REFUSE_POLICIES: dict[str, str] = {
    "ai.get_tree": "Pass include_properties=false, or node=<node_id> to read one subtree.",
    "data.get_data_asset": (
        "Select the needed members with 'fields' instead of reading the whole DataAsset."
    ),
    "material.get_node": (
        "Request only the needed 'properties' of the node, or read the node identity alone."
    ),
    "material.get_material": _MATERIAL_INPUT_STATE_SELECTOR,
    "material.list_connections": _MATERIAL_CONNECTIONS_SELECTOR,
    "umg.get_tree": (
        "Pass 'out_path' to write the complete tree to a file and get a summary (out_path, "
        "total_widgets, returned_widgets, tree_complete, bytes), bound the traversal with 'depth' or "
        "'max_nodes', use names_only=true for a lean hierarchy, or inspect one widget with "
        "umg.get_widget."
    ),
    "graph.get_subgraph": (
        "Pass 'out_path' to write the complete response to a file and get a summary (out_path, "
        "node_count, edge_count with include_edges=true, bytes), pass detail='summary' to read node "
        "identities and the edge list without pin arrays (add include_edges=false for identities "
        "alone), or select fewer 'node_ids' (a smaller subgraph never pages the whole edge topology)."
    ),
    "graph.export_text": (
        "Pass 'out_path' to write the complete canonical graph text to a file and get a summary "
        "(out_path, bytes), or export a narrower graph with graph_guid/graph_name. Graph text is "
        "never silently truncated."
    ),
    "graph.diff_text": (
        "Pass 'out_path' to write the complete JSON diff report to a file and get a bounded summary "
        "(out_path, bytes, counts, refusal_count, identity, revision, fingerprint, canonical, "
        "applicable) without diff/refusals arrays, or supply the edited document with 'text_path' "
        "narrowed to the changed nodes. Diff lists are never silently truncated."
    ),
    "graph.apply_text": (
        "A real apply returns only diff_counts and never diff lists; read a large diff through "
        "graph.diff_text with 'out_path' and read the graph state through graph.export_text with "
        "'out_path' instead of requesting oversized text."
    ),
    "blueprint.get_class_defaults": _PROPERTIES_DISCOVERY_SELECTOR,
    "blueprint.list_settable_defaults": _PROPERTIES_DISCOVERY_SELECTOR,
    "blueprint.list_inherited_properties": _PROPERTIES_DISCOVERY_SELECTOR,
    "blueprint.export_migration_analysis": (
        "Pass 'out_path' to write the JSONL export and its index to files and get a compact summary; "
        "without it the inline assets and index are refused when they exceed the response budget."
    ),
    "blueprint.analyze_for_migration": (
        "Request only the needed 'sections' (e.g. variables, functions, graphs, complexity_metrics) "
        "instead of the whole migration analysis."
    ),
    "blueprint.graph_metrics": (
        "graph_metrics has no row selector: use analyze_for_migration with "
        "sections=['complexity_metrics'] for a bounded summary, or split the oversized Blueprint."
    ),
    "get_capabilities": (
        "Request detail=names for command names only, narrow an unscoped read with domain=<name>, "
        "or inspect one operation schema with get_operation_schema."
    ),
    "get_data_catalog": _CATALOG_SECTION_SELECTOR,
    "data.get_data_catalog": _CATALOG_SECTION_SELECTOR,
    "query_class_detail": _REFLECT_DETAIL_SELECTOR,
    "reflect.class_detail": _REFLECT_DETAIL_SELECTOR,
    "query_class_context": _REFLECT_CONTEXT_SELECTOR,
    "reflect.class_context": _REFLECT_CONTEXT_SELECTOR,
    "run_steps": (
        "The steps have already run and must not be re-sent; its response could not be "
        "snapshotted for paging, so check the editor state with read-only queries."
    ),
    "batch_query": (
        "The batch has already executed and must not be re-run; its response could not be "
        "snapshotted for paging, so narrow the steps of a new, read-only query instead."
    ),
    "reflect.find_duplicate_graphs": (
        "Pass 'out_path' to write the full result to a file and get a compact summary, or narrow "
        "'path_prefixes' to fewer content folders, raise 'min_nodes', or raise 'similarity' so fewer "
        "groups are reported."
    ),
    "reflect.find_interface_implementers": (
        "Pass 'out_path' to write the full result to a file and get a compact summary, or narrow "
        "'path_prefixes' to fewer content folders, pass 'function' for one interface function, or "
        "pass include_callers=false to list only the implementers."
    ),
    "reflect.find_type_usages": (
        "Pass 'out_path' to write the full result to a file and get a compact summary, or narrow "
        "'path_prefixes' to fewer content folders."
    ),
    "reflect.find_name_lookups": (
        "Pass 'out_path' to write the full result to a file and get a compact summary, or narrow "
        "'path_prefixes' to fewer content folders, or pass 'symbols' to report only the names you "
        "are checking."
    ),
    "reflect.find_broken_config_paths": (
        "find_broken_config_paths has no row selector: fix the broken config paths reported so far "
        "and re-run, or use reflect.find_usages / reflect.get_referencers (include_config) on the "
        "specific assets in question."
    ),
    "graph.trace_exec": (
        "Re-run with a smaller 'max_depth', or start the trace closer to the nodes you need; "
        "the traversal nodes/edges are never paged."
    ),
    "graph.trace_dataflow": (
        "Re-run with a smaller 'max_depth', or start the trace closer to the nodes you need; "
        "the traversal nodes/edges are never paged."
    ),
    # Routed form: `reflect_cmd` passes qualified_command="reflect.class_hierarchy".
    "reflect.class_hierarchy": (
        "Re-run with a smaller 'max_results' or a narrower 'root'; the hierarchy is never paged."
    ),
    "data.get_curve": (
        "Pass 'curve' to read one channel and 'max_keys' to bound the keys per curve; "
        "the full key data is never silently truncated."
    ),
    "blueprint.get_timeline": (
        "Pass 'timeline_name' to read one timeline and 'max_keys' to bound the keys per curve; "
        "the full key data is never silently truncated."
    ),
    "niagara.get_system": (
        "The default omits stacks. Lower 'param_limit' (user_params) or 'emitter_limit' "
        "(emitters). When 'include' has 'stacks', lower 'module_limit' or 'input_limit', or "
        "read one emitter with niagara.get_emitter and 'usage'. Narrow 'include' (for example "
        "['emitters','user_params'] drops the compile script list, or ['user_params'] alone); "
        "'stacks' is opt-in."
    ),
    # Counts, `truncated`, `summary` and `differences_truncated` describe the whole native result.
    "umg.get_live_widgets": (
        "Request fewer 'widgets', set include_properties=false, or lower 'max_instances'."
    ),
    "umg.diff_live_widgets": (
        "Diff a snapshot taken with fewer 'widgets' or include_properties=false; the differences "
        "are never paged."
    ),
    "umg.get_live_tree": (
        "Pass 'compact': true for the readable widgets only, or 'out_path' to write the complete "
        "tree to a file, or lower 'depth'/'max_nodes', set include_hidden=false, or use "
        "umg.find_live with name/class/text filters."
    ),
    "umg.find_live": (
        "Narrow with 'name'/'class'/'text', set visible_only=true, or lower 'limit'."
    ),
}


# The generic truncator's suggestions. Only reads whose owner pages with `limit` may
# advertise it; every other read must name narrowing, because the native declared-contract
# validator refuses an undeclared `limit` and a wrong suggestion costs a repeat call.
_TRUNCATION_HINT = "Pass 'limit' parameter to paginate through results."
_NARROWING_HINT = (
    "The response exceeds the size budget; narrow the request (filter, narrower scope, or "
    "fewer requested items) and re-run."
)


def _find_largest_list(data: dict) -> str | None:
    """Find the key of the largest list with _MIN_LIST_SIZE+ items in data."""
    best_key = None
    best_len = 0
    for key, value in data.items():
        if isinstance(value, list) and len(value) >= _MIN_LIST_SIZE and len(value) > best_len:
            best_len = len(value)
            best_key = key
    return best_key


def _bound_nested_tracks(data: dict, max_tracks: int) -> dict:
    """If data has 'bindings', bound nested 'tracks' array within each binding."""
    if "bindings" not in data or not isinstance(data["bindings"], list):
        return data
    new_bindings = []
    any_modified = False
    for b in data["bindings"]:
        if isinstance(b, dict) and isinstance(b.get("tracks"), list) and len(b["tracks"]) > max_tracks:
            any_modified = True
            b_copy = dict(b)
            orig_tracks = b["tracks"]
            b_copy["tracks"] = orig_tracks[:max_tracks]
            b_copy["_tracks_truncated"] = True
            b_copy["_tracks_total"] = len(orig_tracks)
            b_copy["_tracks_returned"] = max_tracks
            new_bindings.append(b_copy)
        else:
            new_bindings.append(b)
    if not any_modified:
        return data
    new_data = dict(data)
    new_data["bindings"] = new_bindings
    return new_data


_USER_TYPE_UPDATE_COMMANDS = frozenset({"data.update_user_enum", "data.update_user_struct"})
_USER_TYPE_OPTIONAL_DETAIL_KEYS = (
    "operations",
    "affected_assets",
    "dependents",
    "stale_dependents",
    "values",
    "warnings",
)
_USER_TYPE_ERROR_DETAIL_KEYS = (
    "referencers",
    "renumbering",
    "removed_values",
    "operations",
    "affected_assets",
    "dependents",
    "stale_dependents",
    "values",
    "warnings",
)


def _user_type_operation_ref_count(operation) -> int:
    if not isinstance(operation, dict):
        return 0
    referencers = operation.get("referencers")
    return len(referencers) if isinstance(referencers, list) else 0


def _user_type_finalize(bounded: dict, omitted: list[str]) -> dict:
    result = dict(bounded)
    result["reader_complete"] = False
    if omitted:
        result["_outcome_detail_omitted"] = list(dict.fromkeys(omitted))
    report_path = result.get("report_path")
    if isinstance(report_path, str) and report_path:
        result["_suggestion"] = f"The complete report was written to {report_path}."
    else:
        result.setdefault(
            "_suggestion",
            "Pass out_path (a .json path under Saved/) to write the complete report.",
        )
    return result


def _user_type_error_finalize(bounded: dict, omitted: list[str]) -> dict:
    result = dict(bounded)
    result["reader_complete"] = False
    if omitted:
        result["_outcome_detail_omitted"] = list(dict.fromkeys(omitted))
    return result


def _bound_user_type_update_outcome(data: dict) -> str:
    """Preserve a user-type update outcome under the MCP budget.

    Applied user-type updates carry per-operation referencer detail that can exceed the
    transport budget even when every top-level list is small. Refused updates can carry
    oversized referencer/renumbering lists beside an actionable error code. Detail is reduced
    by serialized size (nested referencers first, then optional top-level lists), while the
    applied/saved outcome, error code, message and report_path stay authoritative.
    """
    text = compact_json(data)
    if len(text) <= MAX_RESPONSE_CHARS:
        return text

    if data.get("_error"):
        bounded = dict(data)
        omitted: list[str] = []
        for key in _USER_TYPE_ERROR_DETAIL_KEYS:
            if len(compact_json(_user_type_error_finalize(bounded, omitted))) <= MAX_RESPONSE_CHARS:
                break
            value = bounded.get(key)
            if isinstance(value, list):
                bounded.setdefault(f"{key}_count", len(value))
                bounded.pop(key, None)
                omitted.append(key)
        result = _user_type_error_finalize(bounded, omitted)
        if len(compact_json(result)) > MAX_RESPONSE_CHARS:
            result = {
                key: value
                for key, value in result.items()
                if key in ("success", "_error", "_message", "reader_complete", "_outcome_detail_omitted")
                or (not isinstance(value, (dict, list)) and len(str(value)) <= 1000)
            }
        if len(compact_json(result)) > MAX_RESPONSE_CHARS:
            message = str(result.get("_message", ""))
            base = dict(result)
            base["_message"] = ""
            if len(compact_json(base)) > MAX_RESPONSE_CHARS:
                base = {
                    key: value
                    for key, value in base.items()
                    if key in ("success", "_error", "reader_complete", "_outcome_detail_omitted")
                    or (key.endswith("_count") and not isinstance(value, (dict, list)))
                }
            tail = message[-160:] if message else ""
            lo, hi = 0, max(0, len(message) - len(tail))
            best = tail
            while lo <= hi:
                mid = (lo + hi) // 2
                candidate = message[:mid] + (" ... " + tail) if mid > 0 else tail
                trial = dict(base)
                trial["_message"] = candidate
                if len(compact_json(trial)) <= MAX_RESPONSE_CHARS:
                    best = candidate
                    lo = mid + 1
                else:
                    hi = mid - 1
            base["_message"] = best
            if len(compact_json(base)) > MAX_RESPONSE_CHARS:
                minimal = {
                    key: base[key]
                    for key in ("success", "_error", "_message", "reader_complete", "_outcome_detail_omitted")
                    if key in base
                }
                minimal["_message"] = str(minimal.get("_message", ""))[:200]
                base = minimal
            result = base
        return compact_json(result)

    bounded = dict(data)
    omitted: list[str] = []
    operations = bounded.get("operations")
    if isinstance(operations, list) and any(_user_type_operation_ref_count(op) > 0 for op in operations):
        total_refs = sum(_user_type_operation_ref_count(op) for op in operations)

        def with_ref_limit(limit: int) -> dict:
            remaining = limit
            new_operations = []
            for operation in operations:
                if not isinstance(operation, dict):
                    new_operations.append(operation)
                    continue
                operation_copy = dict(operation)
                referencers = operation_copy.get("referencers")
                if isinstance(referencers, list):
                    total = len(referencers)
                    take = min(total, remaining)
                    operation_copy["referencer_count"] = max(
                        int(operation_copy.get("referencer_count", total) or total), total
                    )
                    operation_copy["referencers_returned"] = take
                    operation_copy["referencers"] = referencers[:take]
                    operation_copy["referencers_truncated"] = take < total or bool(
                        operation_copy.get("referencers_truncated")
                    )
                    remaining -= take
                new_operations.append(operation_copy)
            trial = dict(bounded)
            trial["operations"] = new_operations
            if limit < total_refs:
                trial["referencers_truncated"] = True
                return _user_type_finalize(trial, ["operations.referencers"])
            return trial

        lo, hi, best, best_limit = 0, total_refs, None, None
        while lo <= hi:
            mid = (lo + hi) // 2
            trial = with_ref_limit(mid)
            if len(compact_json(trial)) <= MAX_RESPONSE_CHARS:
                best = trial
                best_limit = mid
                lo = mid + 1
            else:
                hi = mid - 1
        if best is not None:
            bounded = best
            if best_limit is not None and best_limit < total_refs:
                omitted.append("operations.referencers")

    if len(compact_json(_user_type_finalize(bounded, omitted))) > MAX_RESPONSE_CHARS:
        for key in _USER_TYPE_OPTIONAL_DETAIL_KEYS:
            if len(compact_json(_user_type_finalize(bounded, omitted))) <= MAX_RESPONSE_CHARS:
                break
            value = bounded.get(key)
            if isinstance(value, list):
                bounded[f"{key}_count"] = len(value)
                bounded.pop(key, None)
                omitted.append(key)

    result = _user_type_finalize(bounded, omitted)
    if len(compact_json(result)) > MAX_RESPONSE_CHARS:
        essential = {
            key: value
            for key, value in data.items()
            if not isinstance(value, (dict, list)) and len(str(value)) <= 1000
        }
        omitted = sorted(set(omitted) | set(_USER_TYPE_OPTIONAL_DETAIL_KEYS))
        result = _user_type_finalize(essential, omitted)
    return compact_json(result)


TAG_AUTHORING_COMMANDS = frozenset({
    "add_gameplay_tag",
    "rename_gameplay_tag",
    "remove_gameplay_tag",
    "set_gameplay_tag_comment",
})
TAG_AUTHORING_QUALIFIED_COMMANDS = frozenset(f"data.{name}" for name in TAG_AUTHORING_COMMANDS)
# Outcome fields that identify what changed and whether it applied; never dropped by the fallback.
_TAG_AUTHORING_PRESERVE_KEYS = frozenset({
    "success", "_error", "_message", "_command",
    "tag", "from", "to", "source", "kind", "path", "restricted",
    "dry_run", "created", "renamed", "removed", "would_create", "would_rename", "would_remove",
    "changed", "renamed_count", "reference_count", "references_truncated", "references_complete",
    "references_rewritten", "redirect_added", "child_count", "child_tags_truncated",
    "implicit_after_removal", "native_ownership_uncertain", "rollback_incomplete", "rollback_error",
})
_TAG_AUTHORING_IDENTITY_KEYS = frozenset({
    "success", "_error", "_message", "_command",
    "tag", "from", "to", "source", "kind", "restricted",
    "dry_run", "created", "renamed", "removed", "would_create", "would_rename", "would_remove",
    "changed", "renamed_count", "reference_count", "references_truncated", "references_complete",
    "references_rewritten", "redirect_added", "child_count", "child_tags_truncated",
    "implicit_after_removal", "native_ownership_uncertain", "rollback_incomplete",
})


def bound_tag_authoring_data(data: dict, *, max_chars: int = MAX_RESPONSE_CHARS) -> dict:
    """Bound a GameplayTag authoring result without replacing an applied outcome.

    The native writer already caps embedded arrays, but a rename/remove with large reference,
    redirect or descendant lists, or a long comment, can still exceed the transport budget.
    Applied outcomes and actionable error fields are preserved; oversized details are omitted
    explicitly with their original lengths so a caller never retries a mutation that already
    happened. ``max_chars`` lets batch wrapping reserve room for its step envelope.
    """
    if not isinstance(data, dict) or len(compact_json(data)) <= max_chars:
        return data

    bounded = dict(data)
    omitted: list[str] = []
    counts: dict[str, int] = {}

    def _envelope() -> dict:
        result = dict(bounded)
        if omitted:
            result["_outcome_detail_omitted"] = list(omitted)
            if counts:
                result["_outcome_detail_counts"] = dict(counts)
            if "success" not in result and "_error" not in result:
                result["success"] = True
        return result

    def _fits() -> bool:
        return len(compact_json(_envelope())) <= max_chars

    arrays = [key for key, value in bounded.items() if isinstance(value, list) and value]
    arrays.sort(key=lambda key: len(compact_json(bounded[key])), reverse=True)
    for key in arrays:
        if _fits():
            break
        counts[key] = len(bounded[key])
        del bounded[key]
        omitted.append(key)

    if not _fits():
        others = [
            key for key in bounded
            if key not in _TAG_AUTHORING_PRESERVE_KEYS and key not in ("_outcome_detail_omitted", "_outcome_detail_counts")
        ]
        others.sort(key=lambda key: len(compact_json(bounded[key])), reverse=True)
        for key in others:
            if _fits():
                break
            value = bounded.pop(key)
            if isinstance(value, (list, dict)):
                counts[key] = len(value)
            omitted.append(key)

    if _fits():
        return _envelope()

    # Last resort: keep success/error identity and scalar outcome flags, truncating the message.
    result = {
        key: value
        for key, value in bounded.items()
        if key in _TAG_AUTHORING_IDENTITY_KEYS or isinstance(value, bool)
    }
    if omitted:
        result["_outcome_detail_omitted"] = list(omitted)
        if counts:
            result["_outcome_detail_counts"] = dict(counts)
    result["_outcome_detail_truncated"] = True
    if "success" not in result and "_error" not in result:
        result["success"] = True
    if len(compact_json(result)) > max_chars:
        # Drop long identity strings (e.g. an unusually long path) before touching error text.
        result = {
            key: value
            for key, value in result.items()
            if isinstance(value, bool) or key in (
                "success", "_error", "_outcome_detail_omitted",
                "_outcome_detail_counts", "_outcome_detail_truncated",
            )
        }
    message = bounded.get("_message")
    if isinstance(message, str):
        result["_message"] = message
        result["_message_truncated"] = True
        if len(compact_json(result)) > max_chars:
            low, high = 0, len(message)
            while low < high:
                mid = (low + high + 1) // 2
                trial = dict(result)
                trial["_message"] = message[:mid]
                if len(compact_json(trial)) <= max_chars:
                    low = mid
                else:
                    high = mid - 1
            result["_message"] = message[:low]
    return result


def _bound_tag_authoring_response(data: dict) -> str:
    return compact_json(bound_tag_authoring_data(data))


def _bound_authoring_response(data: dict) -> str:
    """Bound an animation authoring result without losing its outcome.

    Native authoring envelopes are bounded before mutation. If detailed authored_track
    content exceeds the transport limit, omit that content explicitly, never outcome,
    current guard or error fields. Arbitrarily oversized error text cannot be made
    bounded while also preserving it verbatim; native validation must bound its source.
    """
    text = compact_json(data)
    if len(text) <= MAX_RESPONSE_CHARS:
        return text

    bounded = dict(data)
    omitted_track = "authored_track" in bounded
    if omitted_track:
        del bounded["authored_track"]
    bounded["reader_complete"] = False
    if omitted_track:
        bounded["authored_track_omitted"] = True
    bounded["_authored_track_instructions"] = _AUTHORED_TRACK_REFERRAL
    return compact_json(bounded)


# statetree.replace_node: the applied result embeds the full preview plan. Detail is dropped in this order, each step only
# when the outcome still does not fit; the compact outcome (replaced, saved, compile status, fingerprint, binding counts)
# is never dropped.
_REPLACE_NODE_PLAN_KEYS = (
    "property_plan",
    "nodes",
    "blueprint_only_members",
    "required_acknowledgment",
    "type_mismatches",
    "unresolved_bindings",
)
_REPLACE_NODE_REFERRAL = (
    "The replacement was applied; this is the authoritative outcome. Oversized plan detail was omitted. "
    "Use statetree.get_node_bindings (paged) to read the resulting bindings."
)


_VALIDATE_ASSETS_FIX_REFERRAL = (
    "The validation fixes were applied; this is the authoritative outcome. Oversized per-asset detail "
    "was omitted. Do not re-run with fix=true; read remaining details with core.validate_assets "
    "fix=false and native limit/offset."
)


def format_validate_assets_fix_outcome(data: dict) -> str:
    """Bound an applied core.validate_assets(fix=true) outcome without losing or retrying it.

    A real fix has already mutated assets; an oversized response is never replaced by a generic
    retry refusal. Per-asset error/warning detail is dropped first, then applied-fix messages, then
    package lists and asset rows are truncated with explicit count metadata. The applied outcome
    (valid, counts, fixed_count, changed_packages/saved_packages, per-asset fixed/applied_fixes) is
    preserved as far as the budget allows.
    """
    text = compact_json(data)
    if len(text) <= MAX_RESPONSE_CHARS:
        return text

    bounded = dict(data)
    omitted: list[str] = []

    def finalized(extra: tuple[str, ...] = ()) -> dict:
        result = dict(bounded)
        result["reader_complete"] = False
        result["_outcome_detail_omitted"] = omitted + list(extra)
        result["_suggestion"] = _VALIDATE_ASSETS_FIX_REFERRAL
        return result

    def fits(extra: tuple[str, ...] = ()) -> bool:
        return len(compact_json(finalized(extra))) <= MAX_RESPONSE_CHARS

    assets = bounded.get("assets")
    if isinstance(assets, list):
        minimal_assets = []
        for asset in assets:
            if isinstance(asset, dict):
                minimal_assets.append({
                    key: asset[key]
                    for key in ("asset_path", "valid", "result", "fixed", "applied_fixes")
                    if key in asset
                })
            else:
                minimal_assets.append(asset)
        bounded["assets"] = minimal_assets
        omitted.append("assets.errors_warnings")

    if not fits() and isinstance(bounded.get("assets"), list):
        trimmed_assets = []
        for asset in bounded["assets"]:
            if isinstance(asset, dict) and isinstance(asset.get("applied_fixes"), list):
                trimmed_asset = dict(asset)
                trimmed_asset["applied_fixes"] = [
                    {key: fix[key] for key in ("label", "success") if isinstance(fix, dict) and key in fix}
                    for fix in asset["applied_fixes"]
                ]
                trimmed_assets.append(trimmed_asset)
            else:
                trimmed_assets.append(asset)
        bounded["assets"] = trimmed_assets
        omitted.append("assets.applied_fixes.message")

    if not fits() and isinstance(bounded.get("assets"), list):
        capped_assets = []
        for asset in bounded["assets"]:
            if isinstance(asset, dict) and isinstance(asset.get("applied_fixes"), list):
                capped_fixes = []
                changed = False
                for fix in asset["applied_fixes"]:
                    label = fix.get("label") if isinstance(fix, dict) else None
                    if isinstance(label, str) and len(label) > 160:
                        capped_fix = dict(fix)
                        capped_fix["label"] = label[:160]
                        capped_fix["label_truncated"] = True
                        capped_fixes.append(capped_fix)
                        changed = True
                    else:
                        capped_fixes.append(fix)
                if changed:
                    capped_asset = dict(asset)
                    capped_asset["applied_fixes"] = capped_fixes
                    capped_assets.append(capped_asset)
                else:
                    capped_assets.append(asset)
            else:
                capped_assets.append(asset)
        bounded["assets"] = capped_assets
        omitted.append("assets.applied_fixes.label")

    if not fits() and isinstance(bounded.get("assets"), list):
        bounded_fixes_assets = []
        for asset in bounded["assets"]:
            fixes = asset.get("applied_fixes") if isinstance(asset, dict) else None
            if isinstance(fixes, list) and len(fixes) > 8:
                trimmed_asset = dict(asset)
                trimmed_asset["applied_fixes"] = fixes[:8]
                trimmed_asset["applied_fixes_truncated"] = True
                trimmed_asset["applied_fixes_total"] = len(fixes)
                bounded_fixes_assets.append(trimmed_asset)
            else:
                bounded_fixes_assets.append(asset)
        bounded["assets"] = bounded_fixes_assets
        omitted.append("assets.applied_fixes.entries")

    # Trim asset rows while package identities fit first. Only if the packages alone cannot fit
    # does the loop below shorten them; this keeps small changed/saved package lists intact.
    if not fits() and isinstance(bounded.get("assets"), list):
        values = bounded["assets"]
        total = len(values)
        lo, hi, best = 0, total, 0
        while lo <= hi:
            mid = (lo + hi) // 2
            saved = bounded["assets"]
            saved_truncated = bounded.get("assets_truncated")
            saved_total = bounded.get("assets_total")
            bounded["assets"] = values[:mid]
            bounded["assets_truncated"] = True
            bounded["assets_total"] = total
            ok = fits(("assets",))
            bounded["assets"] = saved
            if saved_truncated is None:
                bounded.pop("assets_truncated", None)
            else:
                bounded["assets_truncated"] = saved_truncated
            if saved_total is None:
                bounded.pop("assets_total", None)
            else:
                bounded["assets_total"] = saved_total
            if ok:
                best = mid
                lo = mid + 1
            else:
                hi = mid - 1
        bounded["assets"] = values[:best]
        bounded["assets_truncated"] = True
        bounded["assets_total"] = total
        omitted.append("assets")

    def _snapshot_package_key(key: str):
        return (
            bounded.get(key),
            bounded.get(f"{key}_total"),
            bounded.get(f"{key}_truncated"),
            list(omitted),
        )

    def _restore_package_key(key: str, snapshot) -> None:
        values, total, truncated, saved_omitted = snapshot
        if values is None:
            bounded.pop(key, None)
        else:
            bounded[key] = values
        if total is None:
            bounded.pop(f"{key}_total", None)
        else:
            bounded[f"{key}_total"] = total
        if truncated is None:
            bounded.pop(f"{key}_truncated", None)
        else:
            bounded[f"{key}_truncated"] = truncated
        omitted[:] = saved_omitted

    def _truncate_package_key(key: str) -> None:
        values = bounded.get(key)
        if not isinstance(values, list) or not values:
            return
        total = len(values)
        lo, hi, best = 0, total, 0
        while lo <= hi:
            mid = (lo + hi) // 2
            bounded[key] = values[:mid]
            bounded[f"{key}_total"] = total
            bounded[f"{key}_truncated"] = True
            ok = fits((key,))
            if ok:
                best = mid
                lo = mid + 1
            else:
                hi = mid - 1
        if best < total:
            bounded[key] = values[:best]
            bounded[f"{key}_total"] = total
            bounded[f"{key}_truncated"] = True
            omitted.append(key)
        else:
            bounded[key] = values

    if not fits():
        # Try trimming either list alone while keeping the other intact, so a small list is never
        # discarded because the other list overflowed.
        for key in ("saved_packages", "changed_packages"):
            snapshot = _snapshot_package_key(key)
            _truncate_package_key(key)
            if fits():
                break
            _restore_package_key(key, snapshot)
        if not fits():
            for key in ("changed_packages", "saved_packages"):
                if fits():
                    break
                _truncate_package_key(key)

    return compact_json(finalized())


def _bound_replace_node_outcome(data: dict) -> str:
    """Bound an applied statetree.replace_node result without ever replacing it by an error.

    A dry run is a plan, not an outcome, so it stays on the generic path.
    """
    text = compact_json(data)
    if len(text) <= MAX_RESPONSE_CHARS:
        return text

    bounded = dict(data)
    omitted: list[str] = []

    def finalized(extra_omitted: tuple[str, ...] = ()) -> dict:
        """The exact object that would be returned: the omission metadata counts against the budget."""
        result = dict(bounded)
        result["reader_complete"] = False
        result["_outcome_detail_omitted"] = omitted + list(extra_omitted)
        result["_suggestion"] = _REPLACE_NODE_REFERRAL
        return result

    def fits() -> bool:
        return len(compact_json(finalized())) <= MAX_RESPONSE_CHARS

    bindings = bounded.get("bindings")
    if isinstance(bindings, dict) and isinstance(bindings.get("remapped"), list):
        trimmed = dict(bindings)
        trimmed["remapped_count"] = len(trimmed.pop("remapped"))
        trimmed["_remapped_omitted"] = True
        bounded["bindings"] = trimmed
        omitted.append("bindings.remapped")
    for key in _REPLACE_NODE_PLAN_KEYS:
        if fits():
            break
        value = bounded.get(key)
        if isinstance(value, list):
            del bounded[key]
            bounded[f"{key}_count"] = len(value)
            omitted.append(key)
    if not fits() and isinstance(bounded.get("compile"), dict):
        del bounded["compile"]
        bounded["_compile_omitted"] = True
        omitted.append("compile")

    replaced = bounded.get("replaced")
    if not fits() and isinstance(replaced, list):
        total = len(replaced)
        lo, hi, best = 0, total, 0
        while lo <= hi:
            mid = (lo + hi) // 2
            trial = finalized(("replaced",))
            trial["replaced"] = replaced[:mid]
            trial["replaced_count"] = total
            trial["replaced_truncated"] = True
            if len(compact_json(trial)) <= MAX_RESPONSE_CHARS:
                best = mid
                lo = mid + 1
            else:
                hi = mid - 1
        bounded["replaced"] = replaced[:best]
        bounded["replaced_count"] = total
        bounded["replaced_truncated"] = True
        omitted.append("replaced")

    return compact_json(finalized())


def format_import_outcome(data: dict) -> str:
    """Bound a core.import_files or core.reimport reply, success or failure, without replacing it.

    Assets shrink to their paths and messages to the first lines; then whole files are dropped from the
    end, failed ones last, and counted in `files_omitted`.
    """
    text = compact_json(data)
    if len(text) <= MAX_RESPONSE_CHARS:
        return text

    def shorten(entry: dict) -> dict:
        short = dict(entry)
        if isinstance(short.get("assets"), list):
            short["assets"] = [asset.get("asset_path") for asset in short["assets"]]
        for key in ("warnings", "errors"):
            if key in short:
                short[key] = [str(line)[:300] for line in short[key][:2]]
        return short

    bounded = shorten(data)
    if data.get("dry_run") is True:
        bounded["_message"] = "Nothing changed (dry_run); pass fewer files to see the omitted detail."
    elif not data.get("_error"):
        bounded["_message"] = (
            "The import already ran; do not re-run it for the omitted detail (only entries with "
            "ok=false produced nothing). Read an asset with object.describe."
        )
    files = [shorten(entry) for entry in data.get("files") or []]
    if files:
        bounded["files"] = files
        omitted = 0
        while files and len(compact_json(bounded)) > MAX_RESPONSE_CHARS:
            index = next((i for i in range(len(files) - 1, -1, -1) if files[i].get("ok")), len(files) - 1)
            del files[index]
            omitted += 1
            bounded["files_omitted"] = omitted
    return compact_json(bounded)


def format_object_call_outcome(data: dict) -> str:
    """Bound an executed object.call result without ever replacing it by an error.

    Oversized output values are dropped, largest first, and named in `outputs_omitted`.
    """
    text = compact_json(data)
    if len(text) <= MAX_RESPONSE_CHARS:
        return text

    outputs = dict(data.get("outputs") or {})
    omitted: list[str] = []
    bounded = {
        **data,
        "outputs": outputs,
        "outputs_omitted": omitted,
        "_message": (
            "The function already executed; do not re-run it to see the omitted outputs. "
            "Read the state they describe with object.get or object.find."
        ),
    }
    while outputs and len(compact_json(bounded)) > MAX_RESPONSE_CHARS:
        name = max(outputs, key=lambda key: len(str(outputs[key])))
        del outputs[name]
        omitted.append(name)
    return compact_json(bounded)


# Names a refusal field owns: context from the request or the native echo can never overwrite them.
_RESERVED_REFUSAL_KEYS = frozenset({
    "success",
    "reader_complete",
    "qualified_command",
    "_error",
    "_message",
    "_suggestion",
    "_native_page_omitted",
    "_omitted_context",
})


# Native diagnostics that accompany an incomplete read (partial/issues/warnings). They are context,
# not the value payload: carried when they fit, and reported by count plus an explicit omission when
# they cannot, so a refusal never silently loses why a read was incomplete.
# Continuation fields that advertise rows the caller has not received. A refusal carries no rows, so
# republishing one would let a client advance on it and skip the rejected page entirely.
_ADVANCING_CONTINUATION_KEYS = ("next_offset", "next_cursor")

_DIAGNOSTIC_ARRAY_KEYS = ("issues", "warnings", "diagnostics")


def _selector_context(data: dict, request_params: dict | None) -> dict:
    """Selector/window context for a refusal: native scalars win, request selectors fill gaps.

    Arrays and nested objects are the incomplete payload itself and are never echoed. A native
    value always wins a collision, because the owner emits the window it actually applied (for
    example `level.list_actors` clamps the offset and cap and reports the applied values), so the
    refusal must never advertise an unconsumed request window. The caller's selectors are still
    carried when the native response does not echo them (for example `umg.get_tree` has no asset
    path), and request-side telemetry keys are ignored.
    """
    context: dict = {}
    if isinstance(request_params, dict):
        for key, value in request_params.items():
            if key in _RESERVED_REFUSAL_KEYS or key.startswith("_") or isinstance(value, (list, dict)):
                continue
            context[key] = value
    for key, value in data.items():
        if key in _RESERVED_REFUSAL_KEYS or key.startswith("_") or isinstance(value, (list, dict)):
            continue
        context[key] = value
    for key in _DIAGNOSTIC_ARRAY_KEYS:
        value = data.get(key)
        if isinstance(value, list):
            context[f"{key}_count"] = len(value)
            context[key] = value
    return context


def _bounded_refusal(payload: dict, context: dict) -> str:
    """Attach as much selector context as fits, dropping whole oversized fields explicitly.

    A field is never truncated: when the refusal would exceed the budget the largest remaining
    context value is dropped and its key is listed in `_omitted_context`, so the omission is
    reported instead of hidden. The fixed refusal fields are never dropped.
    """
    remaining = dict(context)
    omitted: list[str] = []
    while True:
        trial = dict(payload)
        trial.update(remaining)
        if omitted:
            trial["_omitted_context"] = sorted(omitted)
        if len(compact_json(trial)) <= MAX_RESPONSE_CHARS:
            return compact_json(trial)
        if not remaining:
            # Fixed refusal fields are bounded, so this keeps the guarantee unconditional.
            trial.pop("_omitted_context", None)
            return compact_json(trial)
        largest = max(remaining, key=lambda key: (len(compact_json({key: remaining[key]})), key))
        del remaining[largest]
        omitted.append(largest)


def _refuse_oversized_read(
    data: dict,
    label: str,
    suggestion: str,
    request_params: dict | None = None,
) -> str:
    """Refuse an oversized read that owns an explicit selector.

    The applicable selector is named instead of shortening the payload: a shortened array could be
    mistaken for a complete read, and the selector already exists to make the read affordable.
    """
    payload = {
        "success": False,
        "_error": "RESPONSE_TOO_LARGE",
        "_message": (
            f"{label} response exceeds {MAX_RESPONSE_CHARS} characters; "
            "the complete read was refused."
        ),
        "reader_complete": False,
        "_suggestion": suggestion,
    }
    return _bounded_refusal(payload, _selector_context(data, request_params))


def format_native_page(data: dict, qualified_command: str, params: dict) -> str:
    """Complete-or-refuse formatting for a native-owned page.

    A native page carries native totals/completeness and a continuation computed for the whole
    page, so it is never shortened here: the complete page is returned, or an explicitly
    incomplete refusal preserves the window/selector context, exposes no advancing continuation
    and names a smaller limit or field selection. Even a single oversized record refuses. The
    context is bounded: an oversized selector/echo value is dropped whole and named in
    `_omitted_context`, and the native window scalars win any collision with the request.
    """
    text = compact_json(data)
    if len(text) <= MAX_RESPONSE_CHARS:
        return text

    payload = {
        "success": False,
        "_error": "RESPONSE_TOO_LARGE",
        "_message": (
            f"{qualified_command} native page exceeds {MAX_RESPONSE_CHARS} characters; "
            "the complete native page was not returned."
        ),
        "reader_complete": False,
        "_native_page_omitted": True,
        "qualified_command": qualified_command,
        "_suggestion": (
            "Re-request with a smaller limit or select fewer fields; the response guard never "
            "shortens a native page because the continuation was computed for the full page."
        ),
    }
    context = _selector_context(data, params)
    # The refusal returns no rows, so it must not advertise progress through the rows it omitted.
    for key in _ADVANCING_CONTINUATION_KEYS:
        context.pop(key, None)
    return _bounded_refusal(payload, context)


def _bounded_detail_oversize(data: dict) -> str:
    """Explicit incomplete envelope for oversized detailed inspection.

    Detailed tracks are never silently cut: either the complete native page is returned or this
    summary envelope, so a partial page can never claim completeness.
    """
    counts = data.get("summary_counts")
    if not isinstance(counts, dict):
        counts = {
            key: data[key]
            for key in ("umg_binding_count", "movie_scene_binding_count", "track_count")
            if key in data
        }
    payload = {
        "success": False,
        "_error": "RESPONSE_TOO_LARGE",
        "_message": (
            "Detailed animation binding content exceeds the response limit. "
            "Re-request with a smaller limit, or omit include_track_content for the summary read."
        ),
        "reader_complete": False,
        "asset_path": data.get("asset_path"),
        "animation_name": data.get("animation_name"),
        "fingerprint": data.get("fingerprint"),
        "summary_counts": counts,
        "max_response_chars": MAX_RESPONSE_CHARS,
    }
    return compact_json(payload)


def _format_detailed_read(data: dict) -> str:
    """Complete-or-explicit-incomplete formatting for include_track_content reads."""
    if data.get("reader_complete") is False:
        # Native already stopped detail extraction at its own budget.
        return _bounded_detail_oversize(data)
    complete = dict(data)
    complete["reader_complete"] = True
    text = compact_json(complete)
    if len(text) <= MAX_RESPONSE_CHARS:
        return text
    return _bounded_detail_oversize(data)


def format_response(
    data: dict,
    tool_name: str,
    *,
    command: str | None = None,
    detail: bool = False,
    qualified_command: str | None = None,
    request_params: dict | None = None,
    pages: bool = False,
) -> str:
    """Serialize data to JSON, truncating array results if over size limit.

    If the response exceeds MAX_RESPONSE_CHARS:
    1. For mutation results with remaining_bindings, essential outcome fields
       are always preserved, and remaining_bindings is truncated with dedicated metadata.
    2. Reads that own an explicit selector are complete-or-refuse, naming that selector.
    3. For binding queries, nested track details are bounded first so canonical selectors
       remain retrievable under the 40k limit.
    4. Diagnostics are truncated separately with independent metadata without corrupting
       binding pagination.
    5. Paginated arrays are truncated with reconciled pagination metadata guaranteeing
       forward progress.

    Args:
        data: The response data dict.
        tool_name: Name of the tool for error messages, and the policy key for standalone reads
            that have no routed qualified command.
        command: The routed command name, used for dedicated authoring formatting.
        detail: True for include_track_content reads, which are formatted before the
            generic nested-track truncator as complete-or-explicit-incomplete.
        qualified_command: The exact routed read command (e.g. ``data.get_data_asset``), used to
            resolve the complete-or-refuse selector policy.
        request_params: The caller's selector/window, kept as context for refusals and errors.
        pages: True only when the caller's read pages with ``limit`` (cache-owned pagination
            owners). The generic truncation/refusal hints name ``limit`` only then; otherwise
            they name narrowing, because the native owner refuses an undeclared ``limit``.

    Returns:
        JSON string, guaranteed under MAX_RESPONSE_CHARS.
    """
    if qualified_command == "statetree.replace_node" and data.get("dry_run") is False and "replaced" in data:
        return _bound_replace_node_outcome(data)
    if command in ANIMATION_AUTHORING_COMMANDS:
        return _bound_authoring_response(data)
    if qualified_command in _USER_TYPE_UPDATE_COMMANDS:
        return _bound_user_type_update_outcome(data)
    if command in TAG_AUTHORING_COMMANDS or qualified_command in TAG_AUTHORING_QUALIFIED_COMMANDS:
        return _bound_tag_authoring_response(data)
    if detail:
        return _format_detailed_read(data)
    text = compact_json(data)
    if len(text) <= MAX_RESPONSE_CHARS:
        return text
    # Asset-owned serialized identities cannot be silently cut or treated as empty.
    state = data.get("property_binding_state")
    if isinstance(state, dict):
        bounded_state = {
            key: state[key]
            for key in ("scope", "total", "fingerprint")
            if key in state
        }
        bounded_state["reader_complete"] = False
        refusal = {
            "success": False,
            "_error": "RESPONSE_TOO_LARGE",
            "_message": (
                "Serialized binding inspection exceeds the response limit. "
                "Existing widgets can be inspected individually with get_widget; "
                "oversized orphan records cannot be retrieved through widget-scoped inspection."
            ),
            "property_binding_state": bounded_state,
        }
        if qualified_command == "umg.get_tree":
            refusal["_suggestion"] = (
                "Pass 'out_path' to write the complete tree, including the binding inventory, to a file."
            )
        return compact_json(refusal)

    fingerprint = data.get("fingerprint")
    signature = fingerprint.get("domain_signature") if isinstance(fingerprint, dict) else None
    if (
        isinstance(signature, dict)
        and signature.get("scope") == "umg.property_binding"
        and "changed" in data
    ):
        # Mutation already happened. Preserve its outcome even if an identity is huge.
        bounded = dict(data)
        bounded["reader_complete"] = False
        bounded["_binding_identity_truncated"] = True
        bounded["_message"] = "Mutation outcome retained; an oversized serialized identity was omitted."
        for key in ("before_binding", "binding"):
            if len(compact_json(bounded)) <= MAX_RESPONSE_CHARS:
                break
            if isinstance(bounded.get(key), dict):
                del bounded[key]
                bounded[f"_{key}_omitted"] = True
        return compact_json(bounded)


    # 1. Special handling for UMG animation binding mutation results:
    # Essential outcome fields must never be replaced with generic errors.
    if "remaining_bindings" in data and isinstance(data["remaining_bindings"], list):
        bindings = data["remaining_bindings"]
        original_total = data.get("_remaining_bindings_total", len(bindings))
        suggestion = "Use umg.list_animation_bindings to view the complete remaining bindings list."

        # Binary search for max remaining_bindings count that fits
        lo, hi = 0, len(bindings)
        best = -1
        best_candidate = None

        while lo <= hi:
            mid = (lo + hi) // 2
            trial = dict(data)
            trial["remaining_bindings"] = bindings[:mid]
            trial["_remaining_bindings_truncated"] = True
            trial["_remaining_bindings_total"] = original_total
            trial["_remaining_bindings_returned"] = mid
            trial["_suggestion"] = suggestion
            trial["_remaining_bindings_instructions"] = suggestion
            trial_text = compact_json(trial)
            if len(trial_text) <= MAX_RESPONSE_CHARS:
                best = mid
                best_candidate = trial
                lo = mid + 1
            else:
                hi = mid - 1

        if best_candidate is not None:
            logger.info(
                "Truncated remaining_bindings response for %s: %d -> %d items",
                tool_name, len(bindings), best,
            )
            return compact_json(best_candidate)

        # If even 0 remaining_bindings didn't fit, check if diagnostics can be truncated
        if "diagnostics" in data and isinstance(data["diagnostics"], list):
            diag = data["diagnostics"]
            lo, hi = 0, len(diag)
            best_diag_candidate = None
            while lo <= hi:
                mid = (lo + hi) // 2
                trial = dict(data)
                trial["remaining_bindings"] = []
                trial["_remaining_bindings_truncated"] = True
                trial["_remaining_bindings_total"] = original_total
                trial["_remaining_bindings_returned"] = 0
                trial["_suggestion"] = suggestion
                trial["_remaining_bindings_instructions"] = suggestion
                trial["diagnostics"] = diag[:mid]
                trial_text = compact_json(trial)
                if len(trial_text) <= MAX_RESPONSE_CHARS:
                    best_diag_candidate = trial
                    lo = mid + 1
                else:
                    hi = mid - 1

            if best_diag_candidate is not None:
                return compact_json(best_diag_candidate)

        # Fallback to minimal essential outcome envelope
        essential_keys = {
            "asset_path", "animation_name", "dry_run", "changed", "save_attempted", "saved",
            "fingerprint", "matched_selector", "before", "after", "scene_data_removed", "save_error",
        }
        outcome = {k: v for k, v in data.items() if k in essential_keys}
        outcome["remaining_bindings"] = []
        outcome["_remaining_bindings_truncated"] = True
        outcome["_remaining_bindings_total"] = original_total
        outcome["_remaining_bindings_returned"] = 0
        outcome["_suggestion"] = suggestion
        outcome["_remaining_bindings_instructions"] = suggestion
        return compact_json(outcome)

    # 2. Reads that own an explicit selector are complete-or-refuse: name the selector instead of
    # shortening an array that would then look like a complete read. Native error envelopes are
    # never converted into a refusal.
    policy = _COMPLETE_OR_REFUSE_POLICIES.get(qualified_command or tool_name)
    if qualified_command == "umg.get_live_tree" and (request_params or {}).get("compact"):
        policy = _COMPACT_LIVE_TREE_SELECTOR
    if policy is not None and not data.get("_error"):
        return _refuse_oversized_read(
            data,
            qualified_command or tool_name,
            policy,
            request_params,
        )

    working_data = dict(data)

    # 3. Bound nested tracks in bindings if present and oversized
    if "bindings" in working_data and isinstance(working_data["bindings"], list):
        max_nested_tracks = 0
        for b in working_data["bindings"]:
            if isinstance(b, dict) and isinstance(b.get("tracks"), list):
                max_nested_tracks = max(max_nested_tracks, len(b["tracks"]))

        if max_nested_tracks > 5:
            # Binary search max tracks per binding
            lo, hi = 0, max_nested_tracks
            best_track_limit = -1
            best_bounded = None
            while lo <= hi:
                mid = (lo + hi) // 2
                trial = _bound_nested_tracks(working_data, mid)
                trial_text = compact_json(trial)
                if len(trial_text) <= MAX_RESPONSE_CHARS:
                    best_track_limit = mid
                    best_bounded = trial
                    lo = mid + 1
                else:
                    hi = mid - 1

            if best_bounded is not None:
                logger.info(
                    "Bounded nested tracks for %s: max %d tracks",
                    tool_name, best_track_limit,
                )
                return compact_json(best_bounded)

            # If even bounding tracks didn't completely fit, use 5 tracks as bounded baseline
            working_data = _bound_nested_tracks(working_data, 5)

    # 4. Truncate diagnostics separately if present and oversized (without corrupting binding pagination)
    if "diagnostics" in working_data and isinstance(working_data["diagnostics"], list) and len(working_data["diagnostics"]) > 0:
        diag = working_data["diagnostics"]
        orig_diag_count = len(diag)
        lo, hi = 0, orig_diag_count
        best_diag_count = -1
        best_diag_candidate = None
        while lo <= hi:
            mid = (lo + hi) // 2
            trial = dict(working_data)
            trial["diagnostics"] = diag[:mid]
            trial["_diagnostics_truncated"] = True
            trial["_diagnostics_total"] = orig_diag_count
            trial["_diagnostics_returned"] = mid
            trial_text = compact_json(trial)
            if len(trial_text) <= MAX_RESPONSE_CHARS:
                best_diag_count = mid
                best_diag_candidate = trial
                lo = mid + 1
            else:
                hi = mid - 1

        if best_diag_candidate is not None:
            logger.info(
                "Truncated diagnostics for %s: %d -> %d items",
                tool_name, orig_diag_count, best_diag_count,
            )
            return compact_json(best_diag_candidate)

        # If even 0 diagnostics doesn't fit, remove diagnostics from working_data
        working_data = dict(working_data)
        working_data["diagnostics"] = []
        working_data["_diagnostics_truncated"] = True
        working_data["_diagnostics_total"] = orig_diag_count
        working_data["_diagnostics_returned"] = 0

    # 5. Truncate the primary array (with pagination reconciliation if applicable)
    # Determine which array pagination belongs to
    paginated_key = None
    if "pagination" in working_data and isinstance(working_data["pagination"], dict):
        if "bindings" in working_data and isinstance(working_data["bindings"], list):
            paginated_key = "bindings"
        else:
            # Match by length or limit
            for k, v in working_data.items():
                if isinstance(v, list) and len(v) > 0:
                    paginated_key = k
                    break

    array_key = paginated_key or _find_largest_list(working_data)

    if array_key is None or not isinstance(working_data.get(array_key), list) or len(working_data[array_key]) == 0:
        logger.warning(
            "Response for %s is %d chars with no truncatable array",
            tool_name, len(compact_json(working_data)),
        )
        return compact_json({
            "success": False,
            "_error": "RESPONSE_TOO_LARGE",
            "_message": (
                f"{tool_name} response exceeds {MAX_RESPONSE_CHARS} characters and has no "
                "truncatable array; the complete result was refused."
            ),
            "_size": len(compact_json(working_data)),
            "_suggestion": _TRUNCATION_HINT if pages else _NARROWING_HINT,
        })

    target_list = working_data[array_key]
    original_count = len(target_list)

    lo, hi = 0, original_count
    best = 0
    while lo <= hi:
        mid = (lo + hi) // 2
        trial = dict(working_data)
        trial[array_key] = target_list[:mid]
        if array_key == paginated_key and "pagination" in trial and isinstance(trial["pagination"], dict):
            p = dict(trial["pagination"])
            p_offset = p.get("offset", 0)
            p_total = p.get("total", original_count)
            p["returned"] = mid
            if p_offset + mid < p_total:
                p["next_offset"] = p_offset + mid
                p["is_complete"] = False
            else:
                p["next_offset"] = None
                p["is_complete"] = True
            trial["pagination"] = p
        trial["_truncated"] = {
            "original_count": original_count,
            "returned_count": mid,
            "suggestion": _TRUNCATION_HINT if pages else _NARROWING_HINT,
        }
        trial_text = compact_json(trial)
        if len(trial_text) <= MAX_RESPONSE_CHARS:
            best = mid
            lo = mid + 1
        else:
            hi = mid - 1

    if best == 0:
        logger.warning(
            "Response for %s cannot fit even a single item of %s under %d chars",
            tool_name, array_key, MAX_RESPONSE_CHARS,
        )
        return compact_json({
            "success": False,
            "_error": "RESPONSE_TOO_LARGE",
            "_message": (
                f"{tool_name} response exceeds {MAX_RESPONSE_CHARS} characters and no entry of "
                f"'{array_key}' fits; the complete result was refused."
            ),
            "_size": len(compact_json(working_data)),
            "_suggestion": f"Individual entries in '{array_key}' exceed size limit. Reduce nested fields or query with smaller scope.",
        })

    truncated = dict(working_data)
    truncated[array_key] = target_list[:best]
    if array_key == paginated_key and "pagination" in truncated and isinstance(truncated["pagination"], dict):
        p = dict(truncated["pagination"])
        p_offset = p.get("offset", 0)
        p_total = p.get("total", original_count)
        p["returned"] = best
        if p_offset + best < p_total:
            p["next_offset"] = p_offset + best
            p["is_complete"] = False
        else:
            p["next_offset"] = None
            p["is_complete"] = True
        truncated["pagination"] = p
    truncated["_truncated"] = {
        "original_count": original_count,
        "returned_count": best,
        "suggestion": _TRUNCATION_HINT if pages else _NARROWING_HINT,
    }

    logger.info(
        "Truncated %s response for %s: %d -> %d items",
        array_key, tool_name, original_count, best,
    )
    return compact_json(truncated)
