"""Tests for the StateTree composite MCP tool."""

from __future__ import annotations

import json
import sys
from pathlib import Path
from unittest.mock import MagicMock

import pytest


_MCP_SRC = Path(__file__).resolve().parents[1] / "src"
if str(_MCP_SRC) not in sys.path:
    sys.path.insert(0, str(_MCP_SRC))

from cortex_mcp.tcp_client import UECommandError, UECommandTimeoutError


def _extract_tool(connection):
    """Register the wrapper tool and return statetree_compose."""
    from cortex_mcp.tools.composites.statetree import register_statetree_compose_tools

    tools: dict[str, callable] = {}

    class MockMCP:
        def tool(self, name=None, description=None, **_kwargs):
            def decorator(fn):
                tools[name or fn.__name__] = fn
                return fn

            return decorator

    register_statetree_compose_tools(MockMCP(), connection)
    # Mutations go out one-shot; one mock records every command in order.
    connection.send_command_once = connection.send_command
    return tools["statetree_compose"]


def test_register_statetree_compose_tools_registers_tool():
    """The explicit wrapper module should register statetree_compose."""
    tool = _extract_tool(MagicMock())
    assert callable(tool)


def test_statetree_compose_create_flow_translates_commands():
    """Create flow should create, mutate, validate, and compile in order."""
    connection = MagicMock()
    connection.send_command.side_effect = [
        {
            "success": True,
            "data": {
                "asset_path": "/Game/StateTrees/ST_Test",
                "fingerprint": {"revision": 1},
            },
        },
        {
            "success": True,
            "data": {
                "state_id": "state-idle",
                "fingerprint": {"revision": 2},
            },
        },
        {
            "success": True,
            "data": {
                "transition_id": "transition-root-idle",
                "fingerprint": {"revision": 3},
            },
        },
        {
            "success": True,
            "data": {
                "validated": True,
                "fingerprint": {"revision": 4},
            },
        },
        {
            "success": True,
            "data": {
                "compiled": True,
                "fingerprint": {"revision": 5},
            },
        },
    ]

    tool = _extract_tool(connection)
    result = json.loads(
        tool(
            mode="create",
            asset_path="/Game/StateTrees/ST_Test",
            schema_class="/Script/GameplayStateTreeModule.StateTreeComponentSchema",
            states=[
                {
                    "name": "Idle",
                    "parent_state_path": "Root",
                    "type": "State",
                }
            ],
            transitions=[
                {
                    "source_state_path": "Root",
                    "target_state_path": "Root/Idle",
                    "trigger": "OnCompleted",
                }
            ],
        )
    )

    assert result["success"] is True
    assert result["asset_path"] == "/Game/StateTrees/ST_Test"

    calls = connection.send_command.call_args_list
    assert [call.args[0] for call in calls] == [
        "statetree.create_asset",
        "statetree.add_state",
        "statetree.add_transition",
        "statetree.validate_asset",
        "statetree.compile",
    ]
    assert calls[0].args[1] == {
        "asset_path": "/Game/StateTrees/ST_Test",
        "schema_class": "/Script/GameplayStateTreeModule.StateTreeComponentSchema",
        "save": False,
    }
    assert calls[1].args[1]["expected_fingerprint"] == {"revision": 1}
    assert calls[2].args[1]["expected_fingerprint"] == {"revision": 2}
    assert calls[3].args[1]["expected_fingerprint"] == {"revision": 3}
    assert calls[4].args[1]["expected_fingerprint"] == {"revision": 4}


def test_statetree_compose_update_requires_expected_fingerprint():
    """Update mode should reject missing stale-write guards before sending commands."""
    connection = MagicMock()
    tool = _extract_tool(connection)

    result = json.loads(
        tool(
            mode="update",
            asset_path="/Game/StateTrees/ST_Test",
            states=[{"name": "Idle"}],
        )
    )

    assert result["success"] is False
    assert result["_error"]
    assert "expected_fingerprint" in result["_message"]
    connection.send_command.assert_not_called()


