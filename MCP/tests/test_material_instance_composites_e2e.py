"""E2E test: create material instance with parameters via composite tool.

Requires running UE editor with CortexMaterial domain registered.
Run: cd Plugins/UnrealCortex/MCP && uv run pytest tests/test_material_instance_composites_e2e.py -v
"""

import os
import sys
import uuid

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "src"))
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))

from cortex_mcp.tcp_client import UEConnection
from material.composites import _build_instance_batch_commands


def _get_connection():
    """Get connection to UE editor, skip test if editor not running."""
    conn = UEConnection()
    if conn.port == 8742 and conn._pid is None:
        pytest.skip("No CortexPort-*.txt - UE editor not running")
    try:
        conn.connect()
    except Exception:
        pytest.skip("Cannot connect to UE editor")
    return conn


def _uniq(prefix: str) -> str:
    """Generate unique name with GUID suffix."""
    return f"{prefix}_{uuid.uuid4().hex[:8]}"


def _create_test_parent(conn, name):
    """Create a parent material with ScalarParameter and VectorParameter."""
    commands = [
        {"command": "material.create_material", "params": {
            "name": name, "asset_path": "/Game/Temp/CortexMCPTest/",
        }},
        {"command": "material.add_node", "params": {
            "asset_path": "$steps[0].data.asset_path",
            "expression_class": "MaterialExpressionScalarParameter",
        }},
        {"command": "material.set_node_property", "params": {
            "asset_path": "$steps[0].data.asset_path",
            "node_id": "$steps[1].data.node_id",
            "property_name": "ParameterName",
            "value": "Roughness",
        }},
        {"command": "material.add_node", "params": {
            "asset_path": "$steps[0].data.asset_path",
            "expression_class": "MaterialExpressionVectorParameter",
        }},
        {"command": "material.set_node_property", "params": {
            "asset_path": "$steps[0].data.asset_path",
            "node_id": "$steps[3].data.node_id",
            "property_name": "ParameterName",
            "value": "Color",
        }},
    ]

    result = conn.send_command("batch", {
        "stop_on_error": True,
        "commands": commands,
    }, timeout=60)

    assert result.get("success") is True
    return result["data"]["results"][0]["data"]["asset_path"]


