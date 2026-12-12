"""Issue 385: one undo entry per composite and the response's undo contract."""

from __future__ import annotations

import json

from cortex_mcp.tools.composites.level import register_level_compose_tools
from cortex_mcp.tools.composites.material import register_material_compose_tools
from cortex_mcp.tools.composites.widget import register_widget_compose_tools
from cortex_mcp.tools.composites.blueprint import register_blueprint_compose_tools


class _CaptureMCP:
    def __init__(self):
        self.tools = {}

    def tool(self, name=None, description=None, **_kwargs):
        def decorator(fn):
            self.tools[name or fn.__name__] = fn
            return fn

        return decorator


class _RecordingConnection:
    """Answers batch from the sent commands and records every top-level call."""

    def __init__(self, fail_command: str | None = None):
        self.calls: list[tuple[str, dict | None]] = []
        self.fail_command = fail_command

    def send_command(self, command, params=None, timeout=None):
        self.calls.append((command, params))
        if command != "batch":
            return {"data": {}}

        commands = params.get("commands") or []
        results = []
        for index, entry in enumerate(commands):
            failed = (
                self.fail_command is not None
                and index == len(commands) - 1
                and entry["command"] == self.fail_command
            )
            result = {"index": index, "success": not failed, "command": entry["command"]}
            if failed:
                result["error_code"] = "INVALID_OPERATION"
                result["error_message"] = "layout failed"
            else:
                result["data"] = {"asset_path": "/Game/Temp/CortexUndo385/Asset"}
            results.append(result)
        return {"success": True, "data": {"results": results, "total_timing_ms": 0}}

    def batch_call(self) -> dict:
        batches = [params for command, params in self.calls if command == "batch"]
        assert len(batches) == 1, f"expected one batch call, got {len(batches)}"
        return batches[0]


def _tools(registrar, connection):
    mcp = _CaptureMCP()
    registrar(mcp, connection)
    return mcp.tools


def _material_tools(connection):
    return _tools(register_material_compose_tools, connection)


def _widget_tools(connection):
    return _tools(register_widget_compose_tools, connection)


def _level_tools(connection):
    return _tools(register_level_compose_tools, connection)


def _blueprint_tools(connection):
    return _tools(register_blueprint_compose_tools, connection)


def _assert_undo(payload: dict, label: str, asset_creation_covered):
    undo = payload["undo"]
    assert undo["entries"] == 1
    assert undo["label"] == label
    assert undo["asset_creation_covered"] is asset_creation_covered
    assert undo["note"]


def _assert_no_separate_layout(calls, command: str):
    assert not [name for name, _params in calls if name == command]


def test_material_compose_sends_one_labeled_batch_with_inline_auto_layout():
    connection = _RecordingConnection()
    tools = _material_tools(connection)

    payload = json.loads(
        tools["material_compose"](
            name="M_Undo385",
            path="/Game/Temp/CortexUndo385/",
            nodes=[{"class": "Constant3Vector", "name": "Base"}],
            connections=[{"from": "Base.0", "to": "Material.BaseColor"}],
        )
    )

    assert payload["success"] is True
    batch = connection.batch_call()
    assert batch["label"] == 'Cortex: Compose Material "M_Undo385"'
    assert batch["commands"][-1]["command"] == "material.auto_layout"
    assert batch["commands"][-1]["params"]["asset_path"] == "$steps[0].data.asset_path"
    _assert_no_separate_layout(connection.calls, "material.auto_layout")
    _assert_undo(payload, 'Cortex: Compose Material "M_Undo385"', False)


def test_material_instance_compose_sends_one_labeled_batch():
    connection = _RecordingConnection()
    tools = _material_tools(connection)

    payload = json.loads(
        tools["material_instance_compose"](
            name="MI_Undo385",
            path="/Game/Temp/CortexUndo385/",
            parent="/Game/Temp/M_Base",
            parameters=[{"name": "Tint", "type": "vector", "value": [1, 0, 0, 1]}],
        )
    )

    assert payload["success"] is True
    batch = connection.batch_call()
    assert batch["label"] == 'Cortex: Compose Material Instance "MI_Undo385"'
    _assert_undo(payload, 'Cortex: Compose Material Instance "MI_Undo385"', False)


def test_widget_compose_sends_one_labeled_batch():
    connection = _RecordingConnection()
    tools = _widget_tools(connection)

    payload = json.loads(
        tools["widget_compose"](
            name="WBP_Undo385",
            path="/Game/Temp/CortexUndo385/",
            widgets=[
                {
                    "class": "CanvasPanel",
                    "name": "Root",
                    "children": [{"class": "TextBlock", "name": "Title", "text": "Hi"}],
                }
            ],
        )
    )

    assert payload["success"] is True
    batch = connection.batch_call()
    assert batch["label"] == 'Cortex: Compose Widget "WBP_Undo385"'
    _assert_undo(payload, 'Cortex: Compose Widget "WBP_Undo385"', False)


