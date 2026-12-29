"""Unit tests for material composite tool helper functions."""

import os
import sys
from pathlib import Path

import pytest
from unittest.mock import MagicMock, patch
import json

# Add tools directory to path for imports
tools_dir = Path(__file__).parent.parent / "tools"
sys.path.insert(0, str(tools_dir))

from cortex_mcp.material_expressions import resolve_expression_class
from cortex_mcp import wiki
from material.composites import (
    _validate_spec,
    _build_batch_commands,
    _validate_instance_spec,
    _build_instance_batch_commands,
    _infer_param_type,
    register_material_composite_tools,
)


def _extract_tools(connection):
    """Register composite tools with a mock MCP and return tool dict."""
    tools = {}

    class MockMCP:
        def tool(self):
            def decorator(fn):
                tools[fn.__name__] = fn
                return fn
            return decorator

    register_material_composite_tools(MockMCP(), connection)
    return tools


class TestClassNameResolution:
    """Test resolve_expression_class() function."""

    def test_short_name_to_full(self):
        """Short name maps to full UE class name."""
        assert resolve_expression_class("TextureSample") == "MaterialExpressionTextureSample"
        assert resolve_expression_class("ScalarParameter") == "MaterialExpressionScalarParameter"
        assert resolve_expression_class("Multiply") == "MaterialExpressionMultiply"

    def test_full_name_passthrough(self):
        """Full class name passes through unchanged."""
        assert resolve_expression_class("MaterialExpressionCustom") == "MaterialExpressionCustom"
        assert resolve_expression_class("MaterialExpressionTextureSample") == "MaterialExpressionTextureSample"

    def test_unknown_gets_prefix(self):
        """Unknown class name gets MaterialExpression prefix."""
        assert resolve_expression_class("MyCustomNode") == "MaterialExpressionMyCustomNode"
        assert resolve_expression_class("FooBar") == "MaterialExpressionFooBar"

    def test_special_mapping(self):
        """Special mappings like Lerp → LinearInterpolate."""
        assert resolve_expression_class("Lerp") == "MaterialExpressionLinearInterpolate"
        assert resolve_expression_class("Desaturation") == "MaterialExpressionDesaturation"


class TestParamTypeInference:
    """Test _infer_param_type() from node class."""

    def test_scalar_parameter(self):
        """ScalarParameter nodes infer as scalar."""
        assert _infer_param_type("ScalarParameter") == "scalar"
        assert _infer_param_type("MaterialExpressionScalarParameter") == "scalar"

    def test_vector_parameter(self):
        """VectorParameter nodes infer as vector."""
        assert _infer_param_type("VectorParameter") == "vector"
        assert _infer_param_type("MaterialExpressionVectorParameter") == "vector"

    def test_texture_parameter(self):
        """TextureParameter nodes infer as texture."""
        assert _infer_param_type("TextureParameter") == "texture"
        assert _infer_param_type("MaterialExpressionTextureSampleParameter2D") == "texture"

    def test_static_switch_parameter(self):
        """StaticSwitchParameter is not a runtime parameter — returns None."""
        assert _infer_param_type("StaticSwitchParameter") is None

    def test_non_parameter_node(self):
        """Non-parameter nodes return None."""
        assert _infer_param_type("Multiply") is None
        assert _infer_param_type("Constant") is None
        assert _infer_param_type("Time") is None

    def test_unknown_class(self):
        """Unknown class returns None."""
        assert _infer_param_type("MaterialExpressionCustomThing") is None


class TestValidation:
    """Test _validate_spec() function."""

    def test_missing_name(self):
        """Validation fails when name is missing."""
        with pytest.raises(ValueError, match="Missing required field: name"):
            _validate_spec("", "/Game/", [], [])

    def test_missing_path(self):
        """Validation fails when path is missing."""
        with pytest.raises(ValueError, match="Missing required field: path"):
            _validate_spec("M_Test", "", [], [])

    def test_duplicate_node_names(self):
        """Validation fails on duplicate node names."""
        nodes = [
            {"name": "Node1", "class": "Constant"},
            {"name": "Node1", "class": "Multiply"},
        ]
        with pytest.raises(ValueError, match="Duplicate"):
            _validate_spec("M_Test", "/Game/", nodes, [])

    def test_unknown_source_node(self):
        """Validation fails when connection references unknown source node."""
        nodes = [{"name": "A", "class": "Constant"}]
        connections = [{"from": "B.Output", "to": "Material.BaseColor"}]
        with pytest.raises(ValueError, match="Unknown source node"):
            _validate_spec("M_Test", "/Game/", nodes, connections)

    def test_unknown_target_node(self):
        """Validation fails when connection references unknown target node."""
        nodes = [{"name": "A", "class": "Constant"}]
        connections = [{"from": "A.0", "to": "UnknownNode.Input"}]
        with pytest.raises(ValueError, match="Unknown target node"):
            _validate_spec("M_Test", "/Game/", nodes, connections)

    def test_material_target_allowed(self):
        """Validation allows 'Material' as special target node."""
        nodes = [{"name": "A", "class": "Constant"}]
        connections = [{"from": "A.0", "to": "Material.BaseColor"}]
        # Should not raise
        _validate_spec("M_Test", "/Game/", nodes, connections)

    def test_ref_syntax_in_params_rejected(self):
        """Validation rejects $steps[ in node params."""
        nodes = [
            {
                "name": "A",
                "class": "Constant",
                "params": {"Value": "$steps[0].data.something"},
            }
        ]
        with pytest.raises(ValueError, match=r"\$steps\["):
            _validate_spec("M_Test", "/Game/", nodes, [])

    def test_invalid_connection_format(self):
        """Validation fails when connection format is invalid."""
        nodes = [{"name": "A", "class": "Constant"}]
        connections = [{"from": "InvalidFormat", "to": "Material.BaseColor"}]
        with pytest.raises(ValueError, match="Invalid 'from'"):
            _validate_spec("M_Test", "/Game/", nodes, connections)


class TestInstancesInGraphSpec:
    """Test _validate_spec() with instances parameter."""

    def _sample_nodes(self):
        """Return sample nodes with parameter expressions."""
        return [
            {"name": "Color", "class": "VectorParameter", "params": {"ParameterName": "BaseColor"}},
            {"name": "Rough", "class": "ScalarParameter", "params": {"ParameterName": "Roughness"}},
        ]

    def test_valid_instances(self):
        """Valid instances pass validation."""
        nodes = self._sample_nodes()
        instances = [
            {
                "name": "MI_Red",
                "parameters": {
                    "BaseColor": {"R": 1, "G": 0, "B": 0, "A": 1},
                    "Roughness": 0.5,
                },
            },
        ]
        _validate_spec("M_Test", "/Game/", nodes, [], instances=instances)

    def test_none_instances_allowed(self):
        """None instances is allowed (no instances created)."""
        _validate_spec("M_Test", "/Game/", [{"name": "A", "class": "Constant"}], [], instances=None)

    def test_instances_not_list(self):
        """Validation fails when instances is not a list."""
        with pytest.raises(ValueError, match="instances must be a list"):
            _validate_spec("M_Test", "/Game/", [], [], instances="bad")

    def test_instance_missing_name(self):
        """Validation fails when instance missing name."""
        with pytest.raises(ValueError, match="missing 'name'"):
            _validate_spec("M_Test", "/Game/", [], [], instances=[{"parameters": {}}])

    def test_instance_parameters_not_dict(self):
        """Validation fails when instance parameters is not a dict."""
        with pytest.raises(ValueError, match="'parameters' must be a dict"):
            _validate_spec("M_Test", "/Game/", [], [], instances=[{"name": "MI_X", "parameters": []}])

    def test_instance_param_not_in_nodes(self):
        """Validation fails when instance parameter name not found in nodes."""
        nodes = self._sample_nodes()
        instances = [{"name": "MI_X", "parameters": {"NonExistent": 0.5}}]
        with pytest.raises(ValueError, match="not found in parent material.*Available"):
            _validate_spec("M_Test", "/Game/", nodes, [], instances=instances)

    def test_instance_param_type_not_inferable(self):
        """Validation fails when parameter node class is not inferable."""
        nodes = [
            {"name": "Mul", "class": "Multiply", "params": {"ParameterName": "NotAParam"}},
        ]
        instances = [{"name": "MI_X", "parameters": {"NotAParam": 0.5}}]
        with pytest.raises(ValueError, match="Cannot infer type"):
            _validate_spec("M_Test", "/Game/", nodes, [], instances=instances)

    def test_duplicate_instance_names(self):
        """Validation fails on duplicate instance names."""
        nodes = self._sample_nodes()
        instances = [
            {"name": "MI_Same", "parameters": {"Roughness": 0.5}},
            {"name": "MI_Same", "parameters": {"Roughness": 0.8}},
        ]
        with pytest.raises(ValueError, match="Duplicate instance name"):
            _validate_spec("M_Test", "/Game/", nodes, [], instances=instances)

    def test_empty_parameters_dict_allowed(self):
        """Instance with empty parameters dict is valid."""
        nodes = self._sample_nodes()
        instances = [{"name": "MI_Default", "parameters": {}}]
        _validate_spec("M_Test", "/Game/", nodes, [], instances=instances)

    def test_parameters_defaults_to_empty(self):
        """Instance without parameters key defaults to empty dict."""
        instances = [{"name": "MI_NoParams"}]
        _validate_spec("M_Test", "/Game/", [], [], instances=instances)

    def test_instance_path_must_be_string(self):
        """Validation fails when instance path is not a string."""
        nodes = self._sample_nodes()
        instances = [{"name": "MI_BadPath", "path": 123, "parameters": {"Roughness": 0.5}}]
        with pytest.raises(ValueError, match="path must be a non-empty string"):
            _validate_spec("M_Test", "/Game/", nodes, [], instances=instances)