def test_statetree_compose_update_preflights_before_mutation():
    """Update flow should inspect first and stop before writes when preflight fails."""
    connection = MagicMock()
    connection.send_command.side_effect = [
        {
            "success": True,
            "data": {
                "asset_path": "/Game/StateTrees/ST_Test",
                "states": [
                    {"id": "root-id", "path": "Root", "children": []},
                    {"id": "idle-id", "path": "Root/Idle", "children": []},
                ],
                "fingerprint": {"revision": 7},
            },
        },
    ]

    tool = _extract_tool(connection)
    result = json.loads(
        tool(
            mode="update",
            asset_path="/Game/StateTrees/ST_Test",
            expected_fingerprint={"revision": 7},
            transitions=[
                {
                    "source_state_path": "Root",
                    "target_state_path": "Root/Missing",
                    "trigger": "OnCompleted",
                }
            ],
        )
    )

    assert result["success"] is False
    assert result["_error"]
    assert "Root/Missing" in result["_message"]
    calls = connection.send_command.call_args_list
    assert [call.args[0] for call in calls] == ["statetree.dump_tree"]


def test_statetree_compose_rejects_unsupported_operations():
    """Explicit operations should be limited to supported structure mutations."""
    connection = MagicMock()
    tool = _extract_tool(connection)

    result = json.loads(
        tool(
            mode="update",
            asset_path="/Game/StateTrees/ST_Test",
            expected_fingerprint={"revision": 3},
            operations=[{"command": "delete_asset"}],
        )
    )

    assert result["success"] is False
    assert result["_error"]
    assert "Unsupported StateTree compose command" in result["_message"]
    connection.send_command.assert_not_called()


def test_statetree_compose_processes_removals_before_additions():
    """Replacement updates should remove old structure before adding the replacement."""
    connection = MagicMock()
    connection.send_command.side_effect = [
        {
            "success": True,
            "data": {
                "asset_path": "/Game/StateTrees/ST_Test",
                "states": [
                    {"id": "root-id", "path": "Root", "children": ["idle-id"]},
                    {"id": "idle-id", "path": "Root/Idle", "children": []},
                ],
                "fingerprint": {"revision": 4},
            },
        },
        {"success": True, "data": {"fingerprint": {"revision": 5}}},
        {"success": True, "data": {"state_id": "idle-new", "fingerprint": {"revision": 6}}},
        {"success": True, "data": {"validated": True, "fingerprint": {"revision": 7}}},
        {"success": True, "data": {"compiled": True, "fingerprint": {"revision": 8}}},
    ]

    tool = _extract_tool(connection)
    result = json.loads(
        tool(
            mode="update",
            asset_path="/Game/StateTrees/ST_Test",
            expected_fingerprint={"revision": 4},
            removals={"states": [{"state_path": "Root/Idle"}]},
            states=[{"name": "Idle", "parent_state_path": "Root"}],
        )
    )

    assert result["success"] is True
    calls = connection.send_command.call_args_list
    assert [call.args[0] for call in calls] == [
        "statetree.dump_tree",
        "statetree.remove_state",
        "statetree.add_state",
        "statetree.validate_asset",
        "statetree.compile",
    ]


def test_statetree_compose_honors_validate_compile_and_save_flags():
    """Compose should expose workflow controls instead of always validating and compiling."""
    connection = MagicMock()
    connection.send_command.side_effect = [
        {
            "success": True,
            "data": {
                "asset_path": "/Game/StateTrees/ST_Test",
                "states": [{"id": "root-id", "path": "Root", "children": []}],
                "fingerprint": {"revision": 10},
            },
        },
        {
            "success": True,
            "data": {
                "state_id": "idle-id",
                "fingerprint": {"revision": 11},
            },
        },
    ]

    tool = _extract_tool(connection)
    result = json.loads(
        tool(
            mode="update",
            asset_path="/Game/StateTrees/ST_Test",
            expected_fingerprint={"revision": 10},
            validate=False,
            compile=False,
            save=True,
            states=[{"name": "Idle", "parent_state_path": "Root"}],
        )
    )

    assert result["success"] is True
    calls = connection.send_command.call_args_list
    assert [call.args[0] for call in calls] == [
        "statetree.dump_tree",
        "statetree.add_state",
    ]
    assert calls[1].args[1]["save"] is True