def test_blueprint_compose_sends_one_labeled_batch_with_inline_auto_layout():
    connection = _RecordingConnection()
    tools = _blueprint_tools(connection)

    payload = json.loads(
        tools["blueprint_compose"](
            name="BP_Undo385",
            path="/Game/Temp/CortexUndo385/",
            nodes=[
                {"name": "BeginPlay", "class": "Event",
                 "params": {"function_name": "Actor.ReceiveBeginPlay"}},
                {"name": "Print", "class": "CallFunction",
                 "params": {"function_name": "KismetSystemLibrary.PrintString"}},
            ],
            connections=[{"from": "BeginPlay.then", "to": "Print.execute"}],
        )
    )

    assert payload["success"] is True
    batch = connection.batch_call()
    assert batch["label"] == 'Cortex: Compose Blueprint "BP_Undo385"'
    assert batch["commands"][-1]["command"] == "graph.auto_layout"
    assert batch["commands"][-1]["params"]["asset_path"] == "$steps[0].data.asset_path"
    _assert_no_separate_layout(connection.calls, "graph.auto_layout")
    _assert_undo(payload, 'Cortex: Compose Blueprint "BP_Undo385"', False)


def test_level_compose_sends_one_labeled_batch_and_declares_no_asset():
    connection = _RecordingConnection()
    tools = _level_tools(connection)

    payload = json.loads(
        tools["level_compose"](
            operations=[
                {"op": "spawn", "id": "light", "class": "PointLight", "label": "Undo385Light"},
            ],
            save=False,
        )
    )

    assert payload["success"] is True
    batch = connection.batch_call()
    assert batch["label"] == "Cortex: Compose Level (1 operations)"
    _assert_undo(payload, "Cortex: Compose Level (1 operations)", None)


def test_static_dry_runs_never_claim_undo_coverage():
    cases = [
        (
            _material_tools,
            "material_compose",
            dict(name="M_DryUndo385", path="/Game/Temp/", nodes=[], connections=[]),
        ),
        (
            _material_tools,
            "material_instance_compose",
            dict(name="MI_DryUndo385", path="/Game/Temp/", parent="/Game/Temp/M_Base"),
        ),
        (
            _widget_tools,
            "widget_compose",
            dict(name="WBP_DryUndo385", path="/Game/Temp/",
                 widgets=[{"class": "CanvasPanel", "name": "Root"}]),
        ),
        (
            _level_tools,
            "level_compose",
            dict(operations=[{"op": "spawn", "class": "PointLight"}]),
        ),
    ]

    for registrar, tool_name, kwargs in cases:
        connection = _RecordingConnection()
        tools = registrar(connection)
        payload = json.loads(tools[tool_name](**kwargs, dry_run=True))
        assert payload["success"] is True
        assert payload["dry_run_mode"] == "static"
        assert "undo" not in payload
        assert connection.calls == []


def test_material_compose_trailing_auto_layout_failure_is_a_warning_not_a_delete():
    connection = _RecordingConnection(fail_command="material.auto_layout")
    tools = _material_tools(connection)

    payload = json.loads(
        tools["material_compose"](
            name="M_LayoutFail385",
            path="/Game/Temp/CortexUndo385/",
            nodes=[{"class": "Constant", "name": "A"},
                   {"class": "Constant", "name": "B"}],
            connections=[],
        )
    )

    assert payload["success"] is True
    assert any(w["step"] == "auto_layout" for w in payload["warnings"])
    assert not [name for name, _params in connection.calls if name == "material.delete_material"]
    _assert_undo(payload, 'Cortex: Compose Material "M_LayoutFail385"', False)


def test_blueprint_compose_trailing_auto_layout_failure_is_a_warning_not_a_delete():
    connection = _RecordingConnection(fail_command="graph.auto_layout")
    tools = _blueprint_tools(connection)

    payload = json.loads(
        tools["blueprint_compose"](
            name="BP_LayoutFail385",
            path="/Game/Temp/CortexUndo385/",
            nodes=[{"name": "BeginPlay", "class": "Event",
                    "params": {"function_name": "Actor.ReceiveBeginPlay"}}],
            connections=[],
        )
    )

    assert payload["success"] is True
    assert any(w["step"] == "auto_layout" for w in payload["warnings"])
    assert not [name for name, _params in connection.calls if name == "blueprint.delete"]
    assert any(name == "blueprint.compile" for name, _params in connection.calls)
    _assert_undo(payload, 'Cortex: Compose Blueprint "BP_LayoutFail385"', False)
