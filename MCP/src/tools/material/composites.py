"""MCP composite tools for high-level material graph creation."""

import json
import logging
import re
from typing import Any
from cortex_mcp.material_expressions import resolve_expression_class
from cortex_mcp.verification import VERIFICATION_TIMEOUT
from cortex_mcp.verification.material import verify_material
from cortex_mcp.tcp_client import UEConnection
from cortex_mcp.tool_output import (
    CONNECTION_ERROR_CODE,
    batch_step_warnings,
    canonical_failure,
    failed_step_code,
    static_dry_run_failure,
    static_dry_run_payload,
    undo_contract,
)

logger = logging.getLogger(__name__)

# A synchronous shader compile blocks the editor until the shader compiler answers; a cold pass can
# exceed the default socket window, so compose uses the same long window as material_cmd("compile").
COMPILE_TIMEOUT = 1800.0


def _apply_compile_result(connection, asset_path, response):
    """Compile the composed asset and merge compile_status into an applied-success response.

    A shader failure or an unanswered compile must not turn the compose into a failure: the asset
    was authored successfully. Native refusals raise UECommandError and transport problems raise
    ConnectionError, so both are reported as compile_error while shader_errors stay compiler
    diagnostics.
    """
    try:
        compile_result = connection.send_command(
            "material.compile", {"asset_path": asset_path}, timeout=COMPILE_TIMEOUT
        )
    except Exception as exc:  # UECommandError, UECommandTimeoutError, ConnectionError, OSError
        response["compile_status"] = "failed"
        response["compile_error"] = str(exc)
        return

    data = compile_result.get("data", compile_result) if isinstance(compile_result, dict) else {}
    if isinstance(data, dict) and data.get("compile_status") == "compiled":
        response["compile_status"] = "compiled"
        return

    response["compile_status"] = "failed"
    errors = data.get("shader_errors") if isinstance(data, dict) else None
    if errors:
        response["shader_errors"] = [str(error) for error in errors]
    else:
        response["compile_error"] = "material.compile did not report a compiled shader map"


# Known pin names for common expression types.
# outputs: list of output pin names (use index 0 if empty/single)
# inputs: list of input pin names
_PIN_MAP = {
    # Parameters — single unnamed output (use index 0)
    "ScalarParameter": {"outputs": ["0"], "inputs": []},
    "VectorParameter": {"outputs": ["0"], "inputs": []},
    "TextureParameter": {"outputs": ["RGBA", "RGB", "R", "G", "B", "A"], "inputs": ["UVs"]},
    "StaticSwitchParameter": {"outputs": ["0"], "inputs": ["True", "False", "Value"]},
    # Constants
    "Constant": {"outputs": ["0"], "inputs": []},
    "Constant2Vector": {"outputs": ["0"], "inputs": []},
    "Constant3Vector": {"outputs": ["0"], "inputs": []},
    "Constant4Vector": {"outputs": ["0"], "inputs": []},
    # Math — two inputs (A, B), single output
    "Multiply": {"outputs": ["0"], "inputs": ["A", "B"]},
    "Add": {"outputs": ["0"], "inputs": ["A", "B"]},
    "Subtract": {"outputs": ["0"], "inputs": ["A", "B"]},
    "Divide": {"outputs": ["0"], "inputs": ["A", "B"]},
    "Power": {"outputs": ["0"], "inputs": ["Base", "Exp"]},
    "DotProduct": {"outputs": ["0"], "inputs": ["A", "B"]},
    "CrossProduct": {"outputs": ["0"], "inputs": ["A", "B"]},
    # Math — single input
    "OneMinus": {"outputs": ["0"], "inputs": ["Input"]},
    "Abs": {"outputs": ["0"], "inputs": ["Input"]},
    "Sine": {"outputs": ["0"], "inputs": ["Input"]},
    "Cosine": {"outputs": ["0"], "inputs": ["Input"]},
    "Floor": {"outputs": ["0"], "inputs": ["Input"]},
    "Ceil": {"outputs": ["0"], "inputs": ["Input"]},
    "Frac": {"outputs": ["0"], "inputs": ["Input"]},
    "Normalize": {"outputs": ["0"], "inputs": ["VectorInput"]},
    # Interpolation
    "Lerp": {"outputs": ["0"], "inputs": ["A", "B", "Alpha"]},
    "Clamp": {"outputs": ["0"], "inputs": ["Input", "Min", "Max"]},
    "If": {"outputs": ["0"], "inputs": ["A", "B", "AGreaterThanB", "AEqualsB", "ALessThanB"]},
    # Texture
    "TextureCoordinate": {"outputs": ["0"], "inputs": []},
    "TextureSample": {"outputs": ["RGBA", "RGB", "R", "G", "B", "A"], "inputs": ["UVs", "Tex"]},
    "TextureObject": {"outputs": ["0"], "inputs": []},
    # Animation / Time
    "Time": {"outputs": ["0"], "inputs": []},
    "Panner": {"outputs": ["0"], "inputs": ["Coordinate", "Time", "Speed", "SpeedX", "SpeedY"]},
    # World
    "WorldPosition": {"outputs": ["0"], "inputs": []},
    "VertexColor": {"outputs": ["RGBA", "RGB", "R", "G", "B", "A"], "inputs": []},
    # Vector ops
    "ComponentMask": {"outputs": ["0"], "inputs": ["Input"]},
    "AppendVector": {"outputs": ["0"], "inputs": ["A", "B"]},
    "Desaturation": {"outputs": ["0"], "inputs": ["Input", "Fraction"]},
    # Fresnel
    "Fresnel": {"outputs": ["0"], "inputs": ["ExponentIn", "BaseReflectFractionIn", "Normal"]},
    # Noise
    "Noise": {"outputs": ["0"], "inputs": ["Position"]},
    # LinearInterpolate (alias for Lerp — full UE class name variant)
    "LinearInterpolate": {"outputs": ["0"], "inputs": ["A", "B", "Alpha"]},
}


