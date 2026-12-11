# Issue 373 — FText class default: import localization export text, accept value-less String Table descriptors

**Date:** 2026-12-11
**Issue:** https://github.com/etelyatn/UnrealCortex/issues/373
**Reported against:** plugin 0.4.71 (MCP 0.2.64), UE 5.8 sandbox
**Target:** plugin main after 0.4.71 (UE 5.8 sandbox)
**Status:** Design and implementation plan (reviewed before implementation)

## Problem

`blueprint.set_class_defaults` stores text as a literal instead of a localization reference in two
situations:

1. **Export text is treated as a literal.** A bare string value that spells Unreal's own export text
   — `LOCTABLE("/Game/.../ST_X.ST_X", "Key")` or `NSLOCTEXT("NS", "Key", "Default")` — goes through
   `FCortexSerializer::NormalizeTextDescriptor`, which turns every bare string into
   `FText::FromString`. The readback reports `source_kind: literal` and the export text as display
   text. No error is raised, so the caller only notices after reading the value back.
2. **A value-less String Table descriptor is refused.** The canonical descriptor shape
   (`{"source_kind": "string_table", "string_table": {"table_id": ..., "key": ...}}`) is refused by
   `NormalizeTextDescriptor` with "FText descriptor missing required 'value' string".
   `set_class_defaults` collapses that into `TYPE_MISMATCH` with no reason, which is the response the
   issue reports.

`get_class_defaults` exposes the same String Table identity (`string_table.table_id`/`key` beside
the property entry, and inside the nested `value` descriptor), so the information needed for a
round trip is already readable; mutation cannot consume one of the shapes it emits.

The issue offers two acceptable outcomes: accept the structured object, or import
`LOCTABLE(...)`/`NSLOCTEXT(...)` the way export text does. Both symptoms are named in the title, so
this plan fixes both, in the shared serializer rather than in one command.

## Accepted scope