def test_statetree_compose_create_failure_attempts_cleanup():
    """Create failures should try to delete the partially created asset."""
    connection = MagicMock()
    connection.send_command.side_effect = [
        {
            "success": True,
            "data": {
                "asset_path": "/Game/StateTrees/ST_Test",
                "fingerprint": {"revision": 1},
            },
        },
        {
            "success": False,
            "error": "State insert failed",
        },
        {
            "success": True,
            "data": {},
        },
    ]

    tool = _extract_tool(connection)
    result = json.loads(
        tool(
            mode="create",
            asset_path="/Game/StateTrees/ST_Test",
            schema_class="/Script/GameplayStateTreeModule.StateTreeComponentSchema",
            states=[{"name": "Idle"}],
        )
    )

    assert result["success"] is False
    assert "cleanup" in result

    calls = connection.send_command.call_args_list
    assert [call.args[0] for call in calls] == [
        "statetree.create_asset",
        "statetree.add_state",
        "statetree.delete_asset",
    ]
    assert calls[2].args[1] == {
        "asset_path": "/Game/StateTrees/ST_Test",
        "force": True,
        "expected_fingerprint": {"revision": 1},
    }


# --- nodes, bindings, aliases, preflight (issue 451) ---------------------------------------------

ASSET = "/Game/StateTrees/ST_Test"
SCHEMA = "/Script/GameplayStateTreeModule.StateTreeComponentSchema"
TASK = "/Script/Test.Task"
CONDITION = "/Script/Test.Condition"
ROOT_ID = "11111111-1111-1111-1111-111111111111"
CHILD_ID = "22222222-2222-2222-2222-222222222222"
NODE_ID = "33333333-3333-3333-3333-333333333333"
_MUTATIONS_EXEMPT = {"statetree.dump_tree", "statetree.describe_node_class"}


class _FakeEditor:
    """Answers compose commands like the editor does; `failures` maps a command to the exception it raises."""

    def __init__(self, failures=None, dump=None):
        self.calls = []
        self.failures = dict(failures or {})
        self.dump = dump
        self.revision = 1
        self.created = 0
        self.disallowed_slots = set()

    def commands(self):
        return [command for command, _params in self.calls]

    def mutations(self):
        return [command for command in self.commands() if command not in _MUTATIONS_EXEMPT]

    def params(self, command):
        return [params for name, params in self.calls if name == command]

    def send_command(self, command, params=None, **_kwargs):
        params = json.loads(json.dumps(params or {}))
        self.calls.append((command, params))
        queued = self.failures.get(command)
        if queued:
            failure = queued.pop(0)
            if failure is not None:
                raise failure
        data = {}
        if command == "statetree.describe_node_class":
            if params.get("class") not in (None, TASK, CONDITION):
                raise UECommandError(command, "INVALID_FIELD", f"class '{params['class']}' is neither a node struct nor a class")
            if params.get("class") is None and params["slot"] in self.disallowed_slots:
                raise UECommandError(command, "INVALID_OPERATION", f"Cannot use slot {params['slot']}")
            data = {"instance_properties": ["Duration", "Count"], "node_properties": ["bTaskEnabled"]}
        elif command == "statetree.dump_tree":
            data = dict(self.dump or {"states": [{"id": ROOT_ID, "path": "Root", "name": "Root", "type": "State"}]})
            data.setdefault("fingerprint", {"revision": self.revision})
            return {"success": True, "data": data}
        else:
            self.revision += 1
            if command in ("statetree.add_node", "statetree.add_transition"):
                self.created += 1
                key = "node_id" if command == "statetree.add_node" else "transition_id"
                data[key] = f"00000000-0000-0000-0000-{self.created:012d}"
            if command == "statetree.create_asset":
                data["asset_path"] = params["asset_path"]
        data["fingerprint"] = {"revision": self.revision}
        return {"success": True, "data": data}

    send_command_once = send_command


