"""Issue 384: static `dry_run` contract for the four stop-on-error composites."""

import json
from unittest.mock import MagicMock

import pytest

from cortex_mcp.tools.composites.level import register_level_compose_tools
from cortex_mcp.tools.composites.material import register_material_compose_tools
from cortex_mcp.tools.composites.widget import register_widget_compose_tools


class _CaptureMCP:
    def __init__(self):
        self.tools = {}

    def tool(self, name=None, description=None, **_kwargs):
        def decorator(fn):
            self.tools[name or fn.__name__] = fn
            return fn

        return decorator


def _fake_connection():
    connection = MagicMock()

    def send_command(command, params=None, timeout=None):
        if command == "batch":
            return {"success": True, "data": {"results": [], "total_timing_ms": 0}}
        return {"data": {}}

    connection.send_command.side_effect = send_command
    return connection


def _register(registrar):
    mcp = _CaptureMCP()
    connection = _fake_connection()
    registrar(mcp, connection)
    return mcp.tools, connection


def _material_tools():
    return _register(register_material_compose_tools)


def _widget_tools():
    return _register(register_widget_compose_tools)


def _level_tools():
    return _register(register_level_compose_tools)


def _assert_static(payload, planned, total_steps):
    assert payload["success"] is True
    assert payload["applied"] is False
    assert payload["dry_run_mode"] == "static"
    assert payload["planned"] == planned
    assert payload["validation"] == {"ok": True, "errors": []}
    assert payload["total_steps"] == total_steps
    assert "verification" not in payload


def _assert_invalid(payload, message_contains, code="INVALID_FIELD"):
    assert payload["success"] is False
    assert payload["_error"] == code
    assert message_contains in payload["_message"]
    assert payload["applied"] is False
    assert payload["dry_run_mode"] == "static"
    assert payload["validation"]["ok"] is False
    assert payload["validation"]["errors"]
    assert message_contains in payload["validation"]["errors"][0]
    assert "planned" not in payload


def test_material_compose_dry_run_returns_plan_without_sending_anything():
    tools, connection = _material_tools()

    payload = json.loads(
        tools["material_compose"](
            name="M_DryRunTest",
            path="/Game/Materials/",
            nodes=[{"class": "Constant3Vector", "name": "Base"}],
            connections=[{"from": "Base.0", "to": "Material.BaseColor"}],
            dry_run=True,
        )
    )

    _assert_static(
        payload,
        planned={
            "create": ["/Game/Materials/M_DryRunTest"],
            "nodes": [
                {
                    "class": "MaterialExpressionConstant3Vector",
                    "name": "Base",
                    "params": {},
                }
            ],
            "connections": [{"from": "Base.0", "to": "Material.BaseColor"}],
        },
        total_steps=3,
    )
    connection.send_command.assert_not_called()


def test_material_compose_dry_run_lists_instance_paths_after_the_material():
    tools, connection = _material_tools()

    payload = json.loads(
        tools["material_compose"](
            name="M_DryRunInstances",
            path="/Game/Materials",
            nodes=[],
            connections=[],
            instances=[{"name": "MI_DryRun", "parameters": {}}],
            dry_run=True,
        )
    )

    _assert_static(
        payload,
        planned={
            "create": [
                "/Game/Materials/M_DryRunInstances",
                "/Game/Materials/MI_DryRun",
            ],
            "nodes": [],
            "connections": [],
            "instances": [
                {
                    "name": "MI_DryRun",
                    "asset_path": "/Game/Materials/MI_DryRun",
                    "parameters": {},
                }
            ],
        },
        total_steps=3,
    )
    connection.send_command.assert_not_called()


def test_material_instance_compose_dry_run_returns_plan_without_sending_anything():
    tools, connection = _material_tools()

    payload = json.loads(
        tools["material_instance_compose"](
            name="MI_DryRun",
            path="/Game/Materials/",
            parent="/Game/Materials/M_Base",
            parameters=[{"name": "Tint", "type": "vector", "value": [1, 0, 0, 1]}],
            dry_run=True,
        )
    )

    _assert_static(
        payload,
        planned={
            "create": ["/Game/Materials/MI_DryRun"],
            "parent": "/Game/Materials/M_Base",
            "parameters": [{"name": "Tint", "type": "vector", "value": [1, 0, 0, 1]}],
        },
        total_steps=2,
    )
    connection.send_command.assert_not_called()


