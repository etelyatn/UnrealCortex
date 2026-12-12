"""Issue 384 live proof: static dry runs create and modify nothing in the editor."""

import json
import uuid

import pytest

pytestmark = pytest.mark.e2e


def _uniq(prefix):
    return f"{prefix}_{uuid.uuid4().hex[:8]}"


async def _call(client, name, args):
    result = await client.call_tool(name, args)
    blocks = [block for block in result.content if block.type == "text"]
    assert len(blocks) == 1, result.content
    return json.loads(blocks[0].text)


def _asset_missing(tcp_connection, asset_path):
    name = asset_path.rsplit("/", 1)[-1]
    object_path = f"{asset_path}.{name}"
    response = tcp_connection.send_command("core.asset_fingerprint", {"paths": [object_path]})
    entry = response["data"]["fingerprints"][0]
    return entry["fingerprint"].get("not_ready") is True


def _assert_static(payload):
    assert payload["success"] is True
    assert payload["applied"] is False
    assert payload["dry_run_mode"] == "static"
    assert payload["validation"] == {"ok": True, "errors": []}
    assert "verification" not in payload


@pytest.mark.anyio
async def test_material_compose_dry_run_creates_no_asset(mcp_client, tcp_connection):
    name = _uniq("M_DryRun")
    asset_path = f"/Game/Temp/CortexMCPTest/{name}"
    assert _asset_missing(tcp_connection, asset_path)

    payload = await _call(
        mcp_client,
        "material_compose",
        {
            "name": name,
            "path": "/Game/Temp/CortexMCPTest/",
            "nodes": [{"class": "Constant3Vector", "name": "Base"}],
            "connections": [{"from": "Base.0", "to": "Material.BaseColor"}],
            "dry_run": True,
        },
    )

    _assert_static(payload)
    assert payload["planned"]["create"] == [asset_path]
    assert payload["total_steps"] == 3
    assert _asset_missing(tcp_connection, asset_path)


@pytest.mark.anyio
async def test_material_compose_dry_run_with_invalid_graph_class_creates_no_package(
    mcp_client, tcp_connection
):
    name = _uniq("M_DryRunInvalid")
    asset_path = f"/Game/Temp/CortexMCPTest/{name}"

    payload = await _call(
        mcp_client,
        "material_compose",
        {
            "name": name,
            "path": "/Game/Temp/CortexMCPTest/",
            "nodes": [{"class": "DefinitelyNotARealExpression", "name": "Bad"}],
            "connections": [],
            "dry_run": True,
        },
    )

    _assert_static(payload)
    assert payload["planned"]["create"] == [asset_path]
    assert _asset_missing(tcp_connection, asset_path)


@pytest.mark.anyio
async def test_material_instance_compose_dry_run_creates_no_asset(mcp_client, tcp_connection):
    name = _uniq("MI_DryRun")
    asset_path = f"/Game/Temp/CortexMCPTest/{name}"

    payload = await _call(
        mcp_client,
        "material_instance_compose",
        {
            "name": name,
            "path": "/Game/Temp/CortexMCPTest/",
            "parent": "/Engine/BasicShapes/BasicShapeMaterial",
            "parameters": [],
            "dry_run": True,
        },
    )

    _assert_static(payload)
    assert payload["planned"]["create"] == [asset_path]
    assert _asset_missing(tcp_connection, asset_path)


@pytest.mark.anyio
async def test_widget_compose_dry_run_creates_no_asset(mcp_client, tcp_connection):
    name = _uniq("WBP_DryRun")
    asset_path = f"/Game/Temp/CortexMCPTest/{name}"
    assert _asset_missing(tcp_connection, asset_path)

    payload = await _call(
        mcp_client,
        "widget_compose",
        {
            "name": name,
            "path": "/Game/Temp/CortexMCPTest/",
            "widgets": [{"class": "CanvasPanel", "name": "Root"}],
            "dry_run": True,
        },
    )

    _assert_static(payload)
    assert payload["planned"]["create"] == [asset_path]
    assert _asset_missing(tcp_connection, asset_path)


@pytest.mark.anyio
async def test_level_compose_dry_run_spawns_nothing(mcp_client, tcp_connection):
    label = _uniq("DryRunActor")

    payload = await _call(
        mcp_client,
        "level_compose",
        {
            "operations": [{"op": "spawn", "class": "PointLight", "label": label}],
            "save": False,
            "dry_run": True,
        },
    )

    _assert_static(payload)
    assert payload["planned"]["operations"][0]["label"] == label
    found = tcp_connection.send_command("level.find_actors", {"pattern": f"{label}*"})
    assert found["data"].get("count", len(found["data"].get("actors", []))) == 0
