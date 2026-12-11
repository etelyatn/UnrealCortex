# Issue 363: batch item contract — implementation guide

Date: 2026-12-11

## Core parser

`Source/CortexCore/Private/CortexBatchMutation.cpp`:

- `ParseRequest(Params, SingleTargetField, ...)` now resolves each item target in this
  order:
  1. non-empty `target`;
  2. non-empty `SingleTargetField` (the declared single-target key);
  3. otherwise `INVALID_FIELD` naming both keys.
 - If both keys are present and unequal, the item is refused with
   `Each batch item must set only one of "target" and "<alias>"`.
 - A present `target` or alias that is not a JSON string is refused with
   `Batch item "<key>" must be a string` (numbers and booleans do not count as strings).
 - The alias is added to the item-field exclusion list, so it is never forwarded to the
   per-item handler.
- Diagnostics:
  - non-object item: `Each batch item must be an object with a "target" (or "<alias>")
    string; run core.get_operation_schema for the full item shape`;
  - missing target: `Each batch item must include a non-empty "target" (or "<alias>");
    run core.get_operation_schema for the full item shape`.

## Declaration API and serialization

`Source/CortexCore/Public/ICortexDomainHandler.h`:

- `FCortexCommandInfo` gains `BatchItemParams` (`TArray<FCortexParamInfo>`) and
  `BatchTargetAlias` (`FString`).
- `OptionalBatchItems(ParamDescription, TargetAlias = "", ItemFields = {})` builds:
  `target` (required; description names the alias), the caller's item fields, and
  `expected_fingerprint` (optional).
- `FCortexCommandInfo::BuildParamJson` serializes a param and, for `items`, adds:

```json
"item_schema": {
  "type": "object",
  "fields": [
    {"name": "target", "type": "string", "required": true,
     "description": "Per-item target; \"actor\" is accepted as an alias"},
    {"name": "confirm_class", "type": "string", "required": false,
     "description": "Expected actor class guard"},
    {"name": "expected_fingerprint", "type": "object", "required": false,
     "description": "Optional stale-write guard for this item"}
  ]
}
```

`Source/CortexCore/Private/CortexCommandRouter.cpp` (`get_capabilities`) and
`Source/CortexCore/Private/CortexCoreCommandHandler.cpp`
(`core.get_operation_schema`) now call `BuildParamJson`, replacing the duplicated param
serializers.

## Declarations

- `Source/CortexLevel/Private/CortexLevelCommandHandler.cpp`: the eight level batch
  commands name `"actor"` as the alias, declare their per-item fields, and mark `actor`
  optional next to `items`.
- `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp`: `compile`/`save` name
  `"asset_path"`; `set_class_defaults`/`set_component_defaults` also declare their item
  fields and mark `asset_path` optional.
- `Source/CortexCore/Private/CortexCoreCommandHandler.cpp`: `save_asset` names
  `"asset_path"`, declares `force`/`dry_run`, and marks `asset_path` optional.
- The test-only declaration in `CortexBatchPipelineTest.cpp` keeps working through the
  helper's new defaults (target + expected_fingerprint only).

## Verification

- `Source/CortexCore/Private/Tests/CortexCoreIssue363Test.cpp` — alias resolution
  (`actor`, `asset_path`), conflict refusal, diagnostics, nested schema in both
  `core.get_operation_schema` and `get_capabilities`.
- `Source/CortexLevel/Private/Tests/CortexLevelIssue363Test.cpp` — real level
  declarations (optional singular, item fields per command) and an end-to-end batched
  `delete_actor` using `items: [{actor: ...}]`.
- `MCP/tests/fixtures/capabilities_cache_full.json` — refreshed only the touched commands'
  `items.item_schema` and singular-param metadata; `sync_fallback.py --from-fixture`
  regenerated `_fallback_generated.py`.