def _compose(editor, **kwargs):
    connection = MagicMock()
    connection.send_command.side_effect = editor.send_command
    tool = _extract_tool(connection)
    kwargs.setdefault("asset_path", ASSET)
    if kwargs.get("mode", "create") == "create":
        kwargs.setdefault("schema_class", SCHEMA)
    else:
        kwargs.setdefault("expected_fingerprint", {"revision": editor.revision})
    return json.loads(tool(**kwargs))


def _full_tree():
    return {
        "states": [{"name": "Idle", "parent_state_path": "Root"}],
        "transitions": [{"alias": "Done", "source_state_path": "Root/Idle", "target_state_path": "Root"}],
        "nodes": [
            {"alias": "Wait", "slot": "task", "class": TASK, "owner_ref": "Root/Idle", "properties": {"Duration": 2}},
            {"alias": "CanEnter", "slot": "enter_condition", "class": CONDITION, "owner_ref": "Root/Idle"},
            {"alias": "CanLeave", "slot": "transition_condition", "class": CONDITION, "owner_ref": "Done"},
        ],
        "bindings": [{"from_ref": "Wait", "from_path": "Count", "to_ref": "CanLeave", "to_path": "Count"}],
    }


def test_full_tree_is_built_in_dependency_order_with_aliases_resolved():
    editor = _FakeEditor()
    result = _compose(editor, **_full_tree())

    assert result["success"] is True, result
    assert editor.mutations() == [
        "statetree.create_asset", "statetree.add_state", "statetree.add_transition",
        "statetree.add_node", "statetree.set_node_properties", "statetree.add_node", "statetree.add_node",
        "statetree.add_binding", "statetree.validate_asset", "statetree.compile",
    ]
    aliases = result["aliases"]
    assert sorted(aliases) == ["CanEnter", "CanLeave", "Done", "Wait"]
    task, _enter, leave = editor.params("statetree.add_node")
    assert task["state_path"] == "Root/Idle" and "alias" not in task
    assert leave["transition_id"] == aliases["Done"]
    assert editor.params("statetree.set_node_properties")[0]["node_id"] == aliases["Wait"]
    binding = editor.params("statetree.add_binding")[0]
    assert binding["source"] == {"kind": "node", "node_id": aliases["Wait"], "property_path": "Count"}
    assert binding["target"] == {"node_id": aliases["CanLeave"], "property_path": "Count"}
    assert result["completed_steps"] == result["total_steps"] == 10
    assert result["saved"] is True


