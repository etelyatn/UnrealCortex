# Issue 363: batch item target contract

Date: 2026-12-11
Issue: https://github.com/etelyatn/UnrealCortex/issues/363
Status: Implemented, pending review/merge

## Scope

`level.delete_actor`, `duplicate_actor`, `rename_actor`, `attach_actor`, `detach_actor`,
`set_tags`, `set_folder` and `set_component_property` (plus the other `FCortexBatchMutation`
consumers in Core and Blueprint) accept `items: []`, but each item required a literal
`target` key while the single-target form uses `actor`/`asset_path`. The advertised schema
showed `items` as `type: array` with no nested shape and a flat singular param marked
`required`, so the natural `items: [{actor: ...}]` and `items: [{asset_path: ...}]` calls
failed with `Each batch item must include target`.

## Decisions

1. **The singular key is the item alias.** `FCortexBatchMutation::ParseRequest` reads
   `target` first, then the command's declared single-target field (`SingleTargetField`,
   e.g. `actor`/`asset_path`). The alias is excluded from per-item params exactly like
   `target`. When both keys are non-empty and differ, the item is refused with
   `INVALID_FIELD`; equal values are accepted. A present key that is not a JSON string is
   refused instead of being treated as absent, so a malformed value can never silently
   fall through to the other key. This keeps one accepted vocabulary without renaming the
   public single-target param.
2. **Refusals state the required shape.** Non-object and missing-target errors name both
   `target` and the alias, and point to `core.get_operation_schema` for the full item shape.
3. **The contract is structured, not prose.** `FCortexCommandInfo::OptionalBatchItems`
   now records the command's per-item fields (`BatchItemParams`) and alias
   (`BatchTargetAlias`). `FCortexCommandInfo::BuildParamJson` emits, for the `items` param:
   `item_schema: {type: object, fields: [{name, type, required, description}, ...]}` with
   `target` (required), the declared command fields, and `expected_fingerprint` (optional).
   Both `core.get_operation_schema` and `get_capabilities` use the same serializer, so the
   live contract and the cache cannot drift.
4. **Batch-capable singular params are optional in the declaration.** `actor`/`asset_path`
   next to `items` is documented as required only in single-target mode, matching the
   handler behavior and the issue-339 `blueprint.compile`/`save` precedent. Requiredness
   in the declaration is metadata; no `StrictParams()` command is affected.
5. **Item field requiredness is per item.** Required fields are the ones the single-target
   handler requires for that object (e.g. `label` for `rename_actor`, `parent` for
   `attach_actor`); optional fields mirror the single-target defaults. `world` and
   `resync_embedded` are honored from an item's params by the existing batch handlers but are
   deliberately not advertised as item fields; `blueprint_path` is overwritten by the item
   target and is top-level-only. The item schema lists only the fields a batch caller sets
   alongside the target.

## Out of scope

- Renaming the flat `actor`/`asset_path` params to `target`; the alias keeps existing
  callers and toolkit recipes valid.
- `data.export_bulk`'s `items` array (a different typed export contract, not
  `FCortexBatchMutation`).
- Per-item schema for non-batch arrays.
- Changing batch preflight/commit/transaction semantics.
