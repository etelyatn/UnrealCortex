"""Unit tests for editor.inject_key focus parameter passthrough (UnrealCortex #475)."""

from __future__ import annotations

import json
from unittest.mock import MagicMock

from tools.editor.composites import register_editor_composite_tools


class _MockMCP:
    def __init__(self):
        self.tools = {}

    def tool(self):
        def decorator(fn):
            self.tools[fn.__name__] = fn
            return fn

        return decorator


def test_press_key_forwards_focus_and_defaults_to_viewport():
    conn = MagicMock()
    conn.send_command.return_value = {
        "success": True,
        "data": {
            "key": "Down",
            "action": "tap",
            "press_handled": True,
            "duration_ms": 100,
            "focused_before": {"name": "FirstButton", "class": "Button", "slate_type": "SButton"},
            "focused_after": {"name": "SecondButton", "class": "Button", "slate_type": "SButton"},
        },
    }
    mcp = _MockMCP()
    register_editor_composite_tools(mcp, conn)
    press_key = mcp.tools["press_key"]

    press_key(key="Down")
    conn.send_command.assert_called_with(
        "editor.inject_key",
        {
            "key": "Down",
            "action": "tap",
            "duration_ms": 100,
            "allow_editor_shortcut": False,
            "focus": "viewport",
        },
    )

    result = json.loads(press_key(key="Down", focus="keep"))
    conn.send_command.assert_called_with(
        "editor.inject_key",
        {
            "key": "Down",
            "action": "tap",
            "duration_ms": 100,
            "allow_editor_shortcut": False,
            "focus": "keep",
        },
    )
    assert result["focused_before"]["name"] == "FirstButton"
    assert result["focused_after"]["name"] == "SecondButton"


def test_run_input_sequence_forwards_key_step_focus():
    conn = MagicMock()
    conn.send_command.return_value = {
        "success": True,
        "data": {"steps_executed": 1, "total_duration_ms": 0.0, "actual_duration_ms": 1.0},
    }
    mcp = _MockMCP()
    register_editor_composite_tools(mcp, conn)
    run_seq = mcp.tools["run_input_sequence"]

    steps = [{"at_ms": 0, "kind": "key", "key": "Down", "focus": "keep"}]
    run_seq(steps=steps)
    conn.send_command.assert_called_once_with(
        "editor.inject_input_sequence",
        {"steps": steps},
        timeout=60.0,
    )
