"""Shared material expression class-name resolution.

Creation (``tools.material.composites``) and verification
(``cortex_mcp.verification.material``) must resolve aliases identically, or a
graph created with e.g. ``Lerp`` verifies against ``MaterialExpressionLerp``
and reports a false node-count failure.
"""

from __future__ import annotations

_CLASS_PREFIX = "MaterialExpression"

# Short/alias class name -> full UE class name.
EXPRESSION_CLASS_ALIASES = {
    "TextureCoordinate": "MaterialExpressionTextureCoordinate",
    "TextureSample": "MaterialExpressionTextureSample",
    "TextureObject": "MaterialExpressionTextureObject",
    "ScalarParameter": "MaterialExpressionScalarParameter",
    "VectorParameter": "MaterialExpressionVectorParameter",
    "TextureParameter": "MaterialExpressionTextureSampleParameter2D",
    "StaticSwitchParameter": "MaterialExpressionStaticSwitchParameter",
    "StaticBoolParameter": "MaterialExpressionStaticBoolParameter",
    "Constant": "MaterialExpressionConstant",
    "Constant2Vector": "MaterialExpressionConstant2Vector",
    "Constant3Vector": "MaterialExpressionConstant3Vector",
    "Constant4Vector": "MaterialExpressionConstant4Vector",
    "Multiply": "MaterialExpressionMultiply",
    "Add": "MaterialExpressionAdd",
    "Subtract": "MaterialExpressionSubtract",
    "Divide": "MaterialExpressionDivide",
    "Lerp": "MaterialExpressionLinearInterpolate",
    "Power": "MaterialExpressionPower",
    "Clamp": "MaterialExpressionClamp",
    "OneMinus": "MaterialExpressionOneMinus",
    "Abs": "MaterialExpressionAbs",
    "Sine": "MaterialExpressionSine",
    "Cosine": "MaterialExpressionCosine",
    "Floor": "MaterialExpressionFloor",
    "Ceil": "MaterialExpressionCeil",
    "Frac": "MaterialExpressionFrac",
    "Fresnel": "MaterialExpressionFresnel",
    "Panner": "MaterialExpressionPanner",
    "Time": "MaterialExpressionTime",
    "WorldPosition": "MaterialExpressionWorldPosition",
    "VertexColor": "MaterialExpressionVertexColor",
    "ComponentMask": "MaterialExpressionComponentMask",
    "AppendVector": "MaterialExpressionAppendVector",
    "DesaturationFunction": "MaterialExpressionDesaturation",
    "Desaturation": "MaterialExpressionDesaturation",
    "Noise": "MaterialExpressionNoise",
    "DotProduct": "MaterialExpressionDotProduct",
    "CrossProduct": "MaterialExpressionCrossProduct",
    "Normalize": "MaterialExpressionNormalize",
    "If": "MaterialExpressionIf",
}


def resolve_expression_class(name: str) -> str:
    """Resolve a material expression short/alias name to its UE class name."""
    if name in EXPRESSION_CLASS_ALIASES:
        return EXPRESSION_CLASS_ALIASES[name]
    if name.startswith(_CLASS_PREFIX):
        return name
    return f"{_CLASS_PREFIX}{name}"