def _to_snake_case(name: str) -> str:
    """Convert common material property names to snake_case for verifier checks."""
    return re.sub(r"(?<!^)(?=[A-Z])", "_", name).lower()


def _contains_ref_syntax(value):
    """Check if value or any nested element contains $steps[ syntax."""
    if isinstance(value, str):
        return value.startswith("$steps[")
    elif isinstance(value, list):
        return any(_contains_ref_syntax(v) for v in value)
    elif isinstance(value, dict):
        return any(_contains_ref_syntax(v) for v in value.values())
    return False


def _validate_parameter_value(parameter_name, parameter_type, value):
    """Reject value shapes the native set_parameters command refuses."""
    if parameter_type == "scalar":
        if not isinstance(value, (int, float)):
            raise ValueError(
                f"Scalar value must be a number for parameter '{parameter_name}'"
            )
    elif parameter_type == "vector":
        if not _is_vector_value(value):
            raise ValueError(
                f"Vector value must be [R, G, B, A] or {{R,G,B,A}} "
                f"for parameter '{parameter_name}'"
            )
    elif parameter_type == "texture":
        if not isinstance(value, str):
            raise ValueError(
                f"Texture value must be an asset path string for parameter '{parameter_name}'"
            )


def _is_vector_value(value):
    if isinstance(value, list):
        return len(value) == 4 and all(
            isinstance(component, (int, float)) for component in value
        )
    if isinstance(value, dict):
        return all(isinstance(value.get(key), (int, float)) for key in ("R", "G", "B", "A"))
    return False


def _first_parameter_step_error(errors):
    """Return (error_code, message) from a native set_parameters errors entry."""
    if not isinstance(errors, list) or not errors:
        return None, None
    text = str(errors[0])
    code, sep, message = text.partition(": ")
    if not sep:
        return "INVALID_FIELD", text
    return code, message


def _set_parameters_failure(entry):
    """Return a failed-step entry when set_parameters reports entry errors."""
    if not isinstance(entry, dict) or entry.get("command") != "material.set_parameters":
        return None
    container = entry.get("data") if entry.get("success") else entry.get("details")
    if not isinstance(container, dict):
        return None
    code, message = _first_parameter_step_error(container.get("errors"))
    if not message:
        return None
    failure = dict(entry)
    failure["error_code"] = code or failed_step_code(entry)
    failure["error_message"] = message
    return failure


