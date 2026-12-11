"""Tests for material verification helpers."""

import pytest


def test_verification_inconclusive_when_nodes_empty_but_spec_has_nodes():
    """If readback returns 0 nodes but spec expects nodes, result should be
    inconclusive (verified=None) not a failure (verified=False)."""
    from cortex_mcp.verification.material import verify_material

    spec = {
        "nodes": [
            {"class": "VectorParameter", "name": "BaseColor"},
        ],
        "connections": [
            {"from": "BaseColor.0", "to": "Material.BaseColor"},
        ],
    }
    readback = {
        "node_count": 0,
        "nodes": [],         # empty — asset registry hasn't synced yet
        "connections": [],
        "blend_mode": None,
        "shading_model": None,
    }

    result = verify_material(spec, readback)
    # Should NOT be verified=False when readback is empty (timing race)
    # Should be verified=None (inconclusive)
    assert result.verified is None, (
        f"Verification should be inconclusive (None) when readback is empty, "
        f"got verified={result.verified}"
    )


def test_alias_class_resolves_to_canonical_for_counts():
    """A short alias accepted at creation must verify against the canonical
    expression class reported by readback (Lerp -> LinearInterpolate)."""
    from cortex_mcp.verification.material import verify_material

    spec = {
        "nodes": [
            {"class": "Lerp", "name": "Mix"},
            {"class": "Constant3Vector", "name": "Tint"},
        ],
        "connections": [],
    }
    readback = {
        "node_count": 2,
        "nodes": [
            {"expression_class": "MaterialExpressionLinearInterpolate"},
            {"expression_class": "MaterialExpressionConstant3Vector"},
        ],
        "connections": [],
        "blend_mode": None,
        "shading_model": None,
    }

    result = verify_material(spec, readback)

    assert result.verified is True, (
        f"Alias class should verify against its canonical readback class, got "
        f"verified={result.verified} checks={result.checks}"
    )
    check = result.checks["node_count:LinearInterpolate"]
    assert check.passed
    assert check.expected == 1
    assert check.actual == 1


def test_alias_class_still_fails_when_absent():
    """Alias resolution must not mask a genuinely missing node."""
    from cortex_mcp.verification.material import verify_material

    spec = {"nodes": [{"class": "Lerp", "name": "Mix"}], "connections": []}
    readback = {
        "node_count": 1,
        "nodes": [{"expression_class": "MaterialExpressionMultiply"}],
        "connections": [],
        "blend_mode": None,
        "shading_model": None,
    }

    result = verify_material(spec, readback)

    assert result.verified is False
    assert result.checks["node_count:LinearInterpolate"].passed is False