@pytest.mark.e2e
class TestMaterialInstanceCompositeE2E:
    """E2E tests for material instance composites."""

    def test_create_instance_with_params(self):
        """Create instance with scalar and vector parameter overrides."""
        conn = _get_connection()
        parent_name = _uniq("M_E2E_InstParent")
        parent_path = _create_test_parent(conn, parent_name)
        instance_name = _uniq("MI_E2E_WithParams")

        commands = _build_instance_batch_commands(
            name=instance_name,
            path="/Game/Temp/CortexMCPTest/",
            parent=parent_path,
            parameters=[
                {"name": "Roughness", "type": "scalar", "value": 0.8},
                {"name": "Color", "type": "vector", "value": {"R": 1, "G": 0, "B": 0, "A": 1}},
            ],
        )

        instance_path = None
        try:
            result = conn.send_command("batch", {
                "stop_on_error": True,
                "commands": commands,
            }, timeout=60)

            assert result.get("success") is True
            results = result["data"]["results"]
            for entry in results:
                assert entry.get("success") is True, (
                    f"Step {entry.get('index')} failed: {entry.get('error_message')}"
                )

            instance_path = results[0]["data"]["asset_path"]
            info = conn.send_command("material.get_instance", {"asset_path": instance_path})
            assert info.get("success") is True
            overrides = info.get("data", {}).get("overrides", {})
            scalar_names = [p["name"] for p in overrides.get("scalar", [])]
            vector_names = [p["name"] for p in overrides.get("vector", [])]
            assert "Roughness" in scalar_names
            assert "Color" in vector_names
        finally:
            if instance_path:
                try:
                    conn.send_command("material.delete_instance", {"asset_path": instance_path})
                except Exception:
                    pass
            try:
                conn.send_command("material.delete_material", {"asset_path": parent_path})
            except Exception:
                pass

    def test_create_instance_no_params(self):
        """Create instance with no parameter overrides."""
        conn = _get_connection()
        parent_name = _uniq("M_E2E_InstNoParam")
        parent_path = _create_test_parent(conn, parent_name)
        instance_name = _uniq("MI_E2E_NoParams")

        commands = _build_instance_batch_commands(
            name=instance_name,
            path="/Game/Temp/CortexMCPTest/",
            parent=parent_path,
            parameters=[],
        )

        instance_path = None
        try:
            result = conn.send_command("batch", {
                "stop_on_error": True,
                "commands": commands,
            }, timeout=60)

            assert result.get("success") is True
            instance_path = result["data"]["results"][0]["data"]["asset_path"]
            info = conn.send_command("material.get_instance", {"asset_path": instance_path})
            assert info.get("success") is True
        finally:
            if instance_path:
                try:
                    conn.send_command("material.delete_instance", {"asset_path": instance_path})
                except Exception:
                    pass
            try:
                conn.send_command("material.delete_material", {"asset_path": parent_path})
            except Exception:
                pass

    def test_create_instance_from_material_instance_parent(self):
        """Create a child instance whose parent is itself a MaterialInstanceConstant."""
        conn = _get_connection()
        base_name = _uniq("M_E2E_Base")
        base_path = _create_test_parent(conn, base_name)
        parent_inst_name = _uniq("MI_E2E_Parent")
        child_inst_name = _uniq("MI_E2E_Child")

        parent_cmds = _build_instance_batch_commands(
            name=parent_inst_name,
            path="/Game/Temp/CortexMCPTest/",
            parent=base_path,
            parameters=[{"name": "Roughness", "type": "scalar", "value": 0.4}],
        )

        parent_inst_path = None
        child_inst_path = None
        try:
            parent_res = conn.send_command("batch", {
                "stop_on_error": True,
                "commands": parent_cmds,
            }, timeout=60)
            assert parent_res.get("success") is True
            parent_inst_path = parent_res["data"]["results"][0]["data"]["asset_path"]

            child_cmds = _build_instance_batch_commands(
                name=child_inst_name,
                path="/Game/Temp/CortexMCPTest/",
                parent=parent_inst_path,
                parameters=[{"name": "Color", "type": "vector", "value": {"R": 1, "G": 0, "B": 0, "A": 1}}],
            )
            child_res = conn.send_command("batch", {
                "stop_on_error": True,
                "commands": child_cmds,
            }, timeout=60)
            assert child_res.get("success") is True
            for entry in child_res["data"]["results"]:
                assert entry.get("success") is True, (
                    f"Step {entry.get('index')} failed: {entry.get('error_message')}"
                )
            child_inst_path = child_res["data"]["results"][0]["data"]["asset_path"]

            info = conn.send_command("material.get_instance", {"asset_path": child_inst_path})
            assert info.get("success") is True
            data = info.get("data", {})
            assert data.get("parent_material", "").startswith(parent_inst_path)
            overrides = data.get("overrides", {})
            assert [p["name"] for p in overrides.get("vector", [])] == ["Color"]
            assert overrides.get("scalar", []) == []

            rough = conn.send_command("material.get_parameter", {
                "asset_path": child_inst_path,
                "parameter_name": "Roughness",
            })
            assert rough.get("success") is True
            assert rough.get("data", {}).get("value") == pytest.approx(0.4)
        finally:
            if child_inst_path:
                try:
                    conn.send_command("material.delete_instance", {"asset_path": child_inst_path})
                except Exception:
                    pass
            if parent_inst_path:
                try:
                    conn.send_command("material.delete_instance", {"asset_path": parent_inst_path})
                except Exception:
                    pass
            try:
                conn.send_command("material.delete_material", {"asset_path": base_path})
            except Exception:
                pass