@pytest.mark.parametrize(
    "spec, message",
    [
        ({"nodes": [{"alias": "Wait", "slot": "task", "class": TASK, "owner_ref": "Root"}],
          "bindings": [{"from_ref": "Ghost", "from_path": "Count", "to_ref": "Wait", "to_path": "Count"}]}, "Ghost"),
        ({"nodes": [{"slot": "task", "class": "/Script/Test.Nope", "owner_ref": "Root"}]}, "Nope"),
        ({"nodes": [{"slot": "tasks", "class": TASK, "owner_ref": "Root"}]}, "slot"),
        ({"nodes": [{"slot": "enter_condition", "class": CONDITION, "owner_ref": "Root/Gone"}]}, "Root/Gone"),
        ({"nodes": [{"slot": "transition_condition", "class": CONDITION, "owner_ref": "Root"}]}, "Root"),
        ({"nodes": [{"slot": "global_task", "class": TASK, "owner_ref": "Root"}]}, "owner"),
        ({"states": [{"name": "Group", "type": "Group"}],
          "nodes": [{"slot": "task", "class": TASK, "owner_ref": "Root/Group"}]}, "State and Subtree"),
        ({"nodes": [{"slot": "task", "class": TASK, "owner_ref": "Root", "dry_run": True}]}, "dry_run"),
        ({"nodes": [{"alias": "Wait", "slot": "task", "class": TASK, "owner_ref": "Root", "properties": {"Durationn": 1}}]},
         "Durationn"),
        ({"nodes": [{"alias": "Wait", "slot": "task", "class": TASK, "owner_ref": "Root"}],
          "bindings": [{"to_ref": "Wait", "to_path": "Cuont[0]", "kind": "context"}]}, "Cuont"),
        ({"nodes": [{"alias": "A", "slot": "task", "class": TASK, "owner_ref": "Root"},
                    {"alias": "A", "slot": "task", "class": TASK, "owner_ref": "Root"}]}, "A"),
        ({"operations": [
            {"command": "set_node_properties", "params": {"node_id": "Late", "properties": {"Count": 1}}},
            {"command": "add_node", "params": {"alias": "Late", "slot": "task", "class": TASK, "state_path": "Root"}},
        ]}, "before"),
        ({"operations": [
            {"command": "add_node", "params": {"slot": "task", "class": TASK, "state_path": "Root", "dry_run": True}},
        ]}, "dry_run"),
        ({"bindings": [{"to_ref": "x", "to_path": "Count", "kind": ["node"]}]}, "binding kind"),
        ({"operations": [{"command": 5}]}, "command"),
        ({"nodes": [{"alias": "#1", "slot": "task", "class": TASK, "owner_ref": "Root"}]}, "Invalid alias"),
        ({"nodes": [{"slot": "task", "class": TASK, "owner_ref": "Root", "index": 1}]}, "out of range"),
        ({"nodes": [{"slot": "task", "class": TASK, "owner_ref": "Root", "index": None}]}, "index"),
        ({"nodes": [{"slot": "task", "class": TASK, "owner_ref": "Root", "index": float("inf")}]}, "index"),
        ({"nodes": [{"alias": "W", "slot": "task", "class": TASK, "owner_ref": "Root"}],
          "bindings": [{"from_ref": "W", "from_path": "Count", "completion": "Succeeds",
                        "to_ref": "W", "to_path": "Count"}]}, "exactly one"),
        ({"transitions": [{"source_state_path": "Root"}]}, "target"),
        ({"removals": {"states": [{"state_path": "Root"}]}}, "root"),
        ({"states": [{"name": "A"}, {"name": "B", "parent_state_path": "Root/A"}],
          "operations": [], "removals": {}, "transitions": [{"source_state_path": "Root/A/Gone"}]}, "Root/A/Gone"),
    ],
)
def test_bad_plan_is_refused_before_anything_is_written(spec, message):
    editor = _FakeEditor()
    result = _compose(editor, **spec)

    assert result["success"] is False
    assert message in result["_message"]
    assert editor.mutations() == []


def test_selectors_are_matched_as_the_editor_matches_them():
    editor = _FakeEditor()
    result = _compose(
        editor,
        root_name="Main",
        states=[{"name": "Sub", "type": "EStateTreeStateType::Subtree"}, {"name": "Leaf", "parent_state_path": "main/sub"}],
        nodes=[{"slot": "Task", "class": TASK, "owner_ref": "MAIN/SUB/leaf"}],
    )

    assert result["success"] is True, result


def test_update_resolves_existing_nodes_and_states_created_in_the_same_call():
    dump = {
        "states": [{
            "id": ROOT_ID, "path": "Root", "name": "Root", "type": "State", "children": [],
            "nodes": [{"id": NODE_ID, "kind": "Task"}],
        }],
    }
    editor = _FakeEditor(dump=dump)
    result = _compose(
        editor,
        mode="update",
        node_removals=[{"node_id": NODE_ID}],
        states=[{"name": "A", "parent_state_path": "Root"}, {"name": "B", "parent_state_path": "Root/A"}],
    )

    assert result["success"] is True, result
    assert editor.mutations()[:3] == ["statetree.remove_node", "statetree.add_state", "statetree.add_state"]
    assert editor.params("statetree.dump_tree")[0]["include_nodes"] is True

    refused = _FakeEditor(dump=dump)
    result = _compose(refused, mode="update", node_removals=[{"node_id": CHILD_ID}])
    assert result["success"] is False
    assert refused.mutations() == []