def _validate_spec(name, path, nodes, connections, material_properties=None, instances=None):
    """Validate the material graph spec. Raises ValueError on invalid spec."""
    if not isinstance(name, str) or not name:
        raise ValueError("Missing required field: name")
    if not isinstance(path, str) or not path:
        raise ValueError("Missing required field: path")
    if material_properties is not None and not isinstance(material_properties, dict):
        raise ValueError("material_properties must be a dict")
    if not isinstance(nodes, list):
        raise ValueError("nodes must be an array")
    if not isinstance(connections, list):
        raise ValueError("connections must be an array")

    for i, node in enumerate(nodes):
        if not isinstance(node, dict):
            raise ValueError(f"Node {i} must be an object")
        node_class = node.get("class")
        if not isinstance(node_class, str) or not node_class.strip():
            raise ValueError(f"Node {i} missing 'class'")
        if "name" in node and not isinstance(node["name"], str):
            raise ValueError(f"Node {i} 'name' must be a string")
        if "params" in node and not isinstance(node["params"], dict):
            raise ValueError(f"Node {i} 'params' must be an object")

    # Node name uniqueness with normalization
    node_names = []
    for i, node in enumerate(nodes):
        n = (node.get("name") or "").strip()
        if not n:
            n = f"Node_{i}"
            node["name"] = n  # Normalize in-place
        node_names.append(n)

    if len(node_names) != len(set(node_names)):
        raise ValueError("Duplicate node names in spec")

    # Build node name → class map for pin validation
    node_class_map = {}
    for node in nodes:
        n = node.get("name", "").strip()
        cls = node.get("class", "")
        # Normalize class name to short form for _PIN_MAP lookup
        short_cls = cls
        if short_cls.startswith("MaterialExpression"):
            short_cls = short_cls[len("MaterialExpression"):]
        node_class_map[n] = short_cls

    # Connection validation
    for conn in connections:
        if not isinstance(conn, dict):
            raise ValueError("Connection must be an object")
        if "from" not in conn or "to" not in conn:
            raise ValueError("Connection missing 'from' or 'to' field")
        if not isinstance(conn["from"], str) or not isinstance(conn["to"], str):
            raise ValueError("Connection 'from' and 'to' must be strings")

        src_parts = conn["from"].split(".", 1)
        tgt_parts = conn["to"].split(".", 1)
        if len(src_parts) != 2:
            raise ValueError(f"Invalid 'from' format: {conn['from']} (expected 'NodeName.PinName')")
        if len(tgt_parts) != 2:
            raise ValueError(f"Invalid 'to' format: {conn['to']} (expected 'NodeName.PinName')")

        src_node = src_parts[0]
        src_pin = src_parts[1]
        tgt_node = tgt_parts[0]
        tgt_pin = tgt_parts[1]

        if src_node not in node_names:
            raise ValueError(f"Unknown source node: {src_node}")
        if tgt_node not in node_names and tgt_node != "Material":
            raise ValueError(f"Unknown target node: {tgt_node}")

        # Validate pin names against _PIN_MAP (if class is known)
        src_cls = node_class_map.get(src_node, "")
        if src_cls in _PIN_MAP:
            known_outputs = _PIN_MAP[src_cls]["outputs"]
            if known_outputs and src_pin not in known_outputs:
                raise ValueError(
                    f"Unknown output pin '{src_pin}' on {src_node} ({src_cls}). "
                    f"Available outputs: {known_outputs}"
                )

        if tgt_node == "Material":
            valid_material_inputs = [
                "BaseColor", "Normal", "Metallic", "Roughness", "Specular",
                "EmissiveColor", "Opacity", "OpacityMask", "WorldPositionOffset",
            ]
            if tgt_pin not in valid_material_inputs:
                raise ValueError(
                    f"Unknown Material input '{tgt_pin}'. "
                    f"Available inputs: {valid_material_inputs}"
                )
        else:
            tgt_cls = node_class_map.get(tgt_node, "")
            if tgt_cls in _PIN_MAP:
                known_inputs = _PIN_MAP[tgt_cls]["inputs"]
                if known_inputs and tgt_pin not in known_inputs:
                    raise ValueError(
                        f"Unknown input pin '{tgt_pin}' on {tgt_node} ({tgt_cls}). "
                        f"Available inputs: {known_inputs}"
                    )

    # Validate no user param contains $steps[ (including nested values)
    for node in nodes:
        for key, value in (node.get("params") or {}).items():
            if _contains_ref_syntax(value):
                raise ValueError(
                    f"Node '{node.get('name')}' param '{key}' contains '$steps[' "
                    f"which conflicts with batch $ref syntax"
                )

    # Validate instances (if provided).
    if instances is not None:
        if not isinstance(instances, list):
            raise ValueError("instances must be a list")

        # Build ParameterName -> node class map from nodes.
        param_node_map = {}
        for node in nodes:
            param_name = (node.get("params") or {}).get("ParameterName")
            if param_name:
                param_node_map[param_name] = node.get("class", "")

        instance_names = set()
        for i, inst in enumerate(instances):
            if not isinstance(inst, dict):
                raise ValueError(f"Instance {i} must be a dict")
            if "name" not in inst or not inst.get("name"):
                raise ValueError(f"Instance {i} missing 'name'")

            inst_name = inst["name"]
            if not isinstance(inst_name, str):
                raise ValueError(f"Instance {i} 'name' must be a string")
            if inst_name in instance_names:
                raise ValueError(f"Duplicate instance name: '{inst_name}'")
            instance_names.add(inst_name)

            params = inst.get("parameters", {})
            if not isinstance(params, dict):
                raise ValueError(f"Instance '{inst_name}' 'parameters' must be a dict")
            if "path" in inst:
                inst_path = inst.get("path")
                if not isinstance(inst_path, str) or not inst_path.strip():
                    raise ValueError(f"Instance '{inst_name}' path must be a non-empty string")

            for param_name in params:
                if param_name not in param_node_map:
                    available = sorted(param_node_map.keys()) if param_node_map else []
                    raise ValueError(
                        f"Parameter '{param_name}' not found in parent material. "
                        f"Available: {available}"
                    )
                node_class = param_node_map[param_name]
                inferred_type = _infer_param_type(node_class)
                if inferred_type is None:
                    raise ValueError(
                        f"Cannot infer type for parameter '{param_name}' from "
                        f"node class '{node_class}'. Use create_material_instance "
                        f"with explicit types instead."
                    )
                _validate_parameter_value(param_name, inferred_type, params[param_name])


_VALID_PARAM_TYPES = {"scalar", "vector", "texture"}

# Node class -> parameter type mapping for type inference.
_PARAM_TYPE_MAP = {
    "ScalarParameter": "scalar",
    "MaterialExpressionScalarParameter": "scalar",
    "VectorParameter": "vector",
    "MaterialExpressionVectorParameter": "vector",
    "TextureParameter": "texture",
    "MaterialExpressionTextureSampleParameter2D": "texture",
    "TextureSampleParameter2D": "texture",
    "TextureObjectParameter": "texture",
    "MaterialExpressionTextureObjectParameter": "texture",
}


def _infer_param_type(node_class):
    """Infer parameter type from node class name."""
    return _PARAM_TYPE_MAP.get(node_class)