class TestBatchCommandGeneration:
    """Test _build_batch_commands() function."""

    def test_basic_material(self):
        """Basic material with single node and connection."""
        nodes = [{"name": "Color", "class": "Constant3Vector"}]
        connections = [{"from": "Color.RGB", "to": "Material.BaseColor"}]

        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections)

        # Step 0: create_material
        assert commands[0]["command"] == "material.create_material"
        assert commands[0]["params"]["name"] == "M_Test"
        assert commands[0]["params"]["asset_path"] == "/Game"

        # Step 1: add_node
        assert commands[1]["command"] == "material.add_node"
        assert commands[1]["params"]["asset_path"] == "$steps[0].data.asset_path"
        assert commands[1]["params"]["expression_class"] == "MaterialExpressionConstant3Vector"

        # Step 2: connect
        assert commands[2]["command"] == "material.connect"
        assert commands[2]["params"]["source_node"] == "$steps[1].data.node_id"
        assert commands[2]["params"]["source_output"] == "RGB"
        assert commands[2]["params"]["target_node"] == "MaterialResult"
        assert commands[2]["params"]["target_input"] == "BaseColor"

    def test_expression_to_expression_connection(self):
        """Connection between two expression nodes uses $ref for both."""
        nodes = [
            {"name": "A", "class": "Constant"},
            {"name": "B", "class": "Multiply"},
        ]
        connections = [{"from": "A.Output", "to": "B.A"}]

        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections)

        # Find connect command
        connect = [c for c in commands if c["command"] == "material.connect"][0]
        assert connect["params"]["source_node"] == "$steps[1].data.node_id"
        assert connect["params"]["target_node"] == "$steps[2].data.node_id"

    def test_node_with_params_generates_set_property(self):
        """Nodes with params generate set_node_property commands."""
        nodes = [
            {
                "name": "Tex",
                "class": "TextureSample",
                "params": {"Texture": "/Game/T_Base", "SamplerType": "LinearColor"},
            }
        ]
        connections = []

        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections)

        # Step 0: create_material
        assert commands[0]["command"] == "material.create_material"
        # Step 1: add_node
        assert commands[1]["command"] == "material.add_node"
        # Step 2,3: set_node_property (order not guaranteed)
        set_props = [c for c in commands if c["command"] == "material.set_node_property"]
        assert len(set_props) == 2
        assert set_props[0]["params"]["node_id"] == "$steps[1].data.node_id"
        assert set_props[1]["params"]["node_id"] == "$steps[1].data.node_id"

        prop_names = {p["params"]["property_name"] for p in set_props}
        assert prop_names == {"Texture", "SamplerType"}

    def test_command_order(self):
        """Commands are ordered: create, add_node, set_property, connect."""
        nodes = [
            {"name": "A", "class": "Constant", "params": {"R": 1.0}},
            {"name": "B", "class": "Multiply"},
        ]
        connections = [{"from": "A.Output", "to": "B.A"}]

        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections)

        # Expected order:
        # 0: create_material
        # 1: add_node (A)
        # 2: add_node (B)
        # 3: set_node_property (A.R)
        # 4: connect
        assert commands[0]["command"] == "material.create_material"
        assert commands[1]["command"] == "material.add_node"
        assert commands[2]["command"] == "material.add_node"
        assert commands[3]["command"] == "material.set_node_property"
        assert commands[4]["command"] == "material.connect"

        # Verify step indices in set_property and connect
        assert commands[3]["params"]["node_id"] == "$steps[1].data.node_id"
        assert commands[4]["params"]["source_node"] == "$steps[1].data.node_id"
        assert commands[4]["params"]["target_node"] == "$steps[2].data.node_id"


class TestBatchCommandsWithInstances:
    """Test _build_batch_commands() with instances parameter."""

    def _sample_nodes(self):
        return [
            {"name": "Color", "class": "VectorParameter", "params": {"ParameterName": "BaseColor"}},
            {"name": "Rough", "class": "ScalarParameter", "params": {"ParameterName": "Roughness"}},
        ]

    def test_material_plus_one_instance(self):
        """Material with one instance generates correct command sequence."""
        nodes = self._sample_nodes()
        connections = [{"from": "Color.0", "to": "Material.BaseColor"}]
        instances = [
            {
                "name": "MI_Red",
                "parameters": {
                    "BaseColor": {"R": 1, "G": 0, "B": 0, "A": 1},
                    "Roughness": 0.5,
                },
            },
        ]

        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections, instances=instances)
        cmd_types = [c["command"] for c in commands]

        assert cmd_types[0] == "material.create_material"
        assert "core.save_asset" in cmd_types
        assert "material.create_instance" in cmd_types
        assert "material.set_parameters" in cmd_types

        save_idx = cmd_types.index("core.save_asset")
        inst_idx = cmd_types.index("material.create_instance")
        assert save_idx < inst_idx

        create_inst = commands[inst_idx]
        assert create_inst["params"]["parent_material"] == "$steps[0].data.asset_path"

        set_params = [c for c in commands if c["command"] == "material.set_parameters"]
        assert len(set_params) == 1
        assert set_params[0]["params"]["asset_path"] == f"$steps[{inst_idx}].data.asset_path"

        params_list = set_params[0]["params"]["parameters"]
        param_types = {p["parameter_name"]: p["parameter_type"] for p in params_list}
        assert param_types["BaseColor"] == "vector"
        assert param_types["Roughness"] == "scalar"

    def test_material_plus_two_instances(self):
        """Two instances generate separate create + set_parameters blocks."""
        nodes = self._sample_nodes()
        instances = [
            {"name": "MI_A", "parameters": {"Roughness": 0.3}},
            {"name": "MI_B", "parameters": {"Roughness": 0.8}},
        ]

        commands = _build_batch_commands("M_Test", "/Game/", nodes, [], instances=instances)

        create_instances = [
            (i, c) for i, c in enumerate(commands) if c["command"] == "material.create_instance"
        ]
        assert len(create_instances) == 2
        for _, cmd in create_instances:
            assert cmd["params"]["parent_material"] == "$steps[0].data.asset_path"

        set_params = [(i, c) for i, c in enumerate(commands) if c["command"] == "material.set_parameters"]
        assert len(set_params) == 2
        assert set_params[0][1]["params"]["asset_path"] == f"$steps[{create_instances[0][0]}].data.asset_path"
        assert set_params[1][1]["params"]["asset_path"] == f"$steps[{create_instances[1][0]}].data.asset_path"

    def test_instance_inherits_path(self):
        """Instance path defaults to material path."""
        nodes = [{"name": "R", "class": "ScalarParameter", "params": {"ParameterName": "R"}}]
        instances = [{"name": "MI_X", "parameters": {"R": 0.5}}]
        commands = _build_batch_commands("M_Test", "/Game/Materials/", nodes, [], instances=instances)

        create_inst = [c for c in commands if c["command"] == "material.create_instance"][0]
        assert create_inst["params"]["asset_path"] == "/Game/Materials"

    def test_instance_with_path_override(self):
        """Instance can override the default path."""
        nodes = [{"name": "R", "class": "ScalarParameter", "params": {"ParameterName": "R"}}]
        instances = [{"name": "MI_X", "path": "/Game/Instances/", "parameters": {"R": 0.5}}]
        commands = _build_batch_commands("M_Test", "/Game/Materials/", nodes, [], instances=instances)

        create_inst = [c for c in commands if c["command"] == "material.create_instance"][0]
        assert create_inst["params"]["asset_path"] == "/Game/Instances"

    def test_no_instances_unchanged(self):
        """Without instances parameter, behavior is unchanged."""
        nodes = [{"name": "A", "class": "Constant"}]
        connections = [{"from": "A.0", "to": "Material.BaseColor"}]
        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections)

        cmd_types = [c["command"] for c in commands]
        assert "material.create_instance" not in cmd_types
        assert "core.save_asset" not in cmd_types
        assert "material.set_parameters" not in cmd_types

    def test_instance_no_params_no_set_parameters(self):
        """Instance with empty parameters does not generate set_parameters command."""
        nodes = [{"name": "R", "class": "ScalarParameter", "params": {"ParameterName": "R"}}]
        instances = [{"name": "MI_Empty", "parameters": {}}]
        commands = _build_batch_commands("M_Test", "/Game/", nodes, [], instances=instances)

        cmd_types = [c["command"] for c in commands]
        assert "material.create_instance" in cmd_types
        assert "material.set_parameters" not in cmd_types


