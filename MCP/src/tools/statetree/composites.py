"""Composite helpers for high-level StateTree creation and updates."""

from __future__ import annotations

import json
import logging
from typing import Any

from cortex_mcp.tcp_client import UECommandError, UECommandNotDispatchedError, UEConnection
from cortex_mcp.tool_output import CONNECTION_ERROR_CODE, canonical_failure, static_dry_run_payload

from .preflight import PlannedTree, Step, check_property_names, needs_nodes, synthesize_steps

logger = logging.getLogger(__name__)

_VALID_MODES = {"create", "update"}
# Params (also inside add_binding's target/source and a transition's delegate) that may name an alias.
_REFERENCE_KEYS = ("node_id", "transition_id", "new_transition_id")


class _ComposeFailure(RuntimeError):
    """A command that did not succeed, with what is known about it."""

    def __init__(
        self,
        command: str,
        message: str,
        *,
        code: str = "INVALID_OPERATION",
        details: dict[str, Any] | None = None,
        response: dict[str, Any] | None = None,
        unknown: bool = False,
    ):
        super().__init__(message)
        self.command = command
        self.code = code
        self.details = details or {}
        self.response = response or {}
        # The command was sent and no answer arrived: it may have run, or still run.
        self.unknown = unknown


def _coerce_response(response: Any) -> dict[str, Any]:
    """Normalize TCP responses to dictionaries."""
    if isinstance(response, str):
        return json.loads(response)
    if isinstance(response, dict):
        return response
    raise TypeError(f"Unsupported response type: {type(response)!r}")


def _extract_data(response: dict[str, Any]) -> dict[str, Any]:
    """Return the payload dict from a command response."""
    data = response.get("data", response)
    return data if isinstance(data, dict) else {}


def _error_message(response: dict[str, Any], fallback: str) -> str:
    """Extract the most specific error message available."""
    return (
        response.get("error")
        or response.get("error_message")
        or _extract_data(response).get("error")
        or fallback
    )


def _failure_code(response: dict[str, Any], fallback: str = "INVALID_OPERATION") -> str:
    """The native code carried by a failed response, or the compose refusal code."""
    error = response.get("error")
    code = error.get("code") if isinstance(error, dict) else response.get("error_code")
    return code if isinstance(code, str) and code else fallback


def _validate_compose_spec(
    *,
    mode: str,
    asset_path: str,
    schema_class: str,
    expected_fingerprint: dict[str, Any] | None,
) -> None:
    """Validate top-level compose arguments."""
    if mode not in _VALID_MODES:
        raise ValueError("mode must be 'create' or 'update'")
    if not asset_path:
        raise ValueError("Missing required field: asset_path")
    if mode == "create" and not schema_class:
        raise ValueError("Missing required field: schema_class (required in create mode)")
    if mode == "update" and expected_fingerprint is None:
        raise ValueError("Missing required field: expected_fingerprint (required in update mode)")


def _send(connection: UEConnection, command: str, params: dict[str, Any], *, write: bool = True) -> dict[str, Any]:
    """Send a StateTree command and return its data; raise _ComposeFailure otherwise.

    A write is sent once: replaying it after a lost connection would report an applied step as refused.
    """
    qualified = f"statetree.{command}"
    send = connection.send_command_once if write else connection.send_command
    try:
        response = _coerce_response(send(qualified, params))
    except UECommandError as exc:
        error = {"code": exc.code, "message": exc.message, "details": exc.details}
        raise _ComposeFailure(
            qualified, exc.message, code=exc.code, details=exc.details,
            response={"success": False, "error": error},
        ) from exc
    except UECommandNotDispatchedError as exc:
        raise _ComposeFailure(qualified, str(exc), code=CONNECTION_ERROR_CODE) from exc
    except ConnectionError as exc:
        raise _ComposeFailure(qualified, str(exc), code=CONNECTION_ERROR_CODE, unknown=True) from exc
    if response.get("success", True) is False:
        raise _ComposeFailure(
            qualified,
            _error_message(response, f"{qualified} failed"),
            code=_failure_code(response),
            response=response,
        )
    return _extract_data(response)


def _resolve_references(params: dict[str, Any], ids: dict[str, str]) -> dict[str, Any]:
    """Replace aliases by the ids their steps created."""
    resolved = dict(params)
    for key in _REFERENCE_KEYS:
        if isinstance(resolved.get(key), str):
            resolved[key] = ids.get(resolved[key], resolved[key])
    for key in ("target", "source", "delegate"):
        if isinstance(resolved.get(key), dict):
            resolved[key] = _resolve_references(resolved[key], ids)
    return resolved


def _public_aliases(ids: dict[str, str]) -> dict[str, str]:
    return {alias: created for alias, created in ids.items() if not alias.startswith("#")}