def _validate_instance_spec(name, path, parent, parameters):
    """Validate the material instance spec. Raises ValueError on invalid spec."""
    if not isinstance(name, str) or not name:
        raise ValueError("Missing required field: name")
    if not isinstance(path, str) or not path:
        raise ValueError("Missing required field: path")
    if not isinstance(parent, str) or not parent:
        raise ValueError("Missing required field: parent")
    if not isinstance(parameters, list):
        raise ValueError("parameters must be a list")

    seen_names = set()
    for i, param in enumerate(parameters):
        if not isinstance(param, dict):
            raise ValueError(f"Parameter {i} must be a dict")
        if "name" not in param or not param["name"]:
            raise ValueError(f"Parameter {i} missing 'name'")
        if "type" not in param or not param["type"]:
            raise ValueError(f"Parameter {i} missing 'type'")
        if "value" not in param:
            raise ValueError(f"Parameter {i} missing 'value'")
        if param["type"] not in _VALID_PARAM_TYPES:
            raise ValueError(
                f"Invalid parameter type '{param['type']}' for '{param['name']}'. "
                f"Must be one of: {sorted(_VALID_PARAM_TYPES)}"
            )
        folded_name = str(param["name"]).casefold()
        if folded_name in seen_names:
            raise ValueError(f"Duplicate parameter name: '{param['name']}'")
        seen_names.add(folded_name)
        _validate_parameter_value(param["name"], param["type"], param["value"])


def _planned_material(name, path, nodes, connections, material_properties=None, instances=None):
    """Describe the assets and operations a real material_compose call would execute."""
    directory = path.rstrip("/")
    planned = {
        "create": [f"{directory}/{name}"],
        "nodes": [
            {
                "class": resolve_expression_class(node["class"]),
                "name": node.get("name", f"Node_{i}"),
                "params": node.get("params") or {},
            }
            for i, node in enumerate(nodes)
        ],
        "connections": [{"from": conn["from"], "to": conn["to"]} for conn in connections],
    }
    if material_properties:
        planned["material_properties"] = material_properties
    if instances:
        instance_plans = []
        for inst in instances:
            instance_directory = inst.get("path", path).rstrip("/")
            instance_path = f"{instance_directory}/{inst['name']}"
            planned["create"].append(instance_path)
            instance_plans.append(
                {
                    "name": inst["name"],
                    "asset_path": instance_path,
                    "parameters": inst.get("parameters") or {},
                }
            )
        planned["instances"] = instance_plans
    return planned


def _planned_instance(name, path, parent, parameters):
    """Describe the asset and overrides a real material_instance_compose call would create."""
    return {
        "create": [f"{path.rstrip('/')}/{name}"],
        "parent": parent,
        "parameters": [dict(param) for param in parameters],
    }


def _build_batch_commands(name, path, nodes, connections, material_properties=None, instances=None):
    """Translate material spec into batch commands with $ref wiring."""
    # Normalize trailing slash to prevent double-slash paths
    path = path.rstrip("/")

    commands = []

    # Step 0: create material
    commands.append({
        "command": "material.create_material",
        "params": {"name": name, "asset_path": path},
    })

    # Steps 1..P: set material-level properties (before adding nodes)
    if material_properties:
        for prop_name, prop_value in material_properties.items():
            commands.append({
                "command": "material.set_material_property",
                "params": {
                    "asset_path": "$steps[0].data.asset_path",
                    "property_name": prop_name,
                    "value": prop_value,
                },
            })

    # Map node name → step index (for $ref wiring)
    node_step_map = {}

    # Steps P+1..N: add nodes
    for i, node in enumerate(nodes):
        node_name = node.get("name", f"Node_{i}")
        expression_class = resolve_expression_class(node["class"])

        add_params = {
            "asset_path": "$steps[0].data.asset_path",
            "expression_class": expression_class,
        }

        step_index = len(commands)
        node_step_map[node_name] = step_index

        commands.append({
            "command": "material.add_node",
            "params": add_params,
        })

    # Steps N+1..M: set node properties (if any)
    for i, node in enumerate(nodes):
        node_name = node.get("name", f"Node_{i}")
        params = node.get("params")
        if not params:
            continue

        step_index = node_step_map[node_name]
        for key, value in params.items():
            commands.append({
                "command": "material.set_node_property",
                "params": {
                    "asset_path": "$steps[0].data.asset_path",
                    "node_id": f"$steps[{step_index}].data.node_id",
                    "property_name": key,
                    "value": value,
                },
            })

    # Steps M+1..K: connections
    for conn in connections:
        src_parts = conn["from"].split(".", 1)
        tgt_parts = conn["to"].split(".", 1)
        src_node_name = src_parts[0]
        src_pin = src_parts[1]
        tgt_node_name = tgt_parts[0]
        tgt_pin = tgt_parts[1]

        connect_params = {
            "asset_path": "$steps[0].data.asset_path",
            "source_node": f"$steps[{node_step_map[src_node_name]}].data.node_id",
            "source_output": src_pin,
        }

        if tgt_node_name == "Material":
            connect_params["target_node"] = "MaterialResult"
            connect_params["target_input"] = tgt_pin
        else:
            connect_params["target_node"] = f"$steps[{node_step_map[tgt_node_name]}].data.node_id"
            connect_params["target_input"] = tgt_pin

        commands.append({
            "command": "material.connect",
            "params": connect_params,
        })

    # Instance commands are appended after material graph setup.
    if instances:
        # Build ParameterName -> inferred type map from material nodes.
        param_type_map = {}
        for node in nodes:
            param_name = (node.get("params") or {}).get("ParameterName")
            if param_name:
                inferred = _infer_param_type(node.get("class", ""))
                if inferred:
                    param_type_map[param_name] = inferred

        # Save parent material before creating instances to ensure persistence ordering.
        commands.append({
            "command": "core.save_asset",
            "params": {"asset_path": "$steps[0].data.asset_path"},
        })

        for inst in instances:
            inst_path = inst.get("path", path).rstrip("/")
            inst_params = inst.get("parameters", {})
            param_list = [
                {
                    "name": param_name,
                    "type": param_type_map[param_name],
                    "value": param_value,
                }
                for param_name, param_value in inst_params.items()
            ]
            inst_commands = _build_instance_batch_commands(
                name=inst["name"],
                path=inst_path,
                parent="",
                parameters=param_list,
                parent_ref="$steps[0].data.asset_path",
                step_offset=len(commands),
            )
            commands.extend(inst_commands)

    # Layout is part of the compose transaction: a separate call would be a second undo entry.
    # It is last so a layout-only failure cannot fail any later compose step.
    commands.append({
        "command": "material.auto_layout",
        "params": {"asset_path": "$steps[0].data.asset_path"},
    })

    return commands