class TestTimeoutScaling:
    def test_small_batch_uses_default(self):
        """Batch of 10 commands should use 60s timeout (max(60, 10*2) = 60)."""
        nodes = [{"class": "Constant", "name": f"N{i}"} for i in range(10)]
        commands = _build_batch_commands("M_Test", "/Game/", nodes, [])
        expected_timeout = max(60, len(commands) * 2)
        assert expected_timeout == 60

    def test_large_batch_scales_timeout(self):
        """Batch of 50+ commands should scale timeout."""
        nodes = [{"class": "Constant", "name": f"N{i}", "params": {"R": 1.0}} for i in range(40)]
        connections = [{"from": f"N{i}.Out", "to": "Material.BaseColor"} for i in range(1)]
        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections)
        expected_timeout = max(60, len(commands) * 2)
        # 1 create + 40 add_node + 40 set_property + 1 connect = 82 commands
        # timeout = max(60, 82*2) = 164
        assert expected_timeout > 60


class TestCleanupOnFailure:
    """Tests for cleanup-on-failure behavior in composite tool."""

    def test_cleanup_deletes_partial_on_batch_failure(self):
        """When batch fails after step 0 succeeded, partial asset should be deleted."""
        mock_conn = MagicMock()

        # Simulate: step 0 succeeds (create_material), step 1 fails
        mock_conn.send_command.side_effect = [
            # Call 1: batch — step 0 succeeds, step 1 fails
            {
                "success": True,
                "data": {
                    "results": [
                        {"index": 0, "success": True, "data": {"asset_path": "/Game/M_Test"}, "timing_ms": 1},
                        {"index": 1, "success": False, "error_message": "Pin not found", "command": "material.add_node", "timing_ms": 0},
                    ],
                    "count": 2,
                    "total_timing_ms": 1,
                },
            },
            # Call 2: material.delete_material cleanup
            {"success": True, "data": {}},
        ]

        nodes = [{"class": "Constant", "name": "A"}]
        connections = [{"from": "A.0", "to": "Material.BaseColor"}]
        tool = _extract_tools(mock_conn)["create_material_graph"]
        result = json.loads(tool(name="M_Test", path="/Game/", nodes=nodes, connections=connections))

        assert result["success"] is False
        delete_calls = [
            c for c in mock_conn.send_command.call_args_list
            if c.args[0] == "material.delete_material"
        ]
        assert len(delete_calls) == 1
        assert delete_calls[0].args[1]["asset_path"] == "/Game/M_Test"


class TestAutoLayoutWarning:
    """Tests for auto_layout failure returning success with warning."""

    def test_auto_layout_failure_returns_success_with_warning(self):
        """If auto_layout fails after successful batch, response should still be success with warning."""
        mock_conn = MagicMock()

        # The batch's last step (auto_layout) fails; every earlier step succeeded.
        mock_conn.send_command.side_effect = [
            {
                "success": True,
                "data": {
                    "results": [
                        {"index": 0, "success": True, "command": "material.create_material",
                         "data": {"asset_path": "/Game/M_Test"}, "timing_ms": 1},
                        {"index": 1, "success": True, "command": "material.add_node",
                         "data": {"node_id": "Expr_0"}, "timing_ms": 1},
                        {"index": 2, "success": True, "command": "material.connect", "timing_ms": 1},
                        {"index": 3, "success": False, "command": "material.auto_layout",
                         "error_message": "graph too complex", "timing_ms": 0},
                    ],
                    "count": 4,
                    "total_timing_ms": 2,
                },
            },
            # Verification readback
            {"data": {"node_count": 1, "blend_mode": None, "shading_model": None}},
            {"data": {"nodes": [{"expression_class": "MaterialExpressionConstant"}]}},
            {"data": {"connections": []}},
        ]

        nodes = [{"class": "Constant", "name": "A"}]
        connections = [{"from": "A.0", "to": "Material.BaseColor"}]
        tool = _extract_tools(mock_conn)["create_material_graph"]
        result = json.loads(tool(name="M_Test", path="/Game/", nodes=nodes, connections=connections))

        assert result["success"] is True
        assert "warnings" in result
        assert any(w["step"] == "auto_layout" for w in result["warnings"])

    def test_native_step_warnings_kept_beside_auto_layout_warning(self):
        """Native batch step warnings and the composite's own warnings are both reported."""
        mock_conn = MagicMock()
        mock_conn.send_command.side_effect = [
            {
                "success": True,
                "data": {
                    "results": [
                        {"index": 0, "success": True, "command": "material.create_material",
                         "data": {"asset_path": "/Game/M_Test"}},
                        {"index": 1, "success": True, "command": "material.add_node",
                         "data": {"node_id": "Expr_0"}, "warnings": ["Unknown property 'Foo' ignored"]},
                        {"index": 2, "success": True, "command": "material.connect"},
                        {"index": 3, "success": False, "command": "material.auto_layout",
                         "error_message": "auto_layout failed"},
                    ],
                    "total_timing_ms": 2,
                },
            },
            {"data": {"node_count": 1, "blend_mode": None, "shading_model": None}},
            {"data": {"nodes": [{"expression_class": "MaterialExpressionConstant"}]}},
            {"data": {"connections": []}},
        ]

        tool = _extract_tools(mock_conn)["create_material_graph"]
        result = json.loads(tool(
            name="M_Test", path="/Game/",
            nodes=[{"class": "Constant", "name": "A"}],
            connections=[{"from": "A.0", "to": "Material.BaseColor"}],
        ))

        assert result["success"] is True
        steps = [w["step"] for w in result["warnings"]]
        assert "auto_layout" in steps
        assert {
            "step": 1,
            "command": "material.add_node",
            "warnings": ["Unknown property 'Foo' ignored"],
        } in result["warnings"]


class TestErrorPropagation:
    """Tests for error response format from composite tool."""

    def test_error_response_has_required_fields(self):
        """Failed batch should produce response with summary, completed_steps, failed_step."""
        # Build a batch and simulate failure response
        nodes = [{"class": "Constant", "name": "A"}]
        connections = [{"from": "A.Out", "to": "Material.BaseColor"}]
        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections)

        # Simulate failure response from C++
        batch_result = {
            "success": True,
            "data": {
                "results": [
                    {"index": 0, "success": True, "data": {"asset_path": "/Game/M_Test"}, "timing_ms": 1},
                    {"index": 1, "success": False, "error_message": "Class not found", "command": "material.add_node", "timing_ms": 0},
                ],
                "count": 2,
                "total_timing_ms": 1,
            },
        }

        results = batch_result["data"]["results"]
        failed = None
        completed = 0
        for entry in results:
            if entry.get("success"):
                completed += 1
            else:
                failed = entry
                break

        assert failed is not None
        assert failed["index"] == 1
        assert completed == 1
        assert "error_message" in failed


FIXTURE_DIR = os.path.join(os.path.dirname(__file__), "fixtures")


class TestFixtures:
    """Tests using pulsating gradient reference data."""

    def _load_fixture(self, name):
        """Load a JSON fixture file."""
        path = os.path.join(FIXTURE_DIR, name)
        with open(path) as f:
            return json.load(f)

    def test_composite_to_batch_translation(self):
        """Composite request should translate to expected batch commands."""
        # Load composite request fixture
        request = self._load_fixture("pulsating_gradient_composite_request.json")

        # Generate batch commands
        commands = _build_batch_commands(
            request["name"],
            request["path"],
            request["nodes"],
            request["connections"]
        )

        # Load expected batch request
        expected = self._load_fixture("pulsating_gradient_batch_request.json")

        # Verify command count matches
        assert len(commands) == len(expected["commands"])
        assert len(commands) == 25
        assert commands[-1]["command"] == "material.auto_layout"

        # Verify command types in order
        assert commands[0]["command"] == "material.create_material"
        add_node_count = sum(1 for c in commands if c["command"] == "material.add_node")
        set_prop_count = sum(1 for c in commands if c["command"] == "material.set_node_property")
        connect_count = sum(1 for c in commands if c["command"] == "material.connect")

        assert add_node_count == 9  # 9 nodes
        assert set_prop_count == 4  # Red.Constant, Blue.Constant, GlowStrength.ParameterName, GlowStrength.DefaultValue
        assert connect_count == 10  # 10 connections

    def test_success_response_has_required_fields(self):
        """Success response fixture should have all required fields."""
        response = self._load_fixture("pulsating_gradient_success_response.json")

        # Verify top-level fields
        assert response["success"] is True
        assert response["asset_path"] == "/Game/Materials/M_PulsatingGradient"
        assert response["total_steps"] == 24
        assert response["node_count"] == 9
        assert response["connection_count"] == 10
        assert response["properties_set"] == 4
        assert "total_timing_ms" in response

        # Verify steps_summary
        summary = response["steps_summary"]
        assert summary["create"] == 1
        assert summary["add_node"] == 9
        assert summary["set_node_property"] == 4
        assert summary["connect"] == 10
        assert summary["auto_layout"] == 1

    def test_error_response_has_required_fields(self):
        """Error response fixture should have summary, failed_step, completed_steps."""
        response = self._load_fixture("pulsating_gradient_error_response.json")

        # Verify top-level fields
        assert response["success"] is False
        assert "summary" in response
        assert "Step 15 of 24 failed" in response["summary"]
        assert response["asset_path"] == "/Game/Materials/M_PulsatingGradient"
        assert response["completed_steps"] == 15
        assert response["total_steps"] == 24

        # Verify failed_step
        failed = response["failed_step"]
        assert failed["index"] == 15
        assert failed["command"] == "material.connect"
        assert "error" in failed

        # Verify recovery_action
        recovery = response["recovery_action"]
        assert recovery["action"] == "deleted_partial"
        assert recovery["path"] == "/Game/Materials/M_PulsatingGradient"