def _plan(
    connection: UEConnection,
    tree: PlannedTree,
    steps: list[Step],
    *,
    mode: str,
    asset_path: str,
    schema_class: str,
    root_name: str,
    expected_fingerprint: dict[str, Any] | None,
) -> None:
    """Check every step before any write; only reads are sent."""
    if mode == "create":
        tree.seed_new_asset(root_name)
    else:
        dump = _send(
            connection,
            "dump_tree",
            {
                "asset_path": asset_path,
                "include_transitions": True,
                "include_nodes": any(needs_nodes(step) for step in steps),
            },
            write=False,
        )
        if dump.get("fingerprint") != expected_fingerprint:
            raise ValueError("Expected fingerprint does not match current StateTree fingerprint")
        tree.seed_from_dump(dump)

    for index, step in enumerate(steps):
        try:
            tree.apply(step)
        except ValueError as exc:
            raise ValueError(f"{step.command} (step {index}): {exc}") from exc

    schema = {"schema_class": schema_class} if mode == "create" else {"asset_path": asset_path}
    described = {
        (slot, class_path): _send(
            connection,
            "describe_node_class",
            {"slot": slot, **({"class": class_path} if class_path else {}), **schema},
            write=False,
        )
        for slot, class_path in tree.checks.types
    }
    check_property_names(tree.checks, described)


def _delete_created_asset(
    connection: UEConnection,
    asset_path: str,
    fingerprint: dict[str, Any] | None,
    failure: _ComposeFailure,
) -> dict[str, Any]:
    """Best-effort removal of the asset this call created, after a later step was refused."""
    # A refused compile changes the fingerprint and reports the new one.
    compile_details = failure.details.get("compile")
    reported = failure.details.get("fingerprint") or (
        compile_details.get("fingerprint") if isinstance(compile_details, dict) else None
    )
    fingerprint = reported or fingerprint
    cleanup: dict[str, Any] = {"attempted": True, "command": "statetree.delete_asset"}
    for attempt in range(2):
        params: dict[str, Any] = {"asset_path": asset_path, "force": True}
        if fingerprint is not None:
            params["expected_fingerprint"] = fingerprint
        cleanup["params"] = params
        try:
            return {**cleanup, "success": True, "result": _send(connection, "delete_asset", params)}
        except _ComposeFailure as exc:
            fingerprint = exc.details.get("current_fingerprint")
            if attempt == 0 and exc.code == "STALE_PRECONDITION" and fingerprint:
                continue
            logger.warning("StateTree cleanup failed for %s: %s", asset_path, exc)
            return {**cleanup, "success": False, "error": str(exc)}


def _failed_step_outcome(connection: UEConnection, asset_path: str, fingerprint: dict[str, Any] | None) -> str:
    """Whether a refused step left the tree as the last committed one did."""
    try:
        dump = _send(
            connection,
            "dump_tree",
            {"asset_path": asset_path, "include_transitions": False, "include_nodes": False},
            write=False,
        )
    except _ComposeFailure:
        return "unknown"
    return "not_applied" if dump.get("fingerprint") == fingerprint else "partially_applied"