def test_update_with_stale_fingerprint_sends_no_step():
    editor = _FakeEditor()
    result = _compose(editor, mode="update", expected_fingerprint={"revision": 99}, **_full_tree())

    assert result["success"] is False
    assert editor.commands() == ["statetree.dump_tree"]


def test_refused_step_in_create_mode_deletes_the_asset_with_the_reported_fingerprint():
    refusal = UECommandError(
        "statetree.compile", "COMPILE_FAILED", "StateTree compilation failed", {"fingerprint": {"revision": 77}})
    stale = UECommandError(
        "statetree.delete_asset", "STALE_PRECONDITION", "stale", {"current_fingerprint": {"revision": 78}})
    editor = _FakeEditor(failures={"statetree.compile": [refusal], "statetree.delete_asset": [stale]})
    result = _compose(editor, **_full_tree())

    assert result["success"] is False
    assert result["_error"] == "COMPILE_FAILED"
    assert result["failed_step"]["command"] == "statetree.compile"
    assert [params["expected_fingerprint"] for params in editor.params("statetree.delete_asset")] == [
        {"revision": 77}, {"revision": 78}]
    assert result["cleanup"]["success"] is True


def test_lost_response_in_create_mode_leaves_the_asset():
    editor = _FakeEditor(failures={"statetree.add_node": [UECommandTimeoutError("no response")]})
    result = _compose(editor, **_full_tree())

    assert result["success"] is False
    assert result["_error"] == "CONNECTION_ERROR"
    assert result["failed_step"]["outcome"] == "unknown"
    assert result["cleanup"]["attempted"] is False
    assert editor.params("statetree.delete_asset") == []


@pytest.mark.parametrize("changed, outcome", [(False, "not_applied"), (True, "partially_applied")])
def test_failed_update_reports_the_committed_steps(changed, outcome):
    editor = _FakeEditor()
    refusal = UECommandError("statetree.add_node", "INVALID_OPERATION", "refused")

    def send(command, params=None, **kwargs):
        if command == "statetree.add_node":
            editor.calls.append((command, params))
            if changed:
                editor.revision += 1
            raise refusal
        return editor.send_command(command, params, **kwargs)

    connection = MagicMock()
    connection.send_command.side_effect = send
    result = json.loads(_extract_tool(connection)(
        mode="update",
        asset_path=ASSET,
        expected_fingerprint={"revision": 1},
        states=[{"name": "Idle"}],
        nodes=[{"slot": "task", "class": TASK, "owner_ref": "Root/Idle"}],
    ))

    assert result["success"] is False
    assert [step["command"] for step in result["committed_steps"]] == ["statetree.add_state"]
    assert result["failed_step"]["outcome"] == outcome
    assert result["saved"] is False
    assert "cleanup" not in result or result["cleanup"] is None
    assert "statetree.delete_asset" not in editor.commands()


def test_dry_run_checks_the_plan_without_writing():
    editor = _FakeEditor()
    result = _compose(editor, dry_run=True, **_full_tree())

    assert result["success"] is True, result
    assert result["applied"] is False
    assert editor.mutations() == ["statetree.create_asset"]
    assert editor.params("statetree.create_asset")[0]["dry_run"] is True
    assert result["planned"][0]["command"] == "statetree.create_asset"
    assert result["total_steps"] == 10


def test_explicit_operations_can_use_aliases_from_earlier_operations():
    editor = _FakeEditor()
    result = _compose(editor, operations=[
        {"command": "add_node", "params": {"alias": "Wait", "slot": "task", "class": TASK, "state_path": "Root"}},
        {"command": "add_node", "params": {"alias": "Other", "slot": "task", "class": TASK, "state_path": "Root"}},
        {"command": "add_binding", "params": {
            "target": {"node_id": "Other", "property_path": "Count"},
            "source": {"kind": "node", "node_id": "Wait", "property_path": "Count"},
        }},
        {"command": "remove_node", "params": {"node_id": "Wait"}},
    ])

    assert result["success"] is True, result
    aliases = result["aliases"]
    assert editor.params("statetree.add_binding")[0]["source"]["node_id"] == aliases["Wait"]
    assert editor.params("statetree.remove_node")[0]["node_id"] == aliases["Wait"]