class TestMaterialProperties:
    """Tests for material_properties parameter in create_material_graph."""

    def test_validate_spec_accepts_valid_dict(self):
        """_validate_spec accepts a valid material_properties dict."""
        nodes = [{"name": "A", "class": "Constant"}]
        # Should not raise
        _validate_spec("M_Test", "/Game/", nodes, [], material_properties={"BlendMode": "BLEND_Translucent"})

    def test_validate_spec_accepts_none(self):
        """_validate_spec accepts None for material_properties."""
        nodes = [{"name": "A", "class": "Constant"}]
        # Should not raise
        _validate_spec("M_Test", "/Game/", nodes, [], material_properties=None)

    def test_validate_spec_rejects_non_dict(self):
        """_validate_spec rejects non-dict material_properties."""
        nodes = [{"name": "A", "class": "Constant"}]
        with pytest.raises(ValueError, match="material_properties must be a dict"):
            _validate_spec("M_Test", "/Game/", nodes, [], material_properties="BlendMode")

        with pytest.raises(ValueError, match="material_properties must be a dict"):
            _validate_spec("M_Test", "/Game/", nodes, [], material_properties=["BlendMode"])

    def test_build_commands_inserts_properties_after_create_before_nodes(self):
        """material_properties commands appear after create but before add_node."""
        nodes = [{"name": "Color", "class": "Constant3Vector"}]
        connections = [{"from": "Color.RGB", "to": "Material.BaseColor"}]
        mat_props = {"BlendMode": "BLEND_Translucent", "ShadingModel": "MSM_Unlit"}

        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections, material_properties=mat_props)

        # Step 0: create_material
        assert commands[0]["command"] == "material.create_material"

        # Steps 1-2: set_material_property (order matches dict insertion order)
        assert commands[1]["command"] == "material.set_material_property"
        assert commands[1]["params"]["property_name"] == "BlendMode"
        assert commands[1]["params"]["value"] == "BLEND_Translucent"
        assert commands[1]["params"]["asset_path"] == "$steps[0].data.asset_path"

        assert commands[2]["command"] == "material.set_material_property"
        assert commands[2]["params"]["property_name"] == "ShadingModel"
        assert commands[2]["params"]["value"] == "MSM_Unlit"

        # Step 3: add_node (offset by 2 property commands)
        assert commands[3]["command"] == "material.add_node"

        # Step 4: connect (references step 3 for node_id)
        assert commands[4]["command"] == "material.connect"
        assert commands[4]["params"]["source_node"] == "$steps[3].data.node_id"

    def test_node_step_refs_offset_with_properties(self):
        """Node $steps[N] references are correctly offset when material_properties are present."""
        nodes = [
            {"name": "A", "class": "Constant"},
            {"name": "B", "class": "Multiply"},
        ]
        connections = [{"from": "A.0", "to": "B.A"}]
        mat_props = {"BlendMode": "BLEND_Translucent"}

        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections, material_properties=mat_props)

        # Step 0: create_material
        # Step 1: set_material_property (1 property)
        # Step 2: add_node A
        # Step 3: add_node B
        # Step 4: connect A->B
        assert commands[0]["command"] == "material.create_material"
        assert commands[1]["command"] == "material.set_material_property"
        assert commands[2]["command"] == "material.add_node"
        assert commands[3]["command"] == "material.add_node"
        assert commands[4]["command"] == "material.connect"

        # Connect should reference step 2 (A) and step 3 (B)
        assert commands[4]["params"]["source_node"] == "$steps[2].data.node_id"
        assert commands[4]["params"]["target_node"] == "$steps[3].data.node_id"

    def test_no_properties_unchanged_behavior(self):
        """Without material_properties, behavior is unchanged (nodes start at step 1)."""
        nodes = [{"name": "A", "class": "Constant"}]
        connections = [{"from": "A.0", "to": "Material.BaseColor"}]

        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections)

        assert commands[0]["command"] == "material.create_material"
        assert commands[1]["command"] == "material.add_node"
        assert commands[2]["command"] == "material.connect"
        assert commands[2]["params"]["source_node"] == "$steps[1].data.node_id"

    def test_properties_with_node_params_correct_refs(self):
        """set_node_property commands reference correct node steps when properties are present."""
        nodes = [
            {"name": "Tex", "class": "TextureSample", "params": {"Texture": "/Game/T_Base"}},
        ]
        connections = []
        mat_props = {"BlendMode": "BLEND_Masked"}

        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections, material_properties=mat_props)

        # Step 0: create_material
        # Step 1: set_material_property
        # Step 2: add_node (Tex)
        # Step 3: set_node_property (Tex.Texture)
        assert commands[0]["command"] == "material.create_material"
        assert commands[1]["command"] == "material.set_material_property"
        assert commands[2]["command"] == "material.add_node"
        assert commands[3]["command"] == "material.set_node_property"
        assert commands[3]["params"]["node_id"] == "$steps[2].data.node_id"
        assert commands[3]["params"]["property_name"] == "Texture"


class TestInstanceValidation:
    """Test _validate_instance_spec() function."""

    def test_valid_spec(self):
        """Valid instance spec passes validation."""
        _validate_instance_spec(
            name="MI_Test",
            path="/Game/Materials/",
            parent="/Game/Materials/M_Parent",
            parameters=[
                {"name": "Roughness", "type": "scalar", "value": 0.5},
            ],
        )

    def test_missing_name(self):
        """Validation fails when name is missing."""
        with pytest.raises(ValueError, match="Missing required field: name"):
            _validate_instance_spec("", "/Game/", "/Game/M_Parent", [])

    def test_missing_path(self):
        """Validation fails when path is missing."""
        with pytest.raises(ValueError, match="Missing required field: path"):
            _validate_instance_spec("MI_Test", "", "/Game/M_Parent", [])

    def test_missing_parent(self):
        """Validation fails when parent is missing."""
        with pytest.raises(ValueError, match="Missing required field: parent"):
            _validate_instance_spec("MI_Test", "/Game/", "", [])

    def test_parameters_not_list(self):
        """Validation fails when parameters is not a list."""
        with pytest.raises(ValueError, match="parameters must be a list"):
            _validate_instance_spec("MI_Test", "/Game/", "/Game/M_Parent", "bad")

    def test_parameter_missing_name(self):
        """Validation fails when parameter missing name."""
        with pytest.raises(ValueError, match="missing 'name'"):
            _validate_instance_spec(
                "MI_Test",
                "/Game/",
                "/Game/M_Parent",
                [{"type": "scalar", "value": 0.5}],
            )

    def test_parameter_missing_type(self):
        """Validation fails when parameter missing type."""
        with pytest.raises(ValueError, match="missing 'type'"):
            _validate_instance_spec(
                "MI_Test",
                "/Game/",
                "/Game/M_Parent",
                [{"name": "Roughness", "value": 0.5}],
            )

    def test_parameter_invalid_type(self):
        """Validation fails when parameter has invalid type."""
        with pytest.raises(ValueError, match="Invalid parameter type"):
            _validate_instance_spec(
                "MI_Test",
                "/Game/",
                "/Game/M_Parent",
                [{"name": "Roughness", "type": "integer", "value": 1}],
            )

    def test_parameter_missing_value(self):
        """Validation fails when parameter missing value."""
        with pytest.raises(ValueError, match="missing 'value'"):
            _validate_instance_spec(
                "MI_Test",
                "/Game/",
                "/Game/M_Parent",
                [{"name": "Roughness", "type": "scalar"}],
            )

    def test_duplicate_parameter_names(self):
        """Validation fails on duplicate parameter names."""
        with pytest.raises(ValueError, match="Duplicate parameter name"):
            _validate_instance_spec(
                "MI_Test",
                "/Game/",
                "/Game/M_Parent",
                [
                    {"name": "Roughness", "type": "scalar", "value": 0.5},
                    {"name": "Roughness", "type": "scalar", "value": 0.8},
                ],
            )

    def test_duplicate_parameter_names_case_insensitive(self):
        """FName equality makes case-only duplicates the same parameter."""
        with pytest.raises(ValueError, match="Duplicate parameter name"):
            _validate_instance_spec(
                "MI_Test",
                "/Game/",
                "/Game/M_Parent",
                [
                    {"name": "Roughness", "type": "scalar", "value": 0.5},
                    {"name": "roughness", "type": "scalar", "value": 0.8},
                ],
            )

    def test_empty_parameters_allowed(self):
        """Empty parameters list is valid (instance with no overrides)."""
        _validate_instance_spec("MI_Test", "/Game/", "/Game/M_Parent", [])