| # | Criterion | Route | Owner |
|---|---|---|---|
| 1 | A bare string FText value that spells `LOCTABLE(...)` or `NSLOCTEXT(...)` is imported through the engine's export-text parser (`FTextStringHelper`), producing a String Table reference or a namespaced literal instead of a literal display string; a marker-prefixed value that does not parse completely is refused with a reason instead of stored as a literal | Implement | CortexCore serializer |
| 2 | A structured descriptor with `source_kind: "string_table"` and a `string_table` object is accepted without a redundant `value`; the normalized `value` is `FText::FromStringTable(table_id, key).ToString()` verbatim (the source string when the table is loaded, the engine's `<MISSING STRING TABLE ENTRY>` placeholder otherwise); `literal` still requires `value` | Implement | CortexCore serializer |
| 3 | `blueprint.set_class_defaults` round-trips both forms on a real CDO: the applied FText is table-backed (`FTextInspector::GetTableIdAndKey`, readback `source_kind: string_table`), and the mutation echo reports the canonical descriptor | Implement | CortexBlueprint test through `set_class_defaults`/`get_class_defaults` |
| 4 | A refused FText property value names the serializer reason in the error details instead of only `type mismatch` | Implement | CortexBlueprint `set_class_defaults` |

Explicitly not changed (documented non-goals):

- `INVTEXT(...)`, `LOCTEXT(...)`, format text and other export-text histories. The canonical
  descriptor supports only `literal` and `string_table`; adding culture-invariant/format state is a
  separate contract decision. `LOCTEXT` is the sibling of `NSLOCTEXT` but no request exists for it.
- Export text inside a structured descriptor's `value` field. A descriptor remains explicit:
  `{"source_kind": "literal", "value": "LOCTABLE(...)"}` still stores a literal, which is the escape
  hatch for a literal that looks like export text.
- `get_class_defaults` / `export_text_inventory` response shapes. Only mutation accepts more.
- UMG, Material and Graph tool descriptions. They consume the same serializer; the shared contract
  change is documented once here and in the system docs.

## Design

### Owner

`FCortexSerializer::NormalizeTextDescriptor` (CortexCore) is already the single FText JSON funnel:
class defaults, graph pin text, UMG properties, DataTable/DataAsset writes, snapshots and
comparisons all route through it.
The fix belongs there; a command-local special case would leave nested FText (struct members, arrays)
and every sibling consumer with the same defect.

### 1. Bare-string export text import

In the bare-string branch of `NormalizeTextDescriptor`:

1. Trim the value. If it starts with the `LOCTABLE` or `NSLOCTEXT` marker followed by optional
   whitespace and `(`, treat it as localization export text.
2. Parse it with the public `FTextStringHelper::ReadFromBuffer(*Trimmed, Text, nullptr, nullptr,
   /*bRequiresQuotes=*/true)`. The complex-export parse always runs first; with quotes required, the
   only fallback is `FParse::QuotedString`, which cannot match a marker-prefixed buffer, so malformed
   export text returns null instead of a raw literal. Require a non-null result and full consumption
   of the trimmed value. (`ReadFromBuffer_ComplexText`, the no-fallback helper, is private in UE 5.8
   and is not called directly.)
3. On success, build the canonical descriptor with `FCortexSerializer::TextToJson` on the parsed
   FText: `LOCTABLE` yields `source_kind: string_table` plus `table_id`/`key`; `NSLOCTEXT` yields
   `source_kind: literal` plus `namespace`/`key` and the default display text.
4. On failure, add an explicit error that names export text ("... is not valid Unreal export text"
   or "... export text is followed by trailing content ...") and refuse. A marker-prefixed string is
   never silently stored as a literal.
5. Any other string keeps today's literal behavior.

The marker gate is exact and case-sensitive, as the engine's own peek marker is. Plain text,
including a value that merely contains `LOCTABLE` later in the string, is unaffected.

### 2. Value-less String Table descriptor

Restructure the object branch so `source_kind` is determined before `value` is required:

- `literal` (explicit or inferred): `value` is required, exactly as today.
- `string_table` (explicit or inferred from `string_table`): `string_table.table_id` and `key` are
  required; `value` is optional. When absent, the normalized `value` is
  `FText::FromStringTable(table_id, key).ToString()` — the resolved source string when the table is
  loaded, and the engine's `<MISSING STRING TABLE ENTRY>` placeholder when it is not. That is
  exactly what `TextToJson` reports for the readback of the same reference, so the value-less
  descriptor compares equal to its own readback in both cases. The stored FText is the String Table
  reference either way, so an unloaded table still writes the correct localization identity.
- A field named `value` that is present but not a string is refused with a type-specific message.

The canonical output always carries `type`, `source_kind`, `value`, and, when applicable,
`string_table` (or `namespace`/`key`).

### 3. Refusal detail in `set_class_defaults`

`FCortexSerializer::JsonToProperty` reports FText parse errors through its warnings vector.
`SetSingleClassDefaults` currently discards that vector on failure and returns `TYPE_MISMATCH` with
`expected_type`/`received_value` only. Add the joined serializer reason as `details.reason` when it
is non-empty. The error code and message stay stable; the detail explains which descriptor rule
failed.

## Risks and trade-offs

- **Behavior change for export-text-shaped literals.** A bare string beginning with
  `LOCTABLE(`/`NSLOCTEXT(` now mutates localization state rather than display text. That is the
  issue's requested semantics and matches how the Editor imports text. Callers who genuinely need
  such a literal can use the structured literal descriptor.
- **Shared funnel.** Graph pin text and UMG property writes accept the same two spellings after
  this change. No existing test asserts that those strings stay literal; the new contract is
  documented once.
- **Unloaded tables.** A String Table descriptor can reference a table that is not loaded; the
  reference is written and the resolved `value` is the engine's `<MISSING STRING TABLE ENTRY>`
  placeholder. This is the engine's own semantics for `FText::FromStringTable`; a hard failure would
  reject legitimate stub/transient references.
- **Parser choice.** `ReadFromBuffer_ComplexText` (the no-fallback helper) is private in UE 5.8.
  The public `ReadFromBuffer` with `bRequiresQuotes=true` still runs the complex parse first and
  cannot fall back to the raw-string branch, so malformed export text is distinguishable from a
  successful parse. The stream API is the same one the Editor's own text import uses.

## Verification plan

- `Cortex.Core.Serializer.TextDescriptor.*`: LOCTABLE import, NSLOCTEXT import, malformed refusal,
  plain-string literal guard, structured-literal escape hatch, value-less String Table acceptance
  with table resolution, value-less descriptor referencing a missing table (normalized descriptor
  equals its own `TextToJson` readback; the engine's once-per-entry missing-table warning is
  expected), literal without value still refused, non-string `value` refused.
- `Cortex.Blueprint.Issue373.*`: through the real command handler, `set_class_defaults` on a
  generated CDO with (a) `LOCTABLE(...)` and (b) the value-less descriptor; assert the native
  `FTextInspector` identity, the response echo descriptor, and the `get_class_defaults` readback
  (`source_kind: string_table`, matching `table_id`/`key`).
- Focused module runs: `Cortex.Core+` and `Cortex.Blueprint+`, zero warnings.