def test_widget_compose_dry_run_returns_flat_plan_without_sending_anything():
    tools, connection = _widget_tools()

    payload = json.loads(
        tools["widget_compose"](
            name="WBP_DryRunTest",
            path="/Game/UI/",
            widgets=[
                {
                    "class": "CanvasPanel",
                    "name": "Root",
                    "children": [{"class": "TextBlock", "name": "Title", "text": "Hi"}],
                }
            ],
            animations=[{"name": "FadeIn", "length": 0.5}],
            dry_run=True,
        )
    )

    _assert_static(
        payload,
        planned={
            "create": ["/Game/UI/WBP_DryRunTest"],
            "widgets": [
                {
                    "class": "CanvasPanel",
                    "name": "Root",
                    "parent": None,
                    "styling": {},
                    "properties": {},
                },
                {
                    "class": "TextBlock",
                    "name": "Title",
                    "parent": "Root",
                    "styling": {"text": "Hi"},
                    "properties": {},
                },
            ],
            "animations": [{"name": "FadeIn", "length": 0.5}],
        },
        total_steps=5,
    )
    connection.send_command.assert_not_called()


def test_level_compose_dry_run_returns_plan_without_sending_anything():
    tools, connection = _level_tools()

    operations = [{"op": "spawn", "class": "PointLight", "label": "DryRunLight"}]
    payload = json.loads(
        tools["level_compose"](operations=operations, save=False, dry_run=True)
    )

    _assert_static(
        payload,
        planned={"operations": operations, "save": False},
        total_steps=1,
    )
    connection.send_command.assert_not_called()


def test_material_compose_dry_run_rejects_non_object_node():
    tools, connection = _material_tools()

    payload = json.loads(
        tools["material_compose"](
            name="M_Invalid",
            path="/Game/Materials/",
            nodes=["not-a-node"],
            connections=[],
            dry_run=True,
        )
    )

    _assert_invalid(payload, "Node 0 must be an object")
    connection.send_command.assert_not_called()


def test_material_compose_dry_run_rejects_non_dict_params():
    tools, connection = _material_tools()

    payload = json.loads(
        tools["material_compose"](
            name="M_Invalid",
            path="/Game/Materials/",
            nodes=[{"class": "Constant", "name": "C", "params": [1, 2]}],
            connections=[],
            dry_run=True,
        )
    )

    _assert_invalid(payload, "'params' must be an object")
    connection.send_command.assert_not_called()


def test_material_compose_dry_run_rejects_non_object_connection():
    tools, _connection = _material_tools()

    payload = json.loads(
        tools["material_compose"](
            name="M_Invalid",
            path="/Game/Materials/",
            nodes=[{"class": "Constant", "name": "C"}],
            connections=["C.0 -> Material.BaseColor"],
            dry_run=True,
        )
    )

    _assert_invalid(payload, "Connection must be an object")


def test_material_compose_dry_run_rejects_non_object_instance():
    tools, _connection = _material_tools()

    payload = json.loads(
        tools["material_compose"](
            name="M_Invalid",
            path="/Game/Materials/",
            nodes=[],
            connections=[],
            instances=["MI_Invalid"],
            dry_run=True,
        )
    )

    _assert_invalid(payload, "Instance 0 must be a dict")


def test_material_compose_dry_run_rejects_bad_instance_vector_value():
    tools, _connection = _material_tools()

    payload = json.loads(
        tools["material_compose"](
            name="M_Invalid",
            path="/Game/Materials/",
            nodes=[
                {
                    "class": "VectorParameter",
                    "name": "Tint",
                    "params": {"ParameterName": "Tint"},
                }
            ],
            connections=[],
            instances=[{"name": "MI_Invalid", "parameters": {"Tint": [1, 0, 0]}}],
            dry_run=True,
        )
    )

    _assert_invalid(payload, "Vector value must be [R, G, B, A] or {R,G,B,A}")