class TestInstanceBatchCommands:
    """Test _build_instance_batch_commands() function."""

    def test_basic_instance_with_params(self):
        """Instance with scalar and vector parameters generates correct commands."""
        commands = _build_instance_batch_commands(
            name="MI_Test",
            path="/Game/Materials/",
            parent="/Game/Materials/M_Parent",
            parameters=[
                {"name": "Roughness", "type": "scalar", "value": 0.5},
                {"name": "Color", "type": "vector", "value": {"R": 1, "G": 0, "B": 0, "A": 1}},
            ],
        )

        assert commands[0]["command"] == "material.create_instance"
        assert commands[0]["params"]["name"] == "MI_Test"
        assert commands[0]["params"]["asset_path"] == "/Game/Materials"
        assert commands[0]["params"]["parent_material"] == "/Game/Materials/M_Parent"

        assert commands[1]["command"] == "material.set_parameters"
        assert commands[1]["params"]["asset_path"] == "$steps[0].data.asset_path"
        params_list = commands[1]["params"]["parameters"]
        assert len(params_list) == 2
        assert params_list[0]["parameter_name"] == "Roughness"
        assert params_list[0]["parameter_type"] == "scalar"
        assert params_list[0]["value"] == 0.5
        assert params_list[1]["parameter_name"] == "Color"
        assert params_list[1]["parameter_type"] == "vector"

    def test_no_parameters(self):
        """Instance with no parameters generates only create command."""
        commands = _build_instance_batch_commands(
            name="MI_Empty",
            path="/Game/",
            parent="/Game/M_Parent",
            parameters=[],
        )

        assert len(commands) == 1
        assert commands[0]["command"] == "material.create_instance"

    def test_parent_ref_override(self):
        """parent_ref parameter overrides parent for batch merging."""
        commands = _build_instance_batch_commands(
            name="MI_Test",
            path="/Game/",
            parent="ignored_when_ref_provided",
            parameters=[{"name": "R", "type": "scalar", "value": 0.5}],
            parent_ref="$steps[0].data.asset_path",
        )

        assert commands[0]["params"]["parent_material"] == "$steps[0].data.asset_path"

    def test_step_offset(self):
        """step_offset adjusts $steps references for batch merging."""
        commands = _build_instance_batch_commands(
            name="MI_Test",
            path="/Game/",
            parent="/Game/M_Parent",
            parameters=[{"name": "R", "type": "scalar", "value": 0.5}],
            step_offset=10,
        )

        assert commands[1]["params"]["asset_path"] == "$steps[10].data.asset_path"

    def test_trailing_slash_normalized(self):
        """Trailing slash on path is stripped."""
        commands = _build_instance_batch_commands(
            name="MI_Test",
            path="/Game/Materials/",
            parent="/Game/M_Parent",
            parameters=[],
        )

        assert commands[0]["params"]["asset_path"] == "/Game/Materials"


