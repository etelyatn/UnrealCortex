# Issue 286 design: `set_class_defaults` save default and `saved` reporting

**Request:** [UnrealCortex#286](https://github.com/etelyatn/UnrealCortex/issues/286) (reported on 0.4.31, macOS,
during a Widget Blueprint migration): `blueprint.set_class_defaults` saved the asset in some calls without a save flag,
left it unsaved (dirty) in others with the same parameter shape, and the response did not say whether it was saved.
Expected: one documented default (not saved unless asked) and `saved` in every response.

## Root cause

Reproduced on 0.4.34 (Windows, live editor, no `save` flag):

| Call | Before the fix |
|---|---|
| Valid properties | Package written to disk, `saved: true` (`save` defaulted to `true`, unlike every other Cortex mutation) |
| One property refused (type mismatch, unknown property, EditInstanceOnly, unresolved component) | Values rolled back, but `CDO->Modify()`/`PostEditChangeProperty` had already dirtied the package: nothing saved, package left dirty, error response without `saved` |
| Batch `items` with a refused item | Same dirty package; the `per_item` entry had no `saved` |

So "same shape, different persistence" was the success path (auto-save) versus the refusal path (rollback that still
dirtied the package), and only the success data reported `saved`.

## Decision

- `save` defaults to `false` (the Cortex mutation convention and the issue's expectation). `compile` keeps its `true`
  default. The schema documents both defaults.
- Every response reports `saved`:
  - success data: `saved` (unchanged; `false` unless `save: true` and the package save succeeded);
  - batch: every `per_item` entry carries `saved` (from its data, `false` for a refused or unwritten item);
  - refusals: `details.saved: false` — single-target and fingerprint-guarded refusals, a malformed batch, and the
    blocked-asset guard (`Asset is blocked after failed recovery`, shared by every mutating Blueprint command).
- A refused request leaves the package exactly as clean or dirty as it was: the rollback restores the values (existing
  journal/snapshot) and the package dirty flag captured before `CDO->Modify()`. If any value cannot be restored, the
  package stays dirty (the same rule as `CortexBPGuardedRun`), so a half-restored default object is never shown as clean.

## Non-goals

- `cleanup_migration` keeps its `save: true` default (not part of this request).
- Batch top-level `save` is not introduced; items carry their own `save` as before.
- The refused request's transaction entry is not removed (pre-existing; the rollback restores the recorded state).
