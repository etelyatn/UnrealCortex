# Issue 364 — Implementation guide

**Design:** `2026-12-11-issue364-material-compose-fixes-design.md`

## Slice order and ownership

| Order | Slice | Files | TDD test first |
|---|---|---|---|
| 1 | Shared alias resolver | `MCP/src/cortex_mcp/material_expressions.py`, `MCP/src/tools/material/composites.py`, `MCP/src/cortex_mcp/verification/material.py`, `MCP/tests/test_material_verification.py`, `MCP/tests/test_material_composites.py` | Python alias verification test |
| 2 | Struct text import | `Source/CortexCore/Private/CortexSerializer.cpp`, `Source/CortexCore/Private/Tests/CortexSerializerStructTextTest.cpp` | `Cortex.Core.Serializer.StructText.*` |
| 3 | Material route proof | `Source/CortexMaterial/Private/Tests/CortexMaterialGraphTest.cpp` | `Cortex.Material.Graph.SetNodeProperty.StructText` |
| 4 | Docs and version | material tool docstring, `cortex-toolkit/resources/material-development.md`, `cortex-toolkit/resources/material-patterns.md`, version sites | Python/doc inspection |

Single owner for all slices (coupled serializer semantics and tool docs); no concurrent edits.

## Slice 1 — MCP alias resolver

1. Create `cortex_mcp/material_expressions.py` with `EXPRESSION_CLASS_ALIASES` moved verbatim from
   `tools/material/composites.py::_CLASS_MAP` and `resolve_expression_class(name)`.
2. `tools/material/composites.py`: import `resolve_expression_class`; replace `_CLASS_MAP` and
   `_resolve_class_name` uses. Update the import in `MCP/tests/test_material_composites.py`.
3. `verification/material.py`: use `resolve_expression_class` for spec and readback class names;
   keep skipping empty classes. Check key uses the canonical short name.
4. Tests:
   - `test_material_verification.py::test_alias_class_resolves_to_canonical_for_counts` — spec
     `Lerp`, readback `MaterialExpressionLinearInterpolate`, `verified is True`,
     `checks["node_count:LinearInterpolate"].pass`.
   - `test_material_composites.py` — composite with a `Lerp` node and a readback listing
     `MaterialExpressionLinearInterpolate` returns `verification.verified is True` and no
     verification warning.

## Slice 2 — Serializer strict numeric struct text form

1. In the `FStructProperty` branch of `JsonToProperty`, after the `FSoftObjectPath` case and before
   the object default, add the string path described in the design. Do **not** use
   `FProperty::ImportText_Direct`: UE 5.8 continues after nested failures and silently zeroes
   malformed float fields (`Property.cpp:2270-2320`, `PropertyNumeric.cpp:82-161`), and native
   `ImportTextItem` structs return the start buffer (`Class.cpp:3432-3447`).
2. Add anonymous-namespace helpers:
   - `IsNumericStructType(const UScriptStruct*)` — every own/super field is a non-enum numeric
     property.
   - `IsStrictNumericToken(const FString&, bool bInteger)` — integer: optional sign + decimal
     digits; floating: optional sign, digits with at most one decimal point, optional exponent.
   - `ImportNumericStructText(...)` — require outer parens, `Field=Value` comma segments, known
     unique fields, strict tokens; stage via `FTemporaryPropertyValue` seeded from the live value;
     route each value through `JsonToProperty(MakeShared<FJsonValueNumber>, FieldProperty, ...)`.
3. On failure append a shape warning naming the property, struct, object example, and text example.
   A string for a non-numeric struct is refused with an object-only shape warning.
4. New test file `CortexSerializerStructTextTest.cpp`:
   - `LinearColor` — valid text parses (R/G/B/A asserted); warning count zero.
   - `InvalidRefused` — malformed top-level text returns false, emits warnings that mention both
     object and text forms, and the target value is unchanged.
   - `MalformedFieldRefused` — `(R=bad,G=0.2,B=0.1,A=1)` returns false and leaves the value
     unchanged (the case UE's own importer silently accepts).
   - `PartialKeepsLiveValues` — `(R=0.4)` updates R and keeps G/B/A from the live value.
   - `ObjectFormUnchanged` — existing object form still parses (guards branch ordering).

## Slice 3 — Material route proof

Add `Cortex.Material.Graph.SetNodeProperty.StructText` to `CortexMaterialGraphTest.cpp`:

- Create material, add `MaterialExpressionConstant3Vector`, set `Constant` with
  `"(R=0.8,G=0.2,B=0.1,A=1)"`; assert success and the expression's `Constant` equals the values.
- Add `MaterialExpressionVectorParameter`, set `DefaultValue` with the same text; assert success and
  values.
- Send `"(R=bad,G=0.2,B=0.1,A=1)"`; assert refusal, unchanged value, and an error that contains both
  `object` and `text` (the pre-fix message only contains `object`).
- Mark the material garbage.

## Slice 4 — Docs and version

1. `create_material_graph` docstring (serves `material_compose`): add one short sentence to `params`
   saying numeric struct properties accept a JSON object or Unreal text form, e.g.
   `{"Constant": "(R=0.8,G=0.2,B=0.1,A=1)"}`. The registered `material_compose` description is
   bounded at 4200 chars (`test_tool_listing_contract.py`), so keep the addition under ~250 chars.
2. `cortex-toolkit/resources/material-development.md`: update the class vocabulary reference to
   `MCP/src/cortex_mcp/material_expressions.py::EXPRESSION_CLASS_ALIASES` and document the two
   struct shapes near the parameter type table.
3. `cortex-toolkit/resources/material-patterns.md`: show the text form in the vector parameter
   example.
4. Version: plugin `0.4.68` (`Version` 89), `README.md` status line, `MCP/pyproject.toml` 0.2.61,
   `uv lock`; toolkit patch bump for its doc change per its release convention, then run its
   version-parity tests.

## Verification

- Python: `uv run --no-sync pytest tests/test_material_verification.py tests/test_material_composites.py tests/test_tool_listing_contract.py -q`.
- C++: build CortexSandboxEditor; run
  `Cortex.Core.Serializer.StructText+`, `Cortex.Core.Serializer.ArrayToStruct+`,
  `Cortex.Material.Graph.SetNodeProperty.StructText`, and the neighboring
  `Cortex.Material.Graph.SetNodeProperty*`.
- Live smoke (editor on the sandbox project): create a material via `material_compose` with
  `Lerp` and a text-form `Constant3Vector`; assert `verification.verified true`, no verification
  warning, and read back values; delete the test asset.
- Clang syntax gate over changed C++ files.