class TestCreateMaterialInstanceTool:
    """Tests for create_material_instance composite tool."""

    def test_success_response(self):
        """Successful creation returns asset_path and parameter_count."""
        mock_conn = MagicMock()
        mock_conn.send_command.side_effect = [
            {
                "success": True,
                "data": {
                    "results": [
                        {
                            "index": 0,
                            "success": True,
                            "data": {
                                "asset_path": "/Game/Materials/MI_Test",
                                "name": "MI_Test",
                                "parent_material": "/Game/Materials/M_Parent",
                            },
                            "timing_ms": 5,
                        },
                        {
                            "index": 1,
                            "success": True,
                            "data": {
                                "success_count": 2,
                                "total_count": 2,
                            },
                            "timing_ms": 3,
                        },
                    ],
                    "total_timing_ms": 8,
                },
            },
            {
                "data": {
                    "name": "MI_Test",
                    "asset_path": "/Game/Materials/MI_Test",
                    "parent_material": "/Game/Materials/M_Parent",
                    "overrides": {
                        "scalar": [{"name": "Roughness", "value": 0.5}],
                        "vector": [{"name": "Color", "value": [1, 0, 0, 1]}],
                        "texture": [],
                    },
                },
            },
            {
                "data": {
                    "asset_path": "/Game/Materials/MI_Test",
                    "parameters": {
                        "scalar": [{"name": "Roughness", "is_overridden": True}],
                        "vector": [{"name": "Color", "is_overridden": True}],
                        "texture": [],
                    },
                },
            },
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_instance"](
            name="MI_Test",
            path="/Game/Materials/",
            parent="/Game/Materials/M_Parent",
            parameters=[
                {"name": "Roughness", "type": "scalar", "value": 0.5},
                {"name": "Color", "type": "vector", "value": {"R": 1, "G": 0, "B": 0, "A": 1}},
            ],
        ))

        assert result["success"] is True
        assert result["asset_path"] == "/Game/Materials/MI_Test"
        assert result["parameter_count"] == 2
        assert result["parent_material"] == "/Game/Materials/M_Parent"
        assert result["verification"]["verified"] is True

    def test_validation_error(self):
        """Invalid spec returns error without calling batch."""
        mock_conn = MagicMock()
        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_instance"](
            name="",
            path="/Game/",
            parent="/Game/M_Parent",
            parameters=[],
        ))

        assert result["success"] is False
        assert result["_error"]
        assert "Invalid spec" in result["_message"]
        mock_conn.send_command.assert_not_called()

    def test_batch_failure_cleanup(self):
        """Failure after create triggers cleanup via delete_instance."""
        mock_conn = MagicMock()
        mock_conn.send_command.side_effect = [
            {
                "success": True,
                "data": {
                    "results": [
                        {
                            "index": 0,
                            "success": True,
                            "data": {"asset_path": "/Game/MI_Test"},
                            "timing_ms": 1,
                        },
                        {
                            "index": 1,
                            "success": False,
                            "error_message": "Bad parameter",
                            "command": "material.set_parameters",
                            "timing_ms": 0,
                        },
                    ],
                    "total_timing_ms": 1,
                },
            },
            {"success": True, "data": {}},
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_instance"](
            name="MI_Test",
            path="/Game/",
            parent="/Game/M_Parent",
            parameters=[{"name": "Bad", "type": "scalar", "value": 0.5}],
        ))

        assert result["success"] is False
        assert result["completed_steps"] == 1
        assert result["failed_step"]["index"] == 1

        delete_calls = [
            c for c in mock_conn.send_command.call_args_list
            if c.args[0] == "material.delete_instance"
        ]
        assert len(delete_calls) == 1

    def test_no_params_success(self):
        """Instance with no parameters creates successfully."""
        mock_conn = MagicMock()
        mock_conn.send_command.side_effect = [
            {
                "success": True,
                "data": {
                    "results": [
                        {
                            "index": 0,
                            "success": True,
                            "data": {"asset_path": "/Game/MI_Empty"},
                            "timing_ms": 3,
                        },
                    ],
                    "total_timing_ms": 3,
                },
            },
            {
                "data": {
                    "name": "MI_Empty",
                    "asset_path": "/Game/MI_Empty",
                    "parent_material": "/Game/M_Parent",
                    "overrides": {"scalar": [], "vector": [], "texture": []},
                },
            },
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_instance"](
            name="MI_Empty",
            path="/Game/",
            parent="/Game/M_Parent",
            parameters=[],
        ))

        assert result["success"] is True
        assert result["parameter_count"] == 0

    def test_success_surfaces_native_step_warnings(self):
        """A batch step's native warnings reach the instance result, keyed by step."""
        mock_conn = MagicMock()
        mock_conn.send_command.side_effect = [
            {
                "success": True,
                "data": {
                    "results": [
                        {"index": 0, "success": True, "command": "material.create_instance",
                         "data": {"asset_path": "/Game/MI_Empty"},
                         "warnings": ["Parent has no parameter 'Roughness'"]},
                    ],
                    "total_timing_ms": 3,
                },
            },
            {
                "data": {
                    "name": "MI_Empty",
                    "asset_path": "/Game/MI_Empty",
                    "parent_material": "/Game/M_Parent",
                    "overrides": {"scalar": [], "vector": [], "texture": []},
                },
            },
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_instance"](
            name="MI_Empty", path="/Game/", parent="/Game/M_Parent", parameters=[],
        ))

        assert result["success"] is True
        assert result["warnings"] == [{
            "step": 0,
            "command": "material.create_instance",
            "warnings": ["Parent has no parameter 'Roughness'"],
        }]

    def test_batch_top_level_failure(self):
        """Top-level batch failure returns an error response."""
        mock_conn = MagicMock()
        mock_conn.send_command.side_effect = [
            {"success": False, "error": "Batch command rejected"},
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_instance"](
            name="MI_Fail",
            path="/Game/",
            parent="/Game/M_Parent",
            parameters=[],
        ))

        assert result["success"] is False
        assert result["_error"]
        assert "Batch command rejected" in result["_message"]

    def test_material_instance_parent_success(self):
        """create_material_instance forwards a MaterialInstanceConstant parent path and verifies own overrides."""
        mock_conn = MagicMock()
        mock_conn.send_command.side_effect = [
            {
                "success": True,
                "data": {
                    "results": [
                        {
                            "index": 0,
                            "success": True,
                            "data": {
                                "asset_path": "/Game/UI/Materials/MI_Child",
                                "name": "MI_Child",
                                "parent_material": "/Game/UI/Materials/MI_Example",
                            },
                            "timing_ms": 4,
                        },
                        {
                            "index": 1,
                            "success": True,
                            "data": {"success_count": 1, "total_count": 1},
                            "timing_ms": 2,
                        },
                    ],
                    "total_timing_ms": 6,
                },
            },
            {
                "data": {
                    "name": "MI_Child",
                    "asset_path": "/Game/UI/Materials/MI_Child",
                    "parent_material": "/Game/UI/Materials/MI_Example.MI_Example",
                    "overrides": {
                        "scalar": [{"name": "Roughness", "value": 0.25}],
                        "vector": [],
                        "texture": [],
                    },
                },
            },
            {
                "data": {
                    "asset_path": "/Game/UI/Materials/MI_Child",
                    "parameters": {
                        "scalar": [{"name": "Roughness", "is_overridden": True}],
                        "vector": [],
                        "texture": [],
                    },
                },
            },
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_instance"](
            name="MI_Child",
            path="/Game/UI/Materials/",
            parent="/Game/UI/Materials/MI_Example",
            parameters=[{"name": "Roughness", "type": "scalar", "value": 0.25}],
        ))

        assert result["success"] is True
        assert result["parent_material"] == "/Game/UI/Materials/MI_Example"
        assert result["verification"]["verified"] is True
        batch_commands = mock_conn.send_command.call_args_list[0].args[1]["commands"]
        assert batch_commands[0]["command"] == "material.create_instance"
        assert batch_commands[0]["params"]["parent_material"] == "/Game/UI/Materials/MI_Example"
        assert "umaterialinstanceconstant" in wiki.page_body("spec-material_instance_compose").lower()

    def test_unknown_parameter_all_failed_surfaces_diagnostic_and_cleans_up(self):
        """A failed set_parameters step surfaces its entry diagnostic and deletes the instance."""
        error_text = (
            "Parameter 'NoSuchParam' not found in parent material. "
            "Available: ['Alpha', 'Roughness']"
        )
        mock_conn = MagicMock()
        mock_conn.send_command.side_effect = [
            {
                "success": True,
                "data": {
                    "results": [
                        {
                            "index": 0,
                            "success": True,
                            "command": "material.create_instance",
                            "data": {"asset_path": "/Game/MI_Bad"},
                        },
                        {
                            "index": 1,
                            "success": False,
                            "command": "material.set_parameters",
                            "error_code": "PARAMETER_NOT_FOUND",
                            "error_message": "No parameters were set (1 failed)",
                            "details": {
                                "success_count": 0,
                                "total_count": 1,
                                "errors": [f"PARAMETER_NOT_FOUND: {error_text}"],
                            },
                        },
                    ],
                    "total_timing_ms": 2,
                },
            },
            {"success": True, "data": {}},
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_instance"](
            name="MI_Bad",
            path="/Game/",
            parent="/Game/M_Parent",
            parameters=[{"name": "NoSuchParam", "type": "scalar", "value": 1.0}],
        ))

        assert result["success"] is False
        assert result["_error"] == "PARAMETER_NOT_FOUND"
        assert error_text in result["_message"]
        assert error_text in result["failed_step"]["error"]
        assert result["recovery_action"]["action"] == "deleted_partial"
        delete_calls = [
            c for c in mock_conn.send_command.call_args_list
            if c.args[0] == "material.delete_instance"
        ]
        assert len(delete_calls) == 1

    def test_partial_set_parameters_errors_fail_and_clean_up(self):
        """Partial set_parameters errors must not let the composite report success."""
        error_text = (
            "Parameter 'NoSuchParam' not found in parent material. "
            "Available: ['Alpha', 'Roughness']"
        )
        mock_conn = MagicMock()
        mock_conn.send_command.side_effect = [
            {
                "success": True,
                "data": {
                    "results": [
                        {
                            "index": 0,
                            "success": True,
                            "command": "material.create_instance",
                            "data": {"asset_path": "/Game/MI_Partial"},
                        },
                        {
                            "index": 1,
                            "success": True,
                            "command": "material.set_parameters",
                            "data": {
                                "success_count": 1,
                                "total_count": 2,
                                "errors": [f"PARAMETER_NOT_FOUND: {error_text}"],
                            },
                        },
                    ],
                    "total_timing_ms": 2,
                },
            },
            {"success": True, "data": {}},
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_instance"](
            name="MI_Partial",
            path="/Game/",
            parent="/Game/M_Parent",
            parameters=[
                {"name": "Alpha", "type": "scalar", "value": 0.5},
                {"name": "NoSuchParam", "type": "scalar", "value": 1.0},
            ],
        ))

        assert result["success"] is False
        assert result["_error"] == "PARAMETER_NOT_FOUND"
        assert error_text in result["_message"]
        assert result["recovery_action"]["action"] == "deleted_partial"
        delete_calls = [
            c for c in mock_conn.send_command.call_args_list
            if c.args[0] == "material.delete_instance"
        ]
        assert len(delete_calls) == 1

    def test_verification_rejects_override_not_resolved_on_parent(self):
        """A stored override for an unknown parent parameter must not verify true."""
        mock_conn = MagicMock()
        mock_conn.send_command.side_effect = [
            {
                "success": True,
                "data": {
                    "results": [
                        {
                            "index": 0,
                            "success": True,
                            "command": "material.create_instance",
                            "data": {"asset_path": "/Game/MI_Bogus"},
                        },
                        {
                            "index": 1,
                            "success": True,
                            "command": "material.set_parameters",
                            "data": {"success_count": 1, "total_count": 1},
                        },
                    ],
                    "total_timing_ms": 2,
                },
            },
            {
                "data": {
                    "name": "MI_Bogus",
                    "asset_path": "/Game/MI_Bogus",
                    "parent_material": "/Game/M_Parent",
                    "overrides": {
                        "scalar": [{"name": "NoSuchParam", "value": 1.0}],
                        "vector": [],
                        "texture": [],
                    },
                },
            },
            {
                "data": {
                    "asset_path": "/Game/MI_Bogus",
                    "parameters": {
                        "scalar": [
                            {"name": "Alpha", "is_overridden": False},
                            {"name": "Roughness", "is_overridden": False},
                        ],
                        "vector": [],
                        "texture": [],
                        "static_switch": [],
                    },
                },
            },
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_instance"](
            name="MI_Bogus",
            path="/Game/",
            parent="/Game/M_Parent",
            parameters=[{"name": "NoSuchParam", "type": "scalar", "value": 1.0}],
        ))

        assert result["success"] is True
        assert result["verification"]["verified"] is False
        assert {"name": "NoSuchParam", "type": "scalar"} in result["verification"]["unresolved"]
        assert "NoSuchParam" in result["warning"]

    def test_verification_matches_parameter_names_case_insensitively(self):
        """FName equality means 'roughness' resolves the authored 'Roughness' parameter."""
        mock_conn = MagicMock()
        mock_conn.send_command.side_effect = [
            {
                "success": True,
                "data": {
                    "results": [
                        {
                            "index": 0,
                            "success": True,
                            "command": "material.create_instance",
                            "data": {"asset_path": "/Game/MI_Case"},
                        },
                        {
                            "index": 1,
                            "success": True,
                            "command": "material.set_parameters",
                            "data": {"success_count": 1, "total_count": 1},
                        },
                    ],
                    "total_timing_ms": 2,
                },
            },
            {
                "data": {
                    "name": "MI_Case",
                    "asset_path": "/Game/MI_Case",
                    "parent_material": "/Game/M_Parent",
                    "overrides": {
                        "scalar": [{"name": "roughness", "value": 0.5}],
                        "vector": [],
                        "texture": [],
                    },
                },
            },
            {
                "data": {
                    "asset_path": "/Game/MI_Case",
                    "parameters": {
                        "scalar": [{"name": "Roughness", "is_overridden": True}],
                        "vector": [],
                        "texture": [],
                    },
                },
            },
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_instance"](
            name="MI_Case",
            path="/Game/",
            parent="/Game/M_Parent",
            parameters=[{"name": "roughness", "type": "scalar", "value": 0.5}],
        ))

        assert result["success"] is True
        assert result["verification"]["verified"] is True
        assert "warning" not in result


