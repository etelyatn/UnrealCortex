# Issue 364 — Material compose verification alias and struct text parameters

**Date:** 2026-12-11
**Issue:** https://github.com/etelyatn/UnrealCortex/issues/364
**Reported against:** plugin 0.4.64 / MCP 0.4.64, UE 5.9
**Target:** plugin main after 0.4.67 (UE 5.8 sandbox)
**Status:** Design and implementation plan (reviewed before implementation)

## Problem

Two defects in the `material_compose` path:

1. **Alias verification mismatch.** `material_compose` accepts short class names and resolves them
   with `_CLASS_MAP` before `material.add_node` (`Lerp` → `MaterialExpressionLinearInterpolate`).
   `cortex_mcp/verification/material.py` normalizes only by prefixing `MaterialExpression`, so the
   same spec is verified as `MaterialExpressionLerp` and reports
   `node_count:Lerp: expected 1, actual 0`. Any graph containing an aliased class reports a
   verification warning even though creation succeeded.
2. **Struct parameters reject Unreal text syntax.** Node `params` go through
   `material.set_node_property` → `FCortexSerializer::JsonToProperty`. Struct properties accept a
   JSON object (`{"R": 0.8, "G": 0.2, "B": 0.1, "A": 1}`) or, for positional numeric structs, a
   numeric array, but not Unreal's own text form `(R=0.8,G=0.2,B=0.1,A=1)`. The refusal
   (`Expected object for struct property 'Constant'`) does not name the accepted shapes. This
   affects `Constant3Vector.Constant`, `VectorParameter.DefaultValue`, and every other struct
   property reached through the serializer.

## Accepted scope

| # | Criterion | Route | Owner |
|---|---|---|---|
| 1 | One class-name resolver is shared by compose creation and compose verification; every alias accepted at creation verifies against the canonical readback class | Implement | CortexCore MCP server (`cortex_mcp`) |
| 2 | Numeric struct properties (e.g. `FLinearColor`, `FVector`, `FIntPoint`) accept Unreal text syntax in `JsonToProperty` in addition to object and array forms; a refused value names the accepted shapes and leaves the value unchanged | Implement | CortexCore serializer |
| 3 | `material.set_node_property` accepts text-form `Constant` and `VectorParameter.DefaultValue`, provable through the material command route | Implement | CortexCore + CortexMaterial tests |
| 4 | `material_compose` docs describe struct parameter shapes and alias behavior | Implement | MCP tool docstring + cortex-toolkit material resources |

Explicitly not changed (documented non-goals):

- `success: true` with `verification.verified: false` stays. `success` reflects asset creation,
  which is committed; verification is a best-effort readback and can also be inconclusive
  (`verified: null`) on registry lag. Downgrading `success` would tell clients a created asset
  failed. The false warning caused by aliases is fixed instead; the machine-readable signal is
  `verification.error_code = "VERIFICATION_FAILED"`.
- Text form for non-numeric structs. Object form remains the only accepted shape there; the
  refusal names it. This keeps malformed nested field values from silently becoming defaults.

## Design

### 1. Shared material expression resolver

New module `MCP/src/cortex_mcp/material_expressions.py`:

- `EXPRESSION_CLASS_ALIASES` — the current `_CLASS_MAP` moved verbatim (Lerp → LinearInterpolate,
  TextureParameter → TextureSampleParameter2D, etc.).
- `resolve_expression_class(name)` — alias lookup, pass-through for `MaterialExpression*`, else
  prefix. This is exactly today's `_resolve_class_name` behavior.

`tools/material/composites.py` imports the shared resolver and deletes its duplicate table/function
(keeping `_resolve_class_name` only if tests need a local name; prefer updating tests to the shared
symbol). `cortex_mcp/verification/material.py` uses the same resolver for both the spec class and
the readback `expression_class`, so check keys become the canonical short name
(`node_count:LinearInterpolate`).

No circular import: the new module depends on nothing; `tools.material.composites` and
`cortex_mcp.verification.material` both import it.

### 2. Strict numeric struct text form in the serializer

Plan review rejected the initial `FProperty::ImportText_Direct` design after checking UE 5.8
sources: `FProperty::ImportSingleProperty` continues after a nested failure
(`Property.cpp:2270-2320`), and `FNumericProperty::ImportText_Internal` never fails for float text
(`PropertyNumeric.cpp:82-161`), so malformed fields silently become zero. Native `ImportTextItem`
structs also return the *start* buffer (`Class.cpp:3432-3447`), so a full-consumption gate would
reject every such struct. Use a strict parser instead.

In `FCortexSerializer::JsonToProperty`, inside the `FStructProperty` branch after the gameplay-tag,
instanced-struct, and soft-object-path special cases:

- If the JSON value is a string and the struct's own/super fields are all numeric
  (`FFloat`/`FDouble`/`FInt`/`FInt64`/numeric `FByte`, no enums), parse the text:
  require outer `(` `)`, split on commas, require `Field=NumericLiteral` pairs, resolve each field
  with `StructType->FindPropertyByName`, reject unknown/duplicate fields, and validate the literal
  shape (integer fields: signed decimal digits; float fields: optional sign, digits, one optional
  decimal point, optional exponent). Build `FJsonValueNumber` per field and route it through the
  existing `JsonToProperty` field conversion, so range/type warnings stay consistent.
- Stage into a `FTemporaryPropertyValue`, seed it from the live value first (unspecified fields keep
  their current values, matching object-form merge semantics), and copy back only on full success.
- On any failure append a warning naming the property, struct, and both accepted shapes, e.g.
  `Struct property 'Constant' (LinearColor) expects a JSON object ({"R": 0.8, ...}) or Unreal text
  form ("(R=0.8,G=0.2,B=0.1,A=1)")`.
- A string for a non-numeric struct is refused with a warning naming the object form as the accepted
  shape. `FGameplayTagContainer` keeps its array-only branch.
- Object-form and array-form behavior is unchanged; special-cased structs keep their dedicated
  branches (a string for `FGameplayTag` or `FSoftObjectPath` never reaches the new code).

### 3. Tests

- Python: alias spec verifies against `MaterialExpressionLinearInterpolate`; composite route returns
  `verification.verified: true` for a `Lerp` node using a mocked readback.
- C++ serializer: `(R=0.8,G=0.2,B=0.1,A=1)` into `UMaterialExpressionVectorParameter.DefaultValue`
  parses with the exact values; invalid text is refused with a shape-naming warning.
- C++ material: `set_node_property` text form for `Constant3Vector.Constant` and
  `VectorParameter.DefaultValue` succeeds and writes the values; invalid text is refused and leaves
  the previous value untouched.

## Risks

- Numeric text support applies serializer-wide, not only to materials. It is strict (shape,
  field names, numeric forms) and staged, so Data/Blueprint writes gain the same syntax without
  weakening type safety; non-numeric structs keep object-only text behavior.
- Numeric text is limited to named fields; positional text `(0.8,0.2,0.1,1)` is refused. Unreal's
  own export emits named fields, and the object form remains available.
- Verification keys change from `node_count:Lerp` to `node_count:LinearInterpolate`; only failing
  keys were observable for aliases before, so no passing key changes.
- `material_compose`'s registered description is length-bounded at 4200 chars
  (`MCP/tests/test_tool_listing_contract.py`); the docstring addition must stay small.