def test_moving_a_planned_node_to_another_slot_keeps_it_checkable():
    editor = _FakeEditor()
    result = _compose(editor, operations=[
        {"command": "add_node", "params": {"alias": "C", "slot": "task", "class": TASK, "state_path": "Root"}},
        {"command": "move_node", "params": {"node_id": "C", "new_slot": "global_task"}},
        {"command": "set_node_properties", "params": {"node_id": "C", "properties": {"Count": 1}}},
    ])

    assert result["success"] is True, result


def test_move_to_a_slot_the_schema_lacks_is_refused_before_anything_is_written():
    dump = {"states": [{"id": ROOT_ID, "path": "Root", "name": "Root", "type": "State",
                        "nodes": [{"id": NODE_ID, "kind": "Task"}]}]}
    editor = _FakeEditor(dump=dump)
    editor.disallowed_slots = {"single_task"}
    result = _compose(editor, mode="update", operations=[
        {"command": "add_state", "params": {"name": "A"}},
        {"command": "move_node", "params": {"node_id": NODE_ID, "new_slot": "single_task"}},
    ])

    assert result["success"] is False
    assert result["_error"] == "INVALID_OPERATION"
    assert editor.mutations() == []


def test_scalar_names_cased_kinds_and_whole_float_indexes_stay_accepted():
    editor = _FakeEditor()
    renamed = _compose(_FakeEditor(), operations=[
        {"command": "add_state", "params": {"name": "A"}},
        {"command": "rename_state", "params": {"state_path": "Root/A", "name": 5.0}},
        {"command": "add_state", "params": {"name": "x", "parent_state_path": "Root/5"}},
    ])
    assert renamed["success"] is True, renamed

    result = _compose(
        editor,
        states=[{"name": 5}],
        nodes=[{"alias": "W", "slot": "task", "class": TASK, "owner_ref": "Root/5", "index": 0.0}],
        bindings=[{"to_ref": "W", "to_path": "Count", "kind": "Context"}],
    )

    assert result["success"] is True, result


# --- transition depth (issue 453) ----------------------------------------------------------------

TRANSITION_ID = "44444444-4444-4444-4444-444444444444"


def _dump_with_transition(delegate=None):
    return {"states": [{
        "id": ROOT_ID, "path": "Root", "name": "Root", "type": "State", "children": [],
        "nodes": [{"id": NODE_ID, "kind": "Task"}],
        "transitions": [{"id": TRANSITION_ID, "delegate": delegate}],
    }]}


def test_target_kinds_need_a_state_only_for_goto():
    editor = _FakeEditor()
    result = _compose(editor, transitions=[
        {"trigger": "OnTick", "target": {"kind": "succeeded"}},
        {"trigger": "OnTick", "target": {"kind": "goto", "state_path": "Root"}},
    ])
    assert result["success"] is True, result


@pytest.mark.parametrize("target, message", [
    ({"kind": "goto"}, "target"),
    ({"kind": "goto", "state_path": "Root/Gone"}, "Root/Gone"),
    ({"kind": "failed", "state_path": "Root"}, "goto"),
])
def test_bad_target_is_refused_before_anything_is_written(target, message):
    editor = _FakeEditor()
    result = _compose(editor, transitions=[{"trigger": "OnTick", "target": target}])

    assert result["success"] is False
    assert message in result["_message"]
    assert editor.mutations() == []