class TestCreateMaterialGraphWithInstances:
    """Tests for create_material_graph with instances parameter."""


    def _make_batch_success(self, num_steps, instance_paths=None):
        """Build a mock batch success response."""
        results = []
        for i in range(num_steps):
            data = {"timing_ms": 1}
            if i == 0:
                data["data"] = {"asset_path": "/Game/M_Test"}
            elif instance_paths:
                for inst_path in instance_paths:
                    if len(results) == inst_path[0]:
                        data["data"] = {"asset_path": inst_path[1]}
                        break
                else:
                    data["data"] = {"node_id": f"Expr_{i}"}
            else:
                data["data"] = {"node_id": f"Expr_{i}"}
            data["index"] = i
            data["success"] = True
            results.append(data)
        return {
            "success": True,
            "data": {"results": results, "total_timing_ms": num_steps},
        }

    def test_success_includes_instances_in_response(self):
        """Success response includes instances array with paths."""
        mock_conn = MagicMock()

        nodes = [
            {"name": "R", "class": "ScalarParameter", "params": {"ParameterName": "Roughness"}},
        ]
        connections = []
        instances = [{"name": "MI_A", "parameters": {"Roughness": 0.3}}]

        commands = _build_batch_commands("M_Test", "/Game/", nodes, connections, instances=instances)
        num_steps = len(commands)
        inst_idx = next(i for i, c in enumerate(commands) if c["command"] == "material.create_instance")

        batch_results = []
        for i in range(num_steps):
            entry = {"index": i, "success": True, "timing_ms": 1}
            if i == 0:
                entry["data"] = {"asset_path": "/Game/M_Test"}
            elif i == inst_idx:
                entry["data"] = {"asset_path": "/Game/MI_A"}
            else:
                entry["data"] = {"node_id": f"Expr_{i}"}
            batch_results.append(entry)

        mock_conn.send_command.side_effect = [
            {"success": True, "data": {"results": batch_results, "total_timing_ms": 10}},
            {"data": {"success": True}},
            {"data": {"node_count": 2, "blend_mode": None, "shading_model": None}},
            {"data": {"nodes": [{"expression_class": "MaterialExpressionScalarParameter"}]}},
            {"data": {"connections": []}},
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_graph"](
            name="M_Test",
            path="/Game/",
            nodes=nodes,
            connections=connections,
            instances=instances,
        ))

        assert result["success"] is True
        assert result["asset_path"] == "/Game/M_Test"
        assert "instances" in result
        assert len(result["instances"]) == 1
        assert result["instances"][0]["name"] == "MI_A"
        assert result["instances"][0]["asset_path"] == "/Game/MI_A"

    def test_instance_failure_cleans_up_all(self):
        """When instance creation fails, material and prior instances are cleaned up."""
        mock_conn = MagicMock()

        nodes = [
            {"name": "R", "class": "ScalarParameter", "params": {"ParameterName": "Roughness"}},
        ]
        instances = [
            {"name": "MI_A", "parameters": {"Roughness": 0.3}},
            {"name": "MI_B", "parameters": {"Roughness": 0.8}},
        ]

        commands = _build_batch_commands("M_Test", "/Game/", nodes, [], instances=instances)
        inst_indices = [i for i, c in enumerate(commands) if c["command"] == "material.create_instance"]
        assert len(inst_indices) == 2

        batch_results = []
        for i in range(len(commands)):
            entry = {"index": i, "success": True, "timing_ms": 1}
            if i == 0:
                entry["data"] = {"asset_path": "/Game/M_Test"}
            elif i == inst_indices[0]:
                entry["data"] = {"asset_path": "/Game/MI_A"}
            elif i == inst_indices[1]:
                entry["data"] = {"asset_path": "/Game/MI_B"}
            else:
                entry["data"] = {"node_id": f"Expr_{i}"}
            batch_results.append(entry)

        last_set_params_idx = max(i for i, c in enumerate(commands) if c["command"] == "material.set_parameters")
        batch_results[last_set_params_idx]["success"] = False
        batch_results[last_set_params_idx]["error_message"] = "Parameter not found"
        batch_results[last_set_params_idx]["command"] = "material.set_parameters"
        batch_results = batch_results[:last_set_params_idx + 1]

        mock_conn.send_command.side_effect = [
            {"success": True, "data": {"results": batch_results, "total_timing_ms": 10}},
            {"success": True, "data": {}},
            {"success": True, "data": {}},
            {"success": True, "data": {}},
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_graph"](
            name="M_Test",
            path="/Game/",
            nodes=nodes,
            connections=[],
            instances=instances,
        ))

        assert result["success"] is False
        assert "recovery_action" in result

    def test_instance_set_parameters_errors_fail_and_clean_up(self):
        """Native set_parameters errors in an instance step fail the composite and clean up."""
        error_text = (
            "Parameter 'Roughness' not found in parent material. "
            "Available: ['Alpha']"
        )
        mock_conn = MagicMock()

        nodes = [
            {"name": "R", "class": "ScalarParameter", "params": {"ParameterName": "Roughness"}},
        ]
        instances = [{"name": "MI_A", "parameters": {"Roughness": 0.3}}]
        commands = _build_batch_commands("M_Test", "/Game/", nodes, [], instances=instances)
        inst_idx = next(
            i for i, command in enumerate(commands) if command["command"] == "material.create_instance"
        )
        set_params_idx = next(
            i for i, command in enumerate(commands) if command["command"] == "material.set_parameters"
        )

        batch_results = []
        for i in range(len(commands)):
            entry = {"index": i, "success": True, "timing_ms": 1}
            if i == 0:
                entry["command"] = commands[i]["command"]
                entry["data"] = {"asset_path": "/Game/M_Test"}
            elif i == inst_idx:
                entry["command"] = commands[i]["command"]
                entry["data"] = {"asset_path": "/Game/MI_A"}
            elif i == set_params_idx:
                entry["command"] = commands[i]["command"]
                entry["data"] = {
                    "success_count": 0,
                    "total_count": 1,
                    "errors": [f"PARAMETER_NOT_FOUND: {error_text}"],
                }
            else:
                entry["command"] = commands[i]["command"]
                entry["data"] = {"node_id": f"Expr_{i}"}
            batch_results.append(entry)

        mock_conn.send_command.side_effect = [
            {"success": True, "data": {"results": batch_results, "total_timing_ms": 10}},
            {"success": True, "data": {}},
            {"success": True, "data": {}},
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_graph"](
            name="M_Test",
            path="/Game/",
            nodes=nodes,
            connections=[],
            instances=instances,
        ))

        assert result["success"] is False
        assert result["_error"] == "PARAMETER_NOT_FOUND"
        assert error_text in result["_message"]
        assert error_text in result["failed_step"]["error"]
        assert result["failed_step"]["command"] == "material.set_parameters"
        assert result["recovery_action"]["action"] == "deleted_partial"
        delete_commands = [
            c.args[0] for c in mock_conn.send_command.call_args_list
            if c.args[0].startswith("material.delete_")
        ]
        assert delete_commands == ["material.delete_instance", "material.delete_material"]

    def test_instance_failure_cleanup_reports_partial_failure(self):
        """Cleanup failure reports explicit partial cleanup failure action."""

        mock_conn = MagicMock()

        nodes = [
            {"name": "R", "class": "ScalarParameter", "params": {"ParameterName": "Roughness"}},
        ]
        instances = [
            {"name": "MI_A", "parameters": {"Roughness": 0.3}},
        ]

        commands = _build_batch_commands("M_Test", "/Game/", nodes, [], instances=instances)
        last_set_params_idx = max(i for i, c in enumerate(commands) if c["command"] == "material.set_parameters")
        inst_idx = next(i for i, c in enumerate(commands) if c["command"] == "material.create_instance")

        batch_results = []
        for i in range(last_set_params_idx + 1):
            entry = {"index": i, "success": True, "timing_ms": 1}
            if i == 0:
                entry["data"] = {"asset_path": "/Game/M_Test"}
            elif i == inst_idx:
                entry["data"] = {"asset_path": "/Game/MI_A"}
            else:
                entry["data"] = {"node_id": f"Expr_{i}"}
            batch_results.append(entry)
        batch_results[last_set_params_idx]["success"] = False
        batch_results[last_set_params_idx]["error_message"] = "Parameter not found"
        batch_results[last_set_params_idx]["command"] = "material.set_parameters"

        mock_conn.send_command.side_effect = [
            {"success": True, "data": {"results": batch_results, "total_timing_ms": 10}},
            RuntimeError("delete instance failed"),
            {"success": True, "data": {}},
        ]

        tools = _extract_tools(mock_conn)
        result = json.loads(tools["create_material_graph"](
            name="M_Test",
            path="/Game/",
            nodes=nodes,
            connections=[],
            instances=instances,
        ))

        assert result["success"] is False
        assert result["recovery_action"]["action"] == "cleanup_failed_partial"
        assert "user_action_required" in result["recovery_action"]

class TestMaterialVerificationIntegration:
    """Integration tests for material verification in the composite response."""

    def test_success_includes_verification(self):
        mock_connection = MagicMock()
        mock_connection.send_command.side_effect = [
            {
                "data": {
                    "results": [
                        {"index": 0, "success": True, "data": {"asset_path": "/Game/M_Test"}},
                        {"index": 1, "success": True, "data": {"node_id": "Expr_0"}},
                    ],
                    "total_timing_ms": 50,
                }
            },
            {"data": {"node_count": 2, "blend_mode": "Opaque", "shading_model": "DefaultLit"}},
            {"data": {"nodes": [
                {"expression_class": "MaterialExpressionConstant"},
                {"expression_class": "MaterialExpressionMaterialOutput"},
            ]}},
            {"data": {"connections": []}},
        ]

        tool = _extract_tools(mock_connection)["create_material_graph"]
        result = json.loads(tool(
            name="M_Test",
            path="/Game/",
            nodes=[{"name": "C", "class": "Constant"}],
            connections=[],
        ))

        assert result["success"] is True
        assert result["verification"]["verified"] is True

    def test_alias_class_verifies_against_canonical_readback(self):
        mock_connection = MagicMock()
        mock_connection.send_command.side_effect = [
            {
                "data": {
                    "results": [
                        {"index": 0, "success": True, "data": {"asset_path": "/Game/M_Test"}},
                        {"index": 1, "success": True, "data": {"node_id": "Expr_0"}},
                    ],
                    "total_timing_ms": 50,
                }
            },
            {"data": {"node_count": 1, "blend_mode": "Opaque", "shading_model": "DefaultLit"}},
            {"data": {"nodes": [
                {"expression_class": "MaterialExpressionLinearInterpolate"},
            ]}},
            {"data": {"connections": []}},
        ]

        tool = _extract_tools(mock_connection)["create_material_graph"]
        result = json.loads(tool(
            name="M_Test",
            path="/Game/",
            nodes=[{"name": "Mix", "class": "Lerp"}],
            connections=[],
        ))

        assert result["success"] is True
        assert result["verification"]["verified"] is True
        assert result["verification"]["checks"]["node_count:LinearInterpolate"]["pass"] is True
        assert "warning" not in result

    def test_readback_failure_degrades_gracefully(self):
        mock_connection = MagicMock()
        mock_connection.send_command.side_effect = [
            {
                "data": {
                    "results": [
                        {"index": 0, "success": True, "data": {"asset_path": "/Game/M_Test"}},
                    ],
                    "total_timing_ms": 5,
                }
            },
            ConnectionError("TCP dropped"),
        ]

        tool = _extract_tools(mock_connection)["create_material_graph"]
        result = json.loads(tool(
            name="M_Test",
            path="/Game/",
            nodes=[],
            connections=[],
        ))

        assert result["success"] is True
        assert result["verification"]["verified"] is None
        assert result["verification"]["error_code"] == "READBACK_FAILED"



