"""MCP composite tools for high-level Blueprint graph creation."""

import json
import logging
from typing import Any
from cortex_mcp.verification import VERIFICATION_TIMEOUT
from cortex_mcp.verification.blueprint import BP_CLASS_MAP as _BP_CLASS_MAP, verify_blueprint
from cortex_mcp.tcp_client import UECommandError, UEConnection
from cortex_mcp.tool_output import (
    CONNECTION_ERROR_CODE,
    batch_step_warnings,
    canonical_failure,
    failed_step_code,
    undo_contract,
)

logger = logging.getLogger(__name__)

_VALID_BP_TYPES = {"Actor", "Component", "Interface", "FunctionLibrary"}


def _resolve_class_name(short_name: str) -> str:
    """Resolve short class name to full UE K2Node class name."""
    if short_name in _BP_CLASS_MAP:
        return _BP_CLASS_MAP[short_name]
    if short_name.startswith("UK2Node_"):
        return short_name
    raise ValueError(
        f"Unknown node class '{short_name}'. "
        f"Known short names: {sorted(_BP_CLASS_MAP.keys())}. "
        f"Or pass a full UK2Node_* class name directly."
    )


def _contains_ref_syntax(value):
    """Check if value or any nested element contains $steps[ syntax."""
    if isinstance(value, str):
        return "$steps[" in value
    elif isinstance(value, list):
        return any(_contains_ref_syntax(v) for v in value)
    elif isinstance(value, dict):
        return any(_contains_ref_syntax(v) for v in value.values())
    return False


# Function-spec fields the old spec documented but blueprint.add_function never read; the declared command
# contract now refuses them, so the composite refuses them up front instead of sending them.
_UNSUPPORTED_FUNCTION_FIELDS = ("is_pure", "access")


def _timeline_names(nodes: list[dict]) -> list:
    """params.timeline_name of every Timeline node, in spec order (None when missing)."""
    return [
        (node.get("params") or {}).get("timeline_name")
        for node in nodes
        if _BP_CLASS_MAP.get(node["class"], node["class"]) == "UK2Node_Timeline"
    ]


def _validate_spec(
    name: str,
    path: str,
    bp_type: str = "Actor",
    variables: list[dict] | None = None,
    functions: list[dict] | None = None,
    nodes: list[dict] | None = None,
    connections: list[dict] | None = None,
    parent_class: str = "",
):
    """Validate the Blueprint graph creation spec. Raises ValueError on invalid spec."""
    if not name:
        raise ValueError("Missing required field: name")
    if not path:
        raise ValueError("Missing required field: path")
    if bp_type == "Widget":
        raise ValueError("type 'Widget' is not supported here. Use widget_compose instead.")
    if bp_type not in _VALID_BP_TYPES:
        raise ValueError(f"type must be one of {sorted(_VALID_BP_TYPES)}")

    variables = variables or []
    functions = functions or []
    nodes = nodes or []
    connections = connections or []

    # Variable name uniqueness
    var_names = [v.get("name", "") for v in variables]
    if len(var_names) != len(set(var_names)):
        raise ValueError("Duplicate variable names in spec")

    # Function name uniqueness
    func_names = [f.get("name", "") for f in functions]
    if len(func_names) != len(set(func_names)):
        raise ValueError("Duplicate function names in spec")
    for func in functions:
        refused = [field for field in _UNSUPPORTED_FUNCTION_FIELDS if field in func]
        if refused:
            raise ValueError(
                f"Function '{func.get('name', '')}' sets {', '.join(refused)}: blueprint.add_function does not "
                "accept these fields, so a function spec takes only name"
            )

    # Node validation
    node_names = []
    for i, node in enumerate(nodes):
        if "class" not in node:
            raise ValueError(f"Node at index {i} missing 'class' field")
        n = (node.get("name") or "").strip() or f"Node_{i}"
        node_names.append(n)

    if len(node_names) != len(set(node_names)):
        raise ValueError("Duplicate node names in spec")

    # Timeline validation: compose creates the template each Timeline node needs.
    timeline_names = _timeline_names(nodes)
    if not all(isinstance(n, str) and n.strip() for n in timeline_names):
        raise ValueError("Timeline requires params.timeline_name, a non-blank string")
    if len(timeline_names) != len({n.lower() for n in timeline_names}):
        raise ValueError("Duplicate params.timeline_name: a Blueprint has one node per timeline")
    # parent_class overrides type, and only the editor knows whether it is Actor-based.
    if timeline_names and bp_type != "Actor" and not parent_class:
        raise ValueError(f"Timeline needs an Actor-based Blueprint, not type '{bp_type}'")

    # Connection validation
    node_name_set = set(node_names)
    for conn in connections:
        if "from" not in conn or "to" not in conn:
            raise ValueError("Connection missing 'from' or 'to' field")

        src_parts = conn["from"].split(".", 1)
        tgt_parts = conn["to"].split(".", 1)
        if len(src_parts) != 2:
            raise ValueError(f"Invalid 'from' format: {conn['from']} (expected 'NodeName.PinName')")
        if len(tgt_parts) != 2:
            raise ValueError(f"Invalid 'to' format: {conn['to']} (expected 'NodeName.PinName')")

        # Every referenced node must exist in the spec: create mode has no pre-existing graph.
        if src_parts[0] not in node_name_set:
            raise ValueError(f"Unknown source node: {src_parts[0]}")
        if tgt_parts[0] not in node_name_set:
            raise ValueError(f"Unknown target node: {tgt_parts[0]}")

    # No $steps[ in user params or pin_values
    for node in nodes:
        for key, value in (node.get("params") or {}).items():
            if _contains_ref_syntax(value):
                raise ValueError(
                    f"Node '{node.get('name')}' param '{key}' contains '$steps[' "
                    f"which conflicts with batch $ref syntax"
                )
        for key, value in (node.get("pin_values") or {}).items():
            if _contains_ref_syntax(value):
                raise ValueError(
                    f"Node '{node.get('name')}' pin_value '{key}' contains '$steps[' "
                    f"which conflicts with batch $ref syntax"
                )
        for key, value in (node.get("pin_text_values") or {}).items():
            if _contains_ref_syntax(value):
                raise ValueError(
                    f"Node '{node.get('name')}' pin_text_value '{key}' contains '$steps[' "
                    f"which conflicts with batch $ref syntax"
                )
        duplicate_text_pins = set((node.get("pin_values") or {}).keys()) & set((node.get("pin_text_values") or {}).keys())
        if duplicate_text_pins:
            raise ValueError(
                f"Node '{node.get('name')}' sets both pin_values and pin_text_values for: "
                f"{', '.join(sorted(duplicate_text_pins))}"
            )