def _build_instance_batch_commands(name, path, parent, parameters, parent_ref=None, step_offset=0):
    """Translate instance spec into batch commands with $ref wiring.

    Args:
        name: Instance name.
        path: Directory path for the instance.
        parent: Parent material asset path (used when parent_ref is None).
        parameters: List of parameter overrides [{name, type, value}].
        parent_ref: Optional $steps[N] reference to use as parent_material.
        step_offset: Step index where this instance's commands start in merged batch.

    Returns:
        List of batch command dicts.
    """
    path = path.rstrip("/")

    commands = []

    commands.append({
        "command": "material.create_instance",
        "params": {
            "name": name,
            "asset_path": path,
            "parent_material": parent_ref if parent_ref else parent,
        },
    })

    if parameters:
        params_list = [
            {
                "parameter_name": p["name"],
                "parameter_type": p["type"],
                "value": p["value"],
            }
            for p in parameters
        ]
        commands.append({
            "command": "material.set_parameters",
            "params": {
                "asset_path": f"$steps[{step_offset}].data.asset_path",
                "parameters": params_list,
            },
        })

    return commands


def register_material_composite_tools(mcp, connection: UEConnection):
    """Register material composite MCP tools."""

    @mcp.tool()
    def create_material_graph(
        name: str,
        path: str,
        nodes: list[dict],
        connections: list[dict],
        material_properties: dict | None = None,
        instances: list[dict] | None = None,
        dry_run: bool = False,
        compile: bool = False,
    ) -> str:
        """Create a material with expression nodes and connections in a single operation.

        Creates a new UMaterial asset, adds all specified expression nodes, sets their
        properties, and wires connections between them. All operations execute atomically
        via batch - if any step fails, execution stops and returns what completed.

        Use this instead of chaining material_cmd calls when building a material graph
        from scratch.

        Args:
            name: Material name (should start with M_)
            path: Directory path (e.g., "/Game/Materials/")
            nodes: Array of node specs, each with:
                - class: Expression class short name. Common classes:
                    TextureCoordinate, TextureSample, ScalarParameter, VectorParameter,
                    TextureParameter, Constant, Constant3Vector, Multiply, Add, Lerp,
                    Power, Clamp, OneMinus, Fresnel, Panner, Time, WorldPosition
                - name: Unique identifier for referencing in connections
                - params: Optional dict of node properties (e.g., {"UTiling": 2.0},
                          {"Texture": "/Game/T_Wood_D"}, {"ParameterName": "Roughness"}).
                          Numeric struct properties also accept Unreal text form:
                          {"Constant": "(R=0.8,G=0.2,B=0.1,A=1)"}
            connections: Array of connection specs using "NodeName.PinName" format:
                - from: Source "NodeName.OutputPin" (e.g., "MyParam.0", "Diffuse.RGBA")
                - to: Target "NodeName.InputPin" or "Material.InputName"
                Most nodes have a single output — use "0" (e.g., "Time.0", "Multiply.0");
                texture nodes have named outputs "RGBA", "RGB", "R", "G", "B", "A".
                Inputs: math ops "A"/"B"; single-input ops "Input"; Lerp "A"/"B"/"Alpha";
                Clamp "Input"/"Min"/"Max"; Power "Base"/"Exp"; TextureSample "UVs"/"Tex";
                Panner "Coordinate"/"Time"/"Speed"; Fresnel "ExponentIn"/
                "BaseReflectFractionIn"/"Normal".
                Material result inputs: BaseColor, Normal, Metallic, Roughness, Specular,
                EmissiveColor, Opacity, OpacityMask, WorldPositionOffset.
            material_properties: Optional dict of material-level properties to set.
                Keys are property names, values are the property values.
                Applied after material creation, before adding nodes.
                Example: {"BlendMode": "BLEND_Translucent", "ShadingModel": "MSM_Unlit"}
            instances: Optional array of material instances to create after the material.
                Each instance supports:
                - name: Instance name.
                - path: Optional directory path (defaults to material path).
                - parameters: Dict of overrides {ParamName: value}. Parameter types are
                  inferred from the material parameter node classes.
            dry_run: Static validation only: returns the planned create/nodes/connections
                list without editing anything or returning verification.
            compile: Compile shaders now; compile_status reports compiled/failed (default deferred).

        Returns:
            JSON with asset_path, node_count, connection_count, timing and compile_status.
            On failure: summary, asset_path, completed_steps, failed_step, total_steps.

        Example:
            material_compose(
                name="M_WoodFloor",
                path="/Game/Materials/",
                nodes=[
                    {"class": "TextureCoordinate", "name": "UV", "params": {"UTiling": 2.0, "VTiling": 2.0}},
                    {"class": "TextureSample", "name": "Diffuse", "params": {"Texture": "/Game/T_Wood_D"}},
                ],
                connections=[
                    {"from": "UV.UV", "to": "Diffuse.UVs"},
                    {"from": "Diffuse.RGBA", "to": "Material.BaseColor"},
                ]
            )
        """
        # 1. Validate spec
        try:
            _validate_spec(name, path, nodes, connections, material_properties, instances)
        except ValueError as e:
            message = f"Invalid spec: {e}"
            if dry_run:
                return json.dumps(static_dry_run_failure(message))
            return json.dumps(canonical_failure("INVALID_FIELD", message))

        # 2. Build batch commands
        commands = _build_batch_commands(name, path, nodes, connections, material_properties, instances)
        total_steps = len(commands)
        if dry_run:
            planned = _planned_material(
                name, path, nodes, connections, material_properties, instances
            )
            return json.dumps(static_dry_run_payload(planned, total_steps), indent=2)

        # 3. Send batch with stop_on_error
        # Timeout scaling: ~0.5s per add_node, ~1s per set_property, ~0.3s per connect
        # Conservative 2s average per command with 60s minimum for small graphs
        label = f'Cortex: Compose Material "{name}"'
        timeout = max(60, len(commands) * 2)
        try:
            batch_result = connection.send_command("batch", {
                "stop_on_error": True,
                "label": label,
                "commands": commands,
            }, timeout=timeout)
        except (ConnectionError, TimeoutError, OSError) as e:
            # Connection lost or timeout exceeded
            return json.dumps(canonical_failure(CONNECTION_ERROR_CODE, str(e)))

        batch_data = batch_result.get("data", {})
        results = batch_data.get("results", [])

        # 4. Check for failures
        asset_path = None
        failed_step = None
        completed_count = 0

        for entry in results:
            if entry.get("success"):
                failure = _set_parameters_failure(entry)
                if failure is not None:
                    failed_step = failure
                    break
                completed_count += 1
                if entry.get("index") == 0 and "data" in entry:
                    asset_path = entry["data"].get("asset_path")
            else:
                failed_step = _set_parameters_failure(entry) or entry
                break

        # A layout-only failure keeps the composed asset and graph: today's separate call was
        # a warning, and the layout step is last in the batch.
        auto_layout_failure = None
        if (
            failed_step is not None
            and failed_step.get("index") == total_steps - 1
            and failed_step.get("command") == "material.auto_layout"
        ):
            auto_layout_failure = failed_step
            failed_step = None

        # 5. Handle failure
        if failed_step is not None:
            recovery_action = None
            created_assets = []
            if asset_path:
                created_assets.append(("material", asset_path))
            for entry in results:
                if entry.get("success") and "data" in entry:
                    cmd_index = entry["index"]
                    if cmd_index < len(commands) and commands[cmd_index]["command"] == "material.create_instance":
                        inst_path = entry["data"].get("asset_path")
                        if inst_path:
                            created_assets.append(("instance", inst_path))

            cleanup_results = []
            for asset_type, cleanup_path in reversed(created_assets):
                delete_cmd = f"material.delete_{asset_type}"
                try:
                    connection.send_command(delete_cmd, {"asset_path": cleanup_path})
                    cleanup_results.append({"deleted": cleanup_path})
                except Exception as e:
                    cleanup_results.append({"failed": cleanup_path, "error": str(e)})

            if cleanup_results:
                had_cleanup_failures = any("failed" in result for result in cleanup_results)
                recovery_action = {
                    "action": "cleanup_failed_partial" if had_cleanup_failures else "deleted_partial",
                    "cleaned_up": cleanup_results,
                }
                if had_cleanup_failures:
                    failed_paths = [r["failed"] for r in cleanup_results if "failed" in r]
                    recovery_action["user_action_required"] = [
                        f"Manually delete partial asset at {path}" for path in failed_paths
                    ]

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

        # Count operations by type
        node_count = sum(1 for c in commands if c["command"] == "material.add_node")
        connect_count = sum(1 for c in commands if c["command"] == "material.connect")
        prop_count = sum(1 for c in commands if c["command"] == "material.set_node_property")
        mat_prop_count = sum(1 for c in commands if c["command"] == "material.set_material_property")

        response = {
            "success": True,
            "asset_path": asset_path,
            "total_steps": total_steps,
            "node_count": node_count,
            "connection_count": connect_count,
            "properties_set": prop_count,
            "material_properties_set": mat_prop_count,
            "total_timing_ms": batch_data.get("total_timing_ms", 0),
            "steps_summary": {
                "create": 1,
                "set_material_property": mat_prop_count,
                "add_node": node_count,
                "set_node_property": prop_count,
                "connect": connect_count,
                "auto_layout": 1,
            },
            "undo": undo_contract(
                label,
                asset_creation_covered=False,
                note=(
                    "One undo reverts this call's graph edits. The material asset itself is not "
                    "removed by undo (asset creation is not transactional); assets already saved "
                    "to disk are not rolled back."
                ),
            ),
        }

        if instances:
            instance_results = []
            for entry in results:
                if entry.get("success") and "data" in entry:
                    cmd_index = entry["index"]
                    if cmd_index < len(commands) and commands[cmd_index]["command"] == "material.create_instance":
                        inst_path = entry["data"].get("asset_path")
                        inst_name = commands[cmd_index]["params"].get("name", "")
                        param_count = 0
                        if cmd_index + 1 < len(commands) and commands[cmd_index + 1]["command"] == "material.set_parameters":
                            param_count = len(commands[cmd_index + 1]["params"].get("parameters", []))
                        instance_results.append({
                            "name": inst_name,
                            "asset_path": inst_path,
                            "override_count": param_count,
                        })
            response["instances"] = instance_results
            response["instance_count"] = len(instance_results)

        # Verification readback is informational. It must not downgrade successful creation.
        try:
            mat_data = connection.send_command(
                "material.get_material",
                {"asset_path": asset_path},
                timeout=VERIFICATION_TIMEOUT,
            )
            nodes_data = connection.send_command(
                "material.list_nodes",
                {"asset_path": asset_path},
                timeout=VERIFICATION_TIMEOUT,
            )
            connections_data = connection.send_command(
                "material.list_connections",
                {"asset_path": asset_path},
                timeout=VERIFICATION_TIMEOUT,
            )
            mat_result = mat_data.get("data", mat_data)
            readback = {
                "node_count": mat_result.get("node_count", 0),
                "blend_mode": mat_result.get("blend_mode"),
                "shading_model": mat_result.get("shading_model"),
                "nodes": nodes_data.get("data", nodes_data).get("nodes", []),
                "connections": connections_data.get("data", connections_data).get("connections", []),
            }
            verification_spec = {
                "nodes": nodes,
                "connections": connections,
                "material_properties": {
                    _to_snake_case(key): value for key, value in (material_properties or {}).items()
                },
            }
            verification_result = verify_material(verification_spec, readback)
            response["verification"] = verification_result.to_dict()
            if verification_result.verified is False:
                failed_count = sum(1 for check in verification_result.checks.values() if not check.passed)
                response["warning"] = (
                    f"Verification failed: {failed_count} of {len(verification_result.checks)} "
                    "checks did not pass"
                )
        except Exception as exc:
            logger.warning("Material verification readback failed: %s", exc, exc_info=True)
            response["verification"] = {
                "verified": None,
                "error_code": "READBACK_FAILED",
                "error": f"Verification readback failed: {exc}",
            }

        if compile:
            _apply_compile_result(connection, asset_path, response)
        else:
            response["compile_status"] = "deferred"

        if warnings:
            response["warnings"] = warnings

        return json.dumps(response, indent=2)

    @mcp.tool()
    def create_material_instance(
        name: str,
        path: str,
        parent: str,
        parameters: list[dict] | None = None,
        dry_run: bool = False,
        compile: bool = False,
    ) -> str:
        """Create a material instance with parameter overrides in a single operation.

        Creates a new UMaterialInstanceConstant and sets all specified parameter
        overrides. All operations execute atomically via batch - if any step fails,
        the partial instance is cleaned up.

        Args:
            name: Instance name.
            path: Directory path.
            parent: Parent material or material instance asset path (UMaterial or UMaterialInstanceConstant).
            parameters: Optional array of parameter overrides with {name,type,value}.
                Names and types are validated against the parent's effective global
                parameters; unknown names are refused and the partial instance is removed.
            dry_run: Static validation only: returns the planned create/parent/parameters
                list without creating or verifying anything.
            compile: Synchronously compile the created instance's shaders for the editor's
                active platform and quality before returning. Default false keeps the fast
                authoring path; the response still says compile_status="deferred".

        Returns:
            JSON result including asset_path, parent_material, parameter_count, and
            compile_status ("deferred" unless compile=True). Verification reports verified=true
            only when every requested override is stored and resolves on the parent.
            On failure returns error summary and failed step info.
        """
        params = parameters or []

        try:
            _validate_instance_spec(name, path, parent, params)
        except ValueError as e:
            message = f"Invalid spec: {e}"
            if dry_run:
                return json.dumps(static_dry_run_failure(message))
            return json.dumps(canonical_failure("INVALID_FIELD", message))

        commands = _build_instance_batch_commands(name, path, parent, params)
        total_steps = len(commands)
        if dry_run:
            planned = _planned_instance(name, path, parent, params)
            return json.dumps(static_dry_run_payload(planned, total_steps), indent=2)
        label = f'Cortex: Compose Material Instance "{name}"'
        timeout = max(30, total_steps * 2)

        try:
            batch_result = connection.send_command("batch", {
                "stop_on_error": True,
                "label": label,
                "commands": commands,
            }, timeout=timeout)
        except (ConnectionError, TimeoutError, OSError) as e:
            return json.dumps(canonical_failure(CONNECTION_ERROR_CODE, str(e)))

        if not batch_result.get("success", False):
            return json.dumps(canonical_failure(
                failed_step_code(batch_result),
                str(batch_result.get("error") or batch_result.get("_message") or "Batch execution failed"),
            ))

        batch_data = batch_result.get("data", {})
        results = batch_data.get("results", [])

        asset_path = None
        failed_step = None
        completed_count = 0

        for entry in results:
            if not entry.get("success"):
                failed_step = _set_parameters_failure(entry) or entry
                break
            failure = _set_parameters_failure(entry)
            if failure is not None:
                failed_step = failure
                break
            completed_count += 1
            if entry.get("index") == 0 and "data" in entry:
                asset_path = entry["data"].get("asset_path")

        if failed_step is not None:
            recovery_action = None
            if asset_path:
                try:
                    connection.send_command("material.delete_instance", {
                        "asset_path": asset_path,
                    })
                    recovery_action = {"action": "deleted_partial", "path": asset_path}
                except Exception as e:
                    recovery_action = {
                        "action": "cleanup_failed",
                        "path": asset_path,
                        "error": str(e),
                        "user_action_required": f"Manually delete partial instance at {asset_path}",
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
                    "parent_material": parent,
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

        response = {
            "success": True,
            "asset_path": asset_path,
            "parent_material": parent,
            "parameter_count": len(params),
            "total_steps": total_steps,
            "total_timing_ms": batch_data.get("total_timing_ms", 0),
            "undo": undo_contract(
                label,
                asset_creation_covered=False,
                note=(
                    "One undo reverts this call's parameter overrides. The instance asset itself "
                    "is not removed by undo (asset creation is not transactional); assets already "
                    "saved to disk are not rolled back."
                ),
            ),
        }
        warnings = batch_step_warnings(results)
        if warnings:
            response["warnings"] = warnings

        try:
            instance_data = connection.send_command(
                "material.get_instance",
                {"asset_path": asset_path},
                timeout=VERIFICATION_TIMEOUT,
            )
            inst_result = instance_data.get("data", instance_data)
            overrides = inst_result.get("overrides", {})
            if not isinstance(overrides, dict):
                overrides = {}
            override_count = sum(
                len(entries) for entries in overrides.values() if isinstance(entries, list)
            )

            def _name_key(parameter_type, name):
                return (parameter_type, name.casefold())

            unresolved = []
            if params:
                parameter_data = connection.send_command(
                    "material.list_parameters",
                    {"asset_path": asset_path},
                    timeout=VERIFICATION_TIMEOUT,
                )
                parameter_payload = parameter_data.get("data", parameter_data)
                effective = parameter_payload.get("parameters")
                if not isinstance(effective, dict):
                    raise ValueError("material.list_parameters did not report parameters")

                stored_keys = set()
                for parameter_type in ("scalar", "vector", "texture"):
                    entries = overrides.get(parameter_type)
                    if not isinstance(entries, list):
                        continue
                    for entry in entries:
                        if isinstance(entry, dict) and isinstance(entry.get("name"), str):
                            stored_keys.add(_name_key(parameter_type, entry["name"]))

                resolved_keys = set()
                for parameter_type in ("scalar", "vector", "texture"):
                    entries = effective.get(parameter_type)
                    if not isinstance(entries, list):
                        continue
                    for entry in entries:
                        if (
                            isinstance(entry, dict)
                            and isinstance(entry.get("name"), str)
                            and entry.get("is_overridden") is True
                        ):
                            resolved_keys.add(_name_key(parameter_type, entry["name"]))

                for param in params:
                    key = _name_key(param["type"], param["name"])
                    if key not in stored_keys or key not in resolved_keys:
                        unresolved.append({"name": param["name"], "type": param["type"]})

            verified = override_count == len(params) and not unresolved
            if not verified:
                reasons = []
                if unresolved:
                    reasons.append(
                        "unresolved on parent: "
                        + ", ".join(f"{item['type']}:{item['name']}" for item in unresolved)
                    )
                if override_count != len(params):
                    reasons.append(f"expected {len(params)} overrides, found {override_count}")
                response["warning"] = "Verification failed: " + "; ".join(reasons or ["override mismatch"])
            verification = {
                "verified": verified,
                "override_count": override_count,
                "expected_count": len(params),
            }
            if unresolved:
                verification["unresolved"] = unresolved
            response["verification"] = verification
        except Exception as exc:
            logger.warning("Instance verification readback failed: %s", exc, exc_info=True)
            response["verification"] = {
                "verified": None,
                "error_code": "READBACK_FAILED",
                "error": f"Verification readback failed: {exc}",
            }

        if compile:
            _apply_compile_result(connection, asset_path, response)
        else:
            response["compile_status"] = "deferred"

        return json.dumps(response, indent=2)