def register_statetree_composite_tools(mcp, connection: UEConnection) -> None:
    """Register high-level StateTree composite helpers."""

    @mcp.tool()
    def create_statetree_tree(
        asset_path: str,
        mode: str = "create",
        schema_class: str = "",
        root_name: str = "",
        validate: bool = True,
        compile: bool = True,
        save: bool = True,
        operations: list[dict] | None = None,
        states: list[dict] | None = None,
        transitions: list[dict] | None = None,
        removals: dict | list[dict] | None = None,
        expected_fingerprint: dict | None = None,
        nodes: list[dict] | None = None,
        bindings: list[dict] | None = None,
        node_removals: list[dict] | None = None,
        dry_run: bool = False,
    ) -> str:
        """Create or update a StateTree asset from a validated mutation plan."""
        try:
            _validate_compose_spec(
                mode=mode,
                asset_path=asset_path,
                schema_class=schema_class,
                expected_fingerprint=expected_fingerprint,
            )
            steps = synthesize_steps(
                operations=operations,
                node_removals=node_removals,
                removals=removals,
                states=states,
                transitions=transitions,
                nodes=nodes,
                bindings=bindings,
            )
            tree = PlannedTree(steps)
        except (TypeError, ValueError) as exc:
            return json.dumps(canonical_failure(
                "INVALID_FIELD",
                str(exc),
                {"mode": mode, "asset_path": asset_path},
            ))

        current_fingerprint = dict(expected_fingerprint) if expected_fingerprint is not None else None
        completed_steps = 0
        total_steps = len(steps) + (1 if mode == "create" else 0) + (1 if validate else 0) + (1 if compile else 0)
        created_asset = False
        writing = False
        saved = False
        ids: dict[str, str] = {}
        committed: list[dict[str, Any]] = []
        validation_data: dict[str, Any] = {}
        compile_data: dict[str, Any] = {}
        create_params: dict[str, Any] = {"asset_path": asset_path, "schema_class": schema_class, "save": False}
        if root_name:
            create_params["root_name"] = root_name

        try:
            _plan(
                connection,
                tree,
                steps,
                mode=mode,
                asset_path=asset_path,
                schema_class=schema_class,
                root_name=root_name,
                expected_fingerprint=current_fingerprint,
            )

            if dry_run:
                planned = [
                    {"command": f"statetree.{step.command}", "params": step.params, "alias": step.alias}
                    for step in steps
                ]
                if mode == "create":
                    _send(connection, "create_asset", {**create_params, "dry_run": True}, write=False)
                    planned.insert(0, {"command": "statetree.create_asset", "params": create_params})
                return json.dumps({
                    **static_dry_run_payload(planned, total_steps),
                    "mode": mode,
                    "asset_path": asset_path,
                })

            writing = True
            if mode == "create":
                create_data = _send(connection, "create_asset", create_params)
                asset_path = create_data.get("asset_path", asset_path)
                current_fingerprint = create_data.get("fingerprint", current_fingerprint)
                created_asset = True
                completed_steps += 1

            for index, step in enumerate(steps):
                params = _resolve_references(step.params, ids)
                if step.command == "set_transition_properties" and isinstance(params.get("properties"), dict):
                    params["properties"] = _resolve_references(params["properties"], ids)
                params["asset_path"] = asset_path
                if current_fingerprint is not None and "expected_fingerprint" not in params:
                    params["expected_fingerprint"] = current_fingerprint
                params.setdefault("compile", False)
                params.setdefault("save", bool(save and not validate and not compile and index == len(steps) - 1))

                data = _send(connection, step.command, params)
                current_fingerprint = data.get("fingerprint", current_fingerprint)
                saved = saved or (bool(params["save"]) and data.get("saved") is not False)
                if step.alias is not None:
                    id_key = "node_id" if step.command == "add_node" else "transition_id"
                    if not data.get(id_key):
                        raise _ComposeFailure(f"statetree.{step.command}", f"statetree.{step.command} returned no {id_key}")
                    ids[step.alias] = data[id_key]
                committed.append({
                    "index": index,
                    "command": f"statetree.{step.command}",
                    "alias": step.alias if step.alias in _public_aliases(ids) else None,
                    "id": data.get("node_id") or data.get("transition_id") or data.get("binding_id") or data.get("state_id"),
                })
                completed_steps += 1

            if validate:
                validate_params: dict[str, Any] = {"asset_path": asset_path, "save": bool(save and not compile)}
                if current_fingerprint is not None:
                    validate_params["expected_fingerprint"] = current_fingerprint
                validation_data = _send(connection, "validate_asset", validate_params)
                current_fingerprint = validation_data.get("fingerprint", current_fingerprint)
                saved = saved or validate_params["save"]
                completed_steps += 1

            if compile:
                compile_params: dict[str, Any] = {"asset_path": asset_path, "save": save}
                if current_fingerprint is not None:
                    compile_params["expected_fingerprint"] = current_fingerprint
                compile_data = _send(connection, "compile", compile_params)
                current_fingerprint = compile_data.get("fingerprint", current_fingerprint)
                saved = saved or bool(save)
                completed_steps += 1

            return json.dumps(
                {
                    "success": True,
                    "mode": mode,
                    "asset_path": asset_path,
                    "completed_steps": completed_steps,
                    "total_steps": total_steps,
                    "operations_executed": len(steps),
                    "aliases": _public_aliases(ids),
                    "saved": saved,
                    "fingerprint": current_fingerprint,
                    "validation": validation_data,
                    "compile": compile_data,
                }
            )
        except ValueError as exc:
            return json.dumps(canonical_failure(
                "INVALID_FIELD",
                str(exc),
                {
                    "mode": mode,
                    "asset_path": asset_path,
                    "completed_steps": completed_steps,
                    "total_steps": total_steps,
                    "fingerprint": current_fingerprint,
                },
            ))
        except _ComposeFailure as exc:
            failed_step: dict[str, Any] = {"command": exc.command, "error": str(exc), "response": exc.response}
            cleanup: dict[str, Any] | None = None
            if exc.unknown and writing:
                failed_step["outcome"] = "unknown"
                if mode == "create":
                    cleanup = {
                        "attempted": False,
                        "reason": "No response: the command may still run. Check the asset and delete it yourself.",
                    }
            elif created_asset:
                cleanup = _delete_created_asset(connection, asset_path, current_fingerprint, exc)
            elif writing and mode == "update":
                failed_step["outcome"] = _failed_step_outcome(connection, asset_path, current_fingerprint)

            details: dict[str, Any] = {
                "mode": mode,
                "asset_path": asset_path,
                "summary": f"statetree_compose failed during {exc.command}",
                "completed_steps": completed_steps,
                "total_steps": total_steps,
                "failed_step": failed_step,
                "fingerprint": current_fingerprint,
                "cleanup": cleanup,
                "aliases": _public_aliases(ids),
                "committed_steps": committed,
                "saved": saved,
            }
            if mode == "update" and committed and not saved:
                details["hint"] = (
                    "committed_steps are unsaved in editor memory: undo them in the editor (one undo step each), "
                    "or discard every unsaved change to the asset with core_cmd reload_asset"
                )
            return json.dumps(canonical_failure(exc.code, str(exc), details))