# ---------------------------------------------------------------------------
# Compiled compose (issue 371): material_compose / material_instance_compose
# accept compile=True and report compile_status on applied success.
# ---------------------------------------------------------------------------

from cortex_mcp.tcp_client import UECommandError
from cortex_mcp.tools.composites.material import register_material_compose_tools

_MATERIAL_BATCH_RESULTS = [
    {"index": 0, "success": True, "command": "material.create_material",
     "data": {"asset_path": "/Game/M_Test"}},
    {"index": 1, "success": True, "command": "material.add_node", "data": {"node_id": "Expr_0"}},
    {"index": 2, "success": True, "command": "material.connect"},
    {"index": 3, "success": True, "command": "material.auto_layout"},
]

_INSTANCE_BATCH_RESULTS = [
    {"index": 0, "success": True, "command": "material.create_instance",
     "data": {"asset_path": "/Game/MI_Test"}},
]


def _extract_compose_tools(connection):
    """Register the consolidated compose tools through the real wrapper module."""
    tools = {}

    class MockMCP:
        def tool(self, name=None, description=None, **_kwargs):
            def decorator(fn):
                tools[name or fn.__name__] = fn
                return fn

            return decorator

    register_material_compose_tools(MockMCP(), connection)
    return tools


def _compile_aware_connection(batch_results, compile_reply=None, compile_exc=None):
    """Fake editor connection; compile_* selects what material.compile answers or raises."""
    calls = []

    def send(command, params=None, timeout=None):
        calls.append((command, params, timeout))
        if command == "batch":
            return {"success": True, "data": {"results": batch_results, "total_timing_ms": 7}}
        if command == "material.compile":
            if compile_exc is not None:
                raise compile_exc
            return compile_reply
        if command == "material.get_material":
            return {"data": {"node_count": 1, "blend_mode": None, "shading_model": None}}
        if command == "material.list_nodes":
            return {"data": {"nodes": [{"expression_class": "MaterialExpressionConstant"}]}}
        if command == "material.list_connections":
            return {"data": {"connections": []}}
        if command == "material.get_instance":
            return {"data": {"overrides": {}}}
        if command in {"material.delete_material", "material.delete_instance"}:
            return {"success": True, "data": {}}
        raise AssertionError(f"unexpected command {command}")

    connection = MagicMock()
    connection.send_command.side_effect = send
    return connection, calls


def _compose_material(tools, compile=False, dry_run=False):
    return json.loads(tools["material_compose"](
        name="M_Test",
        path="/Game/",
        nodes=[{"name": "A", "class": "Constant"}],
        connections=[{"from": "A.0", "to": "Material.BaseColor"}],
        compile=compile,
        dry_run=dry_run,
    ))


def _compose_instance(tools, compile=False, dry_run=False):
    return json.loads(tools["material_instance_compose"](
        name="MI_Test",
        path="/Game/",
        parent="/Game/M_Test",
        parameters=[],
        compile=compile,
        dry_run=dry_run,
    ))


class TestComposeCompileMaterial:
    def test_default_reports_deferred_without_compile_call(self):
        connection, calls = _compile_aware_connection(_MATERIAL_BATCH_RESULTS)
        result = _compose_material(_extract_compose_tools(connection))

        assert result["success"] is True
        assert result["compile_status"] == "deferred"
        assert not any(call[0] == "material.compile" for call in calls)
        assert "shader_errors" not in result
        assert "compile_error" not in result

    def test_compile_merges_compiled_status_and_targets_created_asset(self):
        connection, calls = _compile_aware_connection(
            _MATERIAL_BATCH_RESULTS,
            compile_reply={"success": True, "data": {"compile_status": "compiled", "shader_errors": []}},
        )
        result = _compose_material(_extract_compose_tools(connection), compile=True)

        assert result["success"] is True
        assert result["compile_status"] == "compiled"
        assert "shader_errors" not in result
        assert "compile_error" not in result
        compile_calls = [call for call in calls if call[0] == "material.compile"]
        assert compile_calls == [("material.compile", {"asset_path": "/Game/M_Test"}, 1800.0)]

    def test_shader_failure_merges_errors_and_keeps_the_asset(self):
        connection, calls = _compile_aware_connection(
            _MATERIAL_BATCH_RESULTS,
            compile_reply={
                "success": True,
                "data": {"compile_status": "failed", "shader_errors": ["TextureSample> Missing input texture"]},
            },
        )
        result = _compose_material(_extract_compose_tools(connection), compile=True)

        assert result["success"] is True
        assert result["asset_path"] == "/Game/M_Test"
        assert result["compile_status"] == "failed"
        assert result["shader_errors"] == ["TextureSample> Missing input texture"]
        assert "compile_error" not in result
        assert not any(call[0] == "material.delete_material" for call in calls)

    def test_native_refusal_is_reported_as_compile_error(self):
        connection, calls = _compile_aware_connection(
            _MATERIAL_BATCH_RESULTS,
            compile_exc=UECommandError("material.compile", "MATERIAL_NOT_FOUND", "not found"),
        )
        result = _compose_material(_extract_compose_tools(connection), compile=True)

        assert result["success"] is True
        assert result["asset_path"] == "/Game/M_Test"
        assert result["compile_status"] == "failed"
        assert "not found" in result["compile_error"]
        assert "shader_errors" not in result
        assert not any(call[0] == "material.delete_material" for call in calls)

    def test_transport_failure_is_reported_as_compile_error(self):
        connection, _calls = _compile_aware_connection(
            _MATERIAL_BATCH_RESULTS, compile_exc=ConnectionError("TCP dropped"))
        result = _compose_material(_extract_compose_tools(connection), compile=True)

        assert result["success"] is True
        assert result["compile_status"] == "failed"
        assert "TCP dropped" in result["compile_error"]
        assert "shader_errors" not in result

    def test_dry_run_never_compiles(self):
        connection, calls = _compile_aware_connection(_MATERIAL_BATCH_RESULTS)
        result = _compose_material(_extract_compose_tools(connection), compile=True, dry_run=True)

        assert result["success"] is True
        assert calls == []
        assert "compile_status" not in result


class TestComposeCompileInstance:
    def test_default_reports_deferred_without_compile_call(self):
        connection, calls = _compile_aware_connection(_INSTANCE_BATCH_RESULTS)
        result = _compose_instance(_extract_compose_tools(connection))

        assert result["success"] is True
        assert result["compile_status"] == "deferred"
        assert not any(call[0] == "material.compile" for call in calls)

    def test_compile_merges_compiled_status_and_targets_created_instance(self):
        connection, calls = _compile_aware_connection(
            _INSTANCE_BATCH_RESULTS,
            compile_reply={"success": True, "data": {"compile_status": "compiled", "shader_errors": []}},
        )
        result = _compose_instance(_extract_compose_tools(connection), compile=True)

        assert result["compile_status"] == "compiled"
        compile_calls = [call for call in calls if call[0] == "material.compile"]
        assert compile_calls == [("material.compile", {"asset_path": "/Game/MI_Test"}, 1800.0)]

    def test_shader_failure_keeps_the_instance(self):
        connection, calls = _compile_aware_connection(
            _INSTANCE_BATCH_RESULTS,
            compile_reply={"success": True, "data": {"compile_status": "failed", "shader_errors": ["bad shader"]}},
        )
        result = _compose_instance(_extract_compose_tools(connection), compile=True)

        assert result["success"] is True
        assert result["compile_status"] == "failed"
        assert result["shader_errors"] == ["bad shader"]
        assert not any(call[0] == "material.delete_instance" for call in calls)

    def test_dry_run_never_compiles(self):
        connection, calls = _compile_aware_connection(_INSTANCE_BATCH_RESULTS)
        result = _compose_instance(_extract_compose_tools(connection), compile=True, dry_run=True)

        assert result["success"] is True
        assert calls == []
        assert "compile_status" not in result


@pytest.mark.parametrize("node_class", ["TextureSample", "TextureParameter"])
def test_texture_coordinate_pin_uses_the_engine_name(node_class):
    """The editor shows "UVs"; ``material.connect`` matches the engine name "Coordinates"."""
    nodes = [{"class": "TextureCoordinate", "name": "UV"}, {"class": node_class, "name": "Tex"}]

    _validate_spec("M_Test", "/Game/", nodes, [{"from": "UV.0", "to": "Tex.Coordinates"}])

    with pytest.raises(ValueError, match="Coordinates"):
        _validate_spec("M_Test", "/Game/", nodes, [{"from": "UV.0", "to": "Tex.UVs"}])