def _build_batch_commands(
    name: str,
    path: str,
    bp_type: str,
    variables: list[dict],
    functions: list[dict],
    nodes: list[dict],
    connections: list[dict],
    graph_name: str,
    parent_class: str = "",
    graph_kind: str = "",
    owning_interface: str = "",
) -> list[dict]:
    """Translate a Blueprint creation spec into batch commands with $ref wiring."""
    path = path.rstrip("/")
    graph_kind = graph_kind.strip()
    owning_interface = owning_interface.strip()
    commands: list[dict] = []

    # Step 0: create blueprint; the asset path of every later step comes from its result.
    create_params: dict = {"name": name, "path": path, "type": bp_type}
    if parent_class:
        create_params["parent_class"] = parent_class
    commands.append({"command": "blueprint.create", "params": create_params})
    asset_path_ref = "$steps[0].data.asset_path"

    # Steps 1..V: add variables
    for var in variables:
        var_params: dict[str, Any] = {
            "asset_path": asset_path_ref,
            "name": var["name"],
            "type": var.get("type", "bool"),
        }
        if "default_value" in var:
            var_params["default_value"] = var["default_value"]
        if "is_exposed" in var:
            var_params["is_exposed"] = var["is_exposed"]
        if "category" in var:
            var_params["category"] = var["category"]
        commands.append({"command": "blueprint.add_variable", "params": var_params})

    # Steps V+1..V+F: add functions
    for func in functions:
        func_params: dict[str, Any] = {
            "asset_path": asset_path_ref,
            "name": func["name"],
        }
        commands.append({"command": "blueprint.add_function", "params": func_params})

    # A new Blueprint has no timeline template, and graph.add_node requires one.
    for timeline_name in _timeline_names(nodes):
        commands.append({
            "command": "blueprint.configure_timeline",
            "params": {"asset_path": asset_path_ref, "timeline_name": timeline_name},
        })

    # Build node_name -> step_index map dynamically to stay correct if
    # variable/function command count ever changes conditionally.
    node_name_to_step: dict[str, int] = {}
    base_node_step = len(commands)

    # Steps base..base+N: add nodes
    for i, node in enumerate(nodes):
        node_name = (node.get("name") or "").strip() or f"Node_{i}"
        step_index = base_node_step + i
        node_name_to_step[node_name] = step_index

        add_params: dict[str, Any] = {
            "asset_path": asset_path_ref,
            "node_class": _resolve_class_name(node["class"]),
            "graph_name": graph_name,
        }
        if node.get("params"):
            add_params["params"] = node["params"]
        commands.append({"command": "graph.add_node", "params": add_params})

    # Steps: set pin values
    for i, node in enumerate(nodes):
        node_name = (node.get("name") or "").strip() or f"Node_{i}"
        pin_values = node.get("pin_values")
        if not pin_values:
            continue
        step_index = node_name_to_step[node_name]
        for pin_name, value in pin_values.items():
            pin_params: dict[str, Any] = {
                "asset_path": asset_path_ref,
                "node_id": f"$steps[{step_index}].data.node_id",
                "graph_name": graph_name,
                "pin_name": pin_name,
                "value": value,
            }
            commands.append({
                "command": "graph.set_pin_value",
                "params": pin_params,
            })

    for i, node in enumerate(nodes):
        node_name = (node.get("name") or "").strip() or f"Node_{i}"
        pin_text_values = node.get("pin_text_values")
        if not pin_text_values:
            continue
        step_index = node_name_to_step[node_name]
        for pin_name, text in pin_text_values.items():
            pin_params: dict[str, Any] = {
                "asset_path": asset_path_ref,
                "node_id": f"$steps[{step_index}].data.node_id",
                "graph_name": graph_name,
                "pin_name": pin_name,
                "text": text,
            }
            if graph_kind:
                pin_params["graph_kind"] = graph_kind
            if owning_interface:
                pin_params["owning_interface"] = owning_interface
            commands.append({
                "command": "graph.set_pin_value",
                "params": pin_params,
            })

    # Steps: connections
    for conn in connections:
        src_parts = conn["from"].split(".", 1)
        tgt_parts = conn["to"].split(".", 1)
        if src_parts[0] in node_name_to_step:
            src_ref = f"$steps[{node_name_to_step[src_parts[0]]}].data.node_id"
        else:
            src_ref = src_parts[0]
        if tgt_parts[0] in node_name_to_step:
            tgt_ref = f"$steps[{node_name_to_step[tgt_parts[0]]}].data.node_id"
        else:
            tgt_ref = tgt_parts[0]

        connect_params: dict[str, Any] = {
            "asset_path": asset_path_ref,
            "source_node": src_ref,
            "source_pin": src_parts[1],
            "target_node": tgt_ref,
            "target_pin": tgt_parts[1],
            "graph_name": graph_name,
        }
        commands.append({
            "command": "graph.connect",
            "params": connect_params,
        })

    # Layout is part of the compose transaction: a separate call would be a second undo entry.
    # It is last so a layout-only failure cannot fail any later compose step.
    if nodes:
        commands.append({
            "command": "graph.auto_layout",
            "params": {
                "asset_path": asset_path_ref,
                "graph_name": graph_name,
            },
        })

    return commands