def test_listener_from_a_node_of_the_same_call_is_wired_after_the_node_exists():
    editor = _FakeEditor()
    result = _compose(
        editor,
        transitions=[{"alias": "Heard", "trigger": "OnDelegate", "target_state_path": "Root",
                      "delay": {"duration": 1}}],
        nodes=[{"alias": "Wait", "slot": "task", "class": TASK, "owner_ref": "Root"}],
        bindings=[{"from_ref": "Wait", "from_path": "Count", "to_ref": "Heard", "to_path": "DelegateListener"}],
    )

    assert result["success"] is True, result
    assert editor.mutations()[1:4] == [
        "statetree.add_transition", "statetree.add_node", "statetree.set_transition_properties"]
    added = editor.params("statetree.add_transition")[0]
    # A disabled OnTick transition accepts every other field and stays inert until the listener exists.
    assert added["trigger"] == "OnTick" and added["enabled"] is False and added["delay"] == {"duration": 1}
    wired = editor.params("statetree.set_transition_properties")[0]
    assert wired["transition_id"] == result["aliases"]["Heard"]
    assert wired["properties"] == {"trigger": "OnDelegate", "enabled": True, "delegate": {
        "kind": "node", "node_id": result["aliases"]["Wait"], "property_path": "Count"}}


@pytest.mark.parametrize("stored, written, final", [
    (False, {}, False),
    (True, {}, True),
    (True, {"enabled": False}, False),
])
def test_deferred_switch_of_an_existing_transition_restores_enabled_and_keeps_the_step_flags(stored, written, final):
    dump = _dump_with_transition()
    dump["states"][0]["transitions"][0]["enabled"] = stored
    editor = _FakeEditor(dump=dump)
    result = _compose(editor, mode="update", save=False, validate=False, compile=False, operations=[
        {"command": "set_transition_properties", "params": {
            "transition_id": TRANSITION_ID, "properties": {"trigger": "OnDelegate", **written}}},
        {"command": "add_binding", "params": {
            "save": True,
            "target": {"transition_id": TRANSITION_ID, "property_path": "DelegateListener"},
            "source": {"kind": "node", "node_id": NODE_ID, "property_path": "Count"}}},
    ])

    assert result["success"] is True, result
    placeholder, wired = editor.params("statetree.set_transition_properties")
    assert placeholder["properties"]["enabled"] is False
    assert wired["properties"]["enabled"] is final
    assert wired["save"] is True and result["saved"] is True


@pytest.mark.parametrize("spec", [
    {"transitions": [{"trigger": "OnDelegate", "target_state_path": "Root"}]},
    {"operations": [{"command": "set_transition_properties", "params": {
        "transition_id": TRANSITION_ID, "properties": {"trigger": "EStateTreeTransitionTrigger::OnDelegate"}}}]},
    {"operations": [{"command": "set_transition_properties", "params": {
        "transition_id": TRANSITION_ID,
        "properties": {"trigger": "OnDelegate", "delegate": {"kind": "node", "node_id": "Ghost"}}}}]},
])
def test_on_delegate_without_a_usable_listener_is_refused_before_anything_is_written(spec):
    editor = _FakeEditor(dump=_dump_with_transition())
    result = _compose(editor, mode="update", **spec)

    assert result["success"] is False
    assert editor.mutations() == []


def test_inline_listener_on_an_existing_node_and_a_stored_listener_are_accepted():
    source = {"kind": "node", "node_id": NODE_ID, "property_path": "Count"}
    inline = _FakeEditor(dump=_dump_with_transition())
    result = _compose(inline, mode="update", operations=[{"command": "set_transition_properties", "params": {
        "transition_id": TRANSITION_ID, "properties": {"trigger": "OnDelegate", "delegate": source}}}])
    assert result["success"] is True, result
    assert inline.params("statetree.dump_tree")[0]["include_nodes"] is True

    stored = _FakeEditor(dump=_dump_with_transition(delegate={"source_path": "Count"}))
    result = _compose(stored, mode="update", operations=[{"command": "set_transition_properties", "params": {
        "transition_id": TRANSITION_ID, "properties": {"trigger": "OnDelegate"}}}])
    assert result["success"] is True, result