def test_material_instance_compose_dry_run_rejects_unknown_parameter_type():
    tools, connection = _material_tools()

    payload = json.loads(
        tools["material_instance_compose"](
            name="MI_Invalid",
            path="/Game/Materials/",
            parent="/Game/Materials/M_Base",
            parameters=[{"name": "Tint", "type": "float", "value": 1.0}],
            dry_run=True,
        )
    )

    _assert_invalid(payload, "Invalid parameter type 'float'")
    connection.send_command.assert_not_called()


@pytest.mark.parametrize(
    ("param_type", "value", "message"),
    [
        ("scalar", "nope", "Scalar value must be a number"),
        ("vector", [1, 2, 3], "Vector value must be [R, G, B, A] or {R,G,B,A}"),
        ("texture", 123, "Texture value must be an asset path string"),
    ],
)
def test_material_instance_compose_dry_run_rejects_bad_value_shape(
    param_type, value, message
):
    tools, _connection = _material_tools()

    payload = json.loads(
        tools["material_instance_compose"](
            name="MI_Invalid",
            path="/Game/Materials/",
            parent="/Game/Materials/M_Base",
            parameters=[{"name": "P", "type": param_type, "value": value}],
            dry_run=True,
        )
    )

    _assert_invalid(payload, message)


def test_material_instance_compose_dry_run_rejects_non_object_parameter():
    tools, _connection = _material_tools()

    payload = json.loads(
        tools["material_instance_compose"](
            name="MI_Invalid",
            path="/Game/Materials/",
            parent="/Game/Materials/M_Base",
            parameters=["Tint"],
            dry_run=True,
        )
    )

    _assert_invalid(payload, "Parameter 0 must be a dict")


def test_material_instance_compose_dry_run_rejects_missing_parent():
    tools, _connection = _material_tools()

    payload = json.loads(
        tools["material_instance_compose"](
            name="MI_Invalid",
            path="/Game/Materials/",
            parent="",
            parameters=[],
            dry_run=True,
        )
    )

    _assert_invalid(payload, "Missing required field: parent")


def test_widget_compose_dry_run_rejects_non_object_widget():
    tools, _connection = _widget_tools()

    payload = json.loads(
        tools["widget_compose"](
            name="WBP_Invalid",
            path="/Game/UI/",
            widgets=["not-a-widget"],
            dry_run=True,
        )
    )

    _assert_invalid(payload, "Widget at depth 0 index 0 must be an object")


def test_widget_compose_dry_run_rejects_non_list_children():
    tools, _connection = _widget_tools()

    payload = json.loads(
        tools["widget_compose"](
            name="WBP_Invalid",
            path="/Game/UI/",
            widgets=[
                {"class": "CanvasPanel", "name": "Root", "children": {"class": "TextBlock"}}
            ],
            dry_run=True,
        )
    )

    _assert_invalid(payload, "children must be an array")


@pytest.mark.parametrize(
    ("widget_extra", "message"),
    [
        ({"brush": ["normal"]}, "brush must be an object"),
        ({"font": "big"}, "font must be a number or an object"),
        ({"padding": "wide"}, "padding must be a number or an object"),
    ],
)
def test_widget_compose_dry_run_rejects_bad_styling_shape(widget_extra, message):
    tools, _connection = _widget_tools()

    payload = json.loads(
        tools["widget_compose"](
            name="WBP_Invalid",
            path="/Game/UI/",
            widgets=[{"class": "TextBlock", "name": "Title", **widget_extra}],
            dry_run=True,
        )
    )

    _assert_invalid(payload, message)


def test_widget_compose_dry_run_rejects_non_object_animation():
    tools, _connection = _widget_tools()

    payload = json.loads(
        tools["widget_compose"](
            name="WBP_Invalid",
            path="/Game/UI/",
            widgets=[{"class": "CanvasPanel", "name": "Root"}],
            animations=["FadeIn"],
            dry_run=True,
        )
    )

    _assert_invalid(payload, "Animation 0 must be an object")