_UPDATE_ROUTE_GUIDANCE = (
    "Blueprint updates run through one reviewed graph patch instead: call "
    "blueprint_compose(mode='update', asset_path=<asset>, patch={...}) or "
    "graph_cmd('apply_patch', {...}) with a graph.apply_patch envelope. The legacy batch update "
    "route was removed and is never used as a fallback."
)


def register_blueprint_composite_tools(mcp, connection: UEConnection):
    """Register Blueprint composite MCP tools."""

    @mcp.tool()
    def create_blueprint_graph(
        name: str = "",
        path: str = "",
        type: str = "Actor",
        parent_class: str = "",
        variables: list[dict] = None,
        functions: list[dict] = None,
        graph_name: str = "EventGraph",
        nodes: list[dict] = None,
        connections: list[dict] = None,
        mode: str = "create",
        asset_path: str = "",
        subgraph_path: str = "",
        graph_kind: str = "",
        owning_interface: str = "",
        expected_fingerprint: dict | None = None,
    ) -> str:
        """Create a Blueprint with variables, functions, and graph logic in a single operation.

        Creates a new Blueprint asset, adds variables, functions, graph nodes, sets pin values,
        and wires connections. The generated steps run as one stop-on-error batch, and a partial
        asset is deleted when a step fails; this is recovery, not an atomic transaction.

        Use this instead of chaining blueprint_cmd calls when building a Blueprint from
        scratch. Creating a Blueprint is the only mode this helper supports: updating an
        existing Blueprint runs through one reviewed graph.apply_patch envelope (see
        blueprint_compose mode='update' with a `patch`).
        Args:
            name: Blueprint name (e.g., "BP_HealthSystem")
            path: Directory path (e.g., "/Game/Blueprints/")
            type: Blueprint base type: Actor, Component, Interface, FunctionLibrary
                  (for Widget Blueprints use widget_compose instead)
            parent_class: Optional C++ parent class path (e.g., "/Script/Engine.Character").
                          When set, overrides the base type selection.
            variables: Array of variable specs with:
                - name: Variable name
                - type: Variable type (float, int, bool, string, Vector, etc.)
                - default_value: Optional default value as string
                - category: Optional category name
            functions: Array of function specs with:
                - name: Function name
                (a function spec takes only name; is_pure and access are refused)
                A name that overridable parent_class or an implemented interface declares is
                refused here by blueprint.add_function; create the asset, then run
                blueprint_cmd add_function_override to build the parent-signature function graph.
            graph_name: Target graph name (default: "EventGraph")
            nodes: Array of node specs with:
                - name: Unique identifier for referencing in connections
                - class: Node class short name. Common classes:
                    Event, CustomEvent, CallFunction, Branch, Sequence,
                    VariableGet, VariableSet, SpawnActor, CastTo,
                    Timeline (requires params.timeline_name; Actor-based only; the new
                        timeline has no tracks),
                    MacroInstance (requires params.macro_path),
                    AddDelegate/BindEvent (requires params.delegate_name + optional params.delegate_class),
                    RemoveDelegate/UnbindEvent (same params as AddDelegate),
                    ClearDelegate/UnbindAllEvents (same params as AddDelegate),
                    CreateDelegate/CreateEvent (optional params.function_name — bare name only,
                        NOT ClassName.FunctionName format).
                    Note: ForEach is a MacroInstance with params.macro_path
                    "/Engine/EditorBlueprintResources/StandardMacros.StandardMacros:ForEachLoop"
                - params: Optional dict of node-specific params (e.g., {"function_name": "KismetSystemLibrary.PrintString"})
                - pin_values: Optional dict of pin default values (e.g., {"InString": "Hello!"})
                - pin_text_values: Optional dict of FText pin descriptors.
                  Use {"InText": {"type": "FText", "source_kind": "string_table",
                  "value": "Pay", "string_table": {"table_id": "/Game/UI/ST_UI.ST_UI",
                  "key": "Mail.Button.Pay"}}} for StringTable-backed text.
            connections: Array of connection specs using "NodeName.PinName" format:
                - from: Source "NodeName.PinName" (e.g., "BeginPlay.then")
                - to: Target "NodeName.PinName" (e.g., "PrintString.execute")
            mode: Operation mode. Only "create" (default) is supported: it creates a new
                  Blueprint. "update" is refused with migration guidance (see below).
            asset_path: Unused by this helper; it exists for the historic update-mode call
                  shape. Safe updates carry asset_path in the graph.apply_patch envelope.
            expected_fingerprint: Unused by this helper; the safe update route carries the
                  stale-write guard in patch.expected_fingerprint.
            subgraph_path: Refused here: a new Blueprint has no composite subgraph to target
                yet. Target a composite subgraph with a graph.apply_patch envelope whose
                target.graph_ref carries subgraph_path.

            Common pin names by node type:
                Event: outputs "then"
                CallFunction: inputs "execute", outputs "then"
                Branch: inputs "execute", "Condition", outputs "True", "False"
                Sequence: inputs "execute", outputs "then_0", "then_1", ...
                VariableGet: output is variable name
                VariableSet: inputs "execute" + variable name, outputs "then"
                AddDelegate/RemoveDelegate: inputs "execute", "self" (Target), "Delegate" (Event); outputs "then"
                ClearDelegate: inputs "execute", "self" (Target); outputs "then"
                CreateDelegate: inputs "self" (Object); outputs "OutputDelegate" (Event)
                Note: Self-context delegates (no delegate_class) require a pre-compiled
                Blueprint.

        Returns:
            JSON with asset_path, node_count, variable_count, function_count, timing.
            On failure: summary, asset_path, completed_steps, failed_step, total_steps.
            Refusing mode='update' returns {"success": False, "_error": ..., "_message": ...}.

        Example:
            blueprint_compose(
                name="BP_HealthActor", path="/Game/Blueprints/",
                variables=[{"name": "Health", "type": "float", "default_value": "100.0", "is_exposed": True}],
                nodes=[
                    {"name": "BeginPlay", "class": "Event", "params": {"function_name": "Actor.ReceiveBeginPlay"}},
                    {"name": "PrintHealth", "class": "CallFunction",
                     "params": {"function_name": "KismetSystemLibrary.PrintString"},
                     "pin_values": {"InString": "Actor spawned!"}},
                ],
                connections=[{"from": "BeginPlay.then", "to": "PrintHealth.execute"}]
            )
        """
        # The legacy update route (asset_path + generated batch) was removed: it compiled and
        # saved through an unverified batch. Refuse it here too, so a direct caller can never
        # reach the removed path through an older call shape.
        if mode == "update":
            target = f" for '{asset_path}'" if asset_path else ""
            return json.dumps(canonical_failure(
                "INVALID_OPERATION",
                f"mode='update'{target} is no longer supported. {_UPDATE_ROUTE_GUIDANCE}",
            ), indent=2)
        if mode != "create":
            return json.dumps(canonical_failure(
                "INVALID_FIELD",
                f"Unsupported mode '{mode}'. {_UPDATE_ROUTE_GUIDANCE}",
            ), indent=2)

        variables = variables or []
        functions = functions or []
        nodes = nodes or []
        connections = connections or []

        # Guard: a new Blueprint has no composite subgraph to target yet.
        if subgraph_path:
            return json.dumps(canonical_failure(
                "INVALID_OPERATION",
                "subgraph_path cannot be used when creating a Blueprint: the asset does not "
                "exist yet, so composite subgraphs cannot be pre-targeted. Create the "
                "Blueprint first, then send a graph.apply_patch envelope that targets the "
                "subgraph through target.graph_ref.subgraph_path.",
            ), indent=2)

        # 1. Validate spec
        try:
            _validate_spec(name, path, bp_type=type, variables=variables,
                          functions=functions, nodes=nodes, connections=connections,
                          parent_class=parent_class)
        except ValueError as e:
            return json.dumps(canonical_failure("INVALID_FIELD", f"Invalid spec: {e}"))

        # 2. Build batch commands
        commands = _build_batch_commands(
            name, path, type, variables, functions, nodes, connections,
            graph_name, parent_class, graph_kind=graph_kind,
            owning_interface=owning_interface,
        )
        total_steps = len(commands)

        # 3. Send batch with stop_on_error
        label = f'Cortex: Compose Blueprint "{name}"'
        timeout = max(60, len(commands) * 2)
        try:
            batch_result = connection.send_command("batch", {
                "stop_on_error": True,
                "label": label,
                "commands": commands,
            }, timeout=timeout)
        except (ConnectionError, TimeoutError, OSError) as e:
            return json.dumps(canonical_failure(CONNECTION_ERROR_CODE, str(e)))

        batch_data = batch_result.get("data", {})
        results = batch_data.get("results", [])

        # 4. Check for failures. The created asset comes from the create step's result: creating is
        # the only mode left, so no caller-supplied asset path is ever trusted here.
        asset_path = None
        failed_step = None
        completed_count = 0

        for entry in results:
            if entry.get("success"):
                completed_count += 1
                if entry.get("index") == 0 and "data" in entry:
                    asset_path = entry["data"].get("asset_path")
            else:
                failed_step = entry
                break

        # A layout-only failure keeps the composed asset and graph: today's separate call was
        # a warning, and the layout step is last in the batch.
        auto_layout_failure = None
        if (
            failed_step is not None
            and nodes
            and failed_step.get("index") == total_steps - 1
            and failed_step.get("command") == "graph.auto_layout"
        ):
            auto_layout_failure = failed_step
            failed_step = None

        # 5. Handle failure
        if failed_step is not None:
            recovery_action = None
            if asset_path:
                try:
                    connection.send_command("blueprint.delete", {"asset_path": asset_path, "force": True})
                    recovery_action = {"action": "deleted_partial", "path": asset_path}
                except Exception as e:
                    recovery_action = {
                        "action": "cleanup_failed",
                        "path": asset_path,
                        "error": str(e),
                        "user_action_required": f"Manually delete partial asset at {asset_path}",
                    }

            summary = (
                f"Step {failed_step['index']} of {total_steps} failed: "
                f"{failed_step.get('command', '?')} - "
                f"{failed_step.get('error_message', 'Unknown error')}"
            )
            response = canonical_failure(
                failed_step_code(failed_step),
                summary,
                {
                    "summary": summary,
                    "asset_path": asset_path,
                    "completed_steps": completed_count,
                    "failed_step": {
                        "index": failed_step["index"],
                        "command": failed_step.get("command", ""),
                        "error": failed_step.get("error_message", ""),
                    },
                    "total_steps": total_steps,
                },
            )
            if recovery_action:
                response["recovery_action"] = recovery_action
            return json.dumps(response, indent=2)

        # 6. Success — layout ran as the last batch step; report a layout-only failure as a warning.
        warnings = batch_step_warnings(results)
        if auto_layout_failure is not None:
            warnings.append({
                "step": "auto_layout",
                "error": auto_layout_failure.get("error_message", "Unknown error"),
                "impact": "Node positions may need manual adjustment in editor",
            })

        if asset_path:
            try:
                connection.send_command("blueprint.compile", {"asset_path": asset_path})
            except (RuntimeError, ConnectionError, TimeoutError, OSError) as e:
                # Compile failure is a hard error — save the uncompiled asset so the
                # user can open it in the editor and diagnose the graph errors.
                try:
                    connection.send_command("blueprint.save", {"asset_path": asset_path})
                except Exception:
                    pass
                code = e.code if isinstance(e, UECommandError) and e.code else "INVALID_OPERATION"
                return json.dumps(canonical_failure(
                    code,
                    f"Blueprint compilation failed: {e}",
                    {
                        "asset_path": asset_path,
                        "suggestion": "Asset was created but has compile errors. "
                                      "Open in Unreal Editor to diagnose graph issues, "
                                      "then fix the spec and recreate.",
                    },
                ), indent=2)

            try:
                connection.send_command("blueprint.save", {"asset_path": asset_path})
            except Exception as e:
                logger.warning(f"save failed for {asset_path}: {e}", exc_info=True)
                warnings.append({"step": "save", "error": str(e)})

        node_count = sum(1 for c in commands if c["command"] == "graph.add_node")
        connect_count = sum(1 for c in commands if c["command"] == "graph.connect")
        pin_count = sum(1 for c in commands if c["command"] == "graph.set_pin_value")

        response = {
            "success": True,
            "asset_path": asset_path,
            "total_steps": total_steps,
            "variable_count": len(variables),
            "function_count": len(functions),
            "node_count": node_count,
            "connection_count": connect_count,
            "pin_values_set": pin_count,
            "total_timing_ms": batch_data.get("total_timing_ms", 0),
            "undo": undo_contract(
                label,
                asset_creation_covered=False,
                note=(
                    "One undo reverts this call's graph edits. The Blueprint asset itself is not "
                    "removed by undo (asset creation is not transactional); assets already saved "
                    "to disk are not rolled back."
                ),
            ),
        }

        try:
            info_data = connection.send_command(
                "blueprint.get_info",
                {"asset_path": asset_path},
                timeout=VERIFICATION_TIMEOUT,
            )
            verify_params: dict[str, Any] = {
                "asset_path": asset_path,
                "graph_name": graph_name,
            }
            nodes_data = connection.send_command(
                "graph.get_subgraph",
                verify_params,
                timeout=VERIFICATION_TIMEOUT,
            )
            readback = {
                "info": info_data.get("data", info_data),
                "nodes": nodes_data.get("data", nodes_data).get("nodes", []),
            }
            verification_spec = {
                "variables": variables,
                "functions": functions,
                "nodes": nodes,
                "graph_name": graph_name,
            }
            verification_result = verify_blueprint(verification_spec, readback)
            response["verification"] = verification_result.to_dict()
            if verification_result.verified is False:
                failed_count = sum(1 for check in verification_result.checks.values() if not check.passed)
                response["warning"] = (
                    f"Verification failed: {failed_count} of {len(verification_result.checks)} "
                    "checks did not pass"
                )
        except Exception as exc:
            logger.warning("Blueprint verification readback failed: %s", exc, exc_info=True)
            response["verification"] = {
                "verified": None,
                "error_code": "READBACK_FAILED",
                "error": f"Verification readback failed: {exc}",
            }

        if warnings:
            response["warnings"] = warnings

        return json.dumps(response, indent=2)