@pytest.mark.parametrize(
    ("widget_extra", "message"),
    [
        ({"anchor": "Middle"}, "anchor must be one of"),
        ({"visibility": "Gone"}, "visibility must be one of"),
    ],
)
def test_widget_compose_dry_run_rejects_bad_enum(widget_extra, message):
    tools, _connection = _widget_tools()

    payload = json.loads(
        tools["widget_compose"](
            name="WBP_Invalid",
            path="/Game/UI/",
            widgets=[{"class": "TextBlock", "name": "Title", **widget_extra}],
            dry_run=True,
        )
    )

    _assert_invalid(payload, message)


def test_widget_compose_dry_run_rejects_animation_without_name():
    tools, _connection = _widget_tools()

    payload = json.loads(
        tools["widget_compose"](
            name="WBP_Invalid",
            path="/Game/UI/",
            widgets=[{"class": "CanvasPanel", "name": "Root"}],
            animations=[{"length": 0.5}],
            dry_run=True,
        )
    )

    _assert_invalid(payload, "Animation 0 missing 'name'")


def test_level_compose_dry_run_rejects_non_object_operation():
    tools, _connection = _level_tools()

    payload = json.loads(
        tools["level_compose"](operations=["not-an-op"], save=False, dry_run=True)
    )

    _assert_invalid(payload, "Operation at index 0 must be an object")


def test_level_compose_dry_run_rejects_non_dict_properties():
    tools, _connection = _level_tools()

    payload = json.loads(
        tools["level_compose"](
            operations=[{"op": "modify", "actor": "Light", "properties": ["Intensity"]}],
            save=False,
            dry_run=True,
        )
    )

    _assert_invalid(payload, "properties must be an object")


def test_level_compose_dry_run_rejects_non_dict_transform():
    tools, _connection = _level_tools()

    payload = json.loads(
        tools["level_compose"](
            operations=[{"op": "modify", "actor": "Light", "transform": [0, 0, 0]}],
            save=False,
            dry_run=True,
        )
    )

    _assert_invalid(payload, "transform must be an object")


def test_level_compose_dry_run_rejects_non_list_location():
    tools, _connection = _level_tools()

    payload = json.loads(
        tools["level_compose"](
            operations=[{"op": "spawn", "class": "PointLight", "location": "0,0,0"}],
            save=False,
            dry_run=True,
        )
    )

    _assert_invalid(payload, "location must be an array")


def test_level_compose_dry_run_rejects_short_vector():
    tools, _connection = _level_tools()

    payload = json.loads(
        tools["level_compose"](
            operations=[{"op": "spawn", "class": "PointLight", "location": [0, 0]}],
            save=False,
            dry_run=True,
        )
    )

    _assert_invalid(payload, "location must be an array of 3 numbers")


def test_level_compose_dry_run_rejects_bad_anchor():
    tools, _connection = _level_tools()

    payload = json.loads(
        tools["level_compose"](
            operations=[{"op": "spawn", "class": "StaticMeshActor", "anchor": "middle"}],
            save=False,
            dry_run=True,
        )
    )

    _assert_invalid(payload, "'anchor' must be one of: pivot, center, bottom_center, top_center")


def test_level_compose_dry_run_rejects_oversized_plan():
    tools, _connection = _level_tools()

    operations = [
        {"op": "spawn", "class": "PointLight", "label": f"L{i}"} for i in range(201)
    ]
    payload = json.loads(
        tools["level_compose"](operations=operations, save=False, dry_run=True)
    )

    _assert_invalid(payload, "exceeding limit of 200", code="INVALID_OPERATION")


def test_level_compose_without_dry_run_still_sends_the_batch():
    tools, connection = _level_tools()

    payload = json.loads(
        tools["level_compose"](
            operations=[{"op": "spawn", "class": "PointLight", "label": "RealLight"}],
            save=False,
        )
    )

    assert payload["success"] is True
    assert payload.get("applied") is None
    assert connection.send_command.call_args[0][0] == "batch"
