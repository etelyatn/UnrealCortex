# Issue 285 design: embedded widget rename persistence and stale/null reporting

**Request:** [UnrealCortex#285](https://github.com/etelyatn/UnrealCortex/issues/285), follow-up to the #274 embedded-template
work (shipped 0.4.31): four failures from a Widget Blueprint to C++ migration. Triage against `main` 0.4.33
(`b8ff85f2`): every item is still open. The existing `embedded_instances` report names stale templates but gives no
ownership/instruction, rename reports nothing for instance overrides, and both readers hide a null slot while their
counts include it.

## Decisions

### 1. `blueprint.rename_member`: report and optionally persist embedded instance overrides

A Widget Blueprint variable is an instance-editable property of the generated class. A template embedded in another
Widget Blueprint can hold a serialized override under the variable name. `FBlueprintEditorUtils::RenameMemberVariable`
renames the property at the next compile; delta reinstancing keeps the loaded template values in memory, but the outer
packages are not dirtied, so the saved package still carries the old property name. A fresh Editor process drops the
now-unknown tag and the template falls back to the class default.

- New optional `persist_embedded` (boolean, default false). The dependent scan the rename already performs loads every
  Asset Registry referencer, so loaded outers are complete for disk assets; a referencer that could not be inspected
  already refuses the rename.
- The plan captures, before the rename, the loaded templates of the target class whose tracked property equals the old
  variable name and differs from the class default (`FCortexBPEmbeddedTemplates::Capture`). Only those templates are
  reported: an override of another member is unaffected.
- Every response (dry run and apply) gains `embedded_instance_overrides`
  `[{asset_path, widget_name, property}]` (property is the old name) and `embedded_stale_owners`
  `[{asset_path, widget_names}]` sorted by path/name.
- Without `persist_embedded` the dry run carries `embedded_instruction` suggesting
  `persist_embedded: true, save: true`; a successful apply carries an instruction naming the owners to save before the
  Editor restarts (a rerun of the rename is impossible because the old name is gone). Blocked or failed runs report the
  overrides/owners but no instruction. Dry run never mutates or dirties.
- With `persist_embedded: true` (apply only) every listed outer is `Modify()`d and marked modified so saving writes the
  override under the new name; `save: true` also saves them with `FCortexBPAssetOps::Save` and reports
  `embedded_saved_assets`. A failed save is a warning and leaves the package dirty. `persist_embedded` on a dry run only
  reports `embedded_persist_pending: true`.

### 2. Stale or null embedded templates are reported with owners and an instruction

`blueprint.reparent` and `blueprint.set_class_defaults` already list `embedded_instances`; an entry with
`resynced: false` was silent about consequences. `FCortexBPEmbeddedTemplates::ReportInto` now adds:

- `embedded_stale_owners`: the unique outer assets of entries that remain stale (`resynced:false`), each with
  `asset_path`, `widget_names`, and `null_widget_names` (instances that were captured before the mutation and no longer
  resolve to a live template of the class afterwards, e.g. a slot whose content was nulled by reinstancing).
- Missing instances are also listed in `embedded_instances` as `{asset_path, widget_name, properties: [], resynced:
  false, null: true}`.
- `embedded_instruction` when anything is stale or null: resync the stale values (`resync_embedded:true`) and do not
  compile, save, or runtime-check the listed owners until then; a null embedded child can only be discarded with a fresh
  Editor process. The same sentence is appended to `Result.Warnings` so warning-only clients see it.
- Resynced entries add no instruction and no warning. A resync cannot repair a null instance; when one is present the
  instruction names the fresh-process requirement.

### 3. `core.reload_asset` reports loaded owners whose embedded child became null

`core.reload_asset` replaces the reloaded Widget Blueprint's generated class; a loaded outer's template can lose its
object (the panel slot's `Content` becomes null), and compiling or saving that outer in the session is misleading. Core
must not link UMG to inspect widget trees.

- New core extension `FCortexAssetReloadObserver` (public in `CortexCoreDelegates.h`) with
  `CaptureBeforeReload(const TArray<FString>& AssetObjectPaths)` and `BuildAfterReloadReport()`. `FCortexCoreModule`
  exposes a single factory (`SetAssetReloadObserverFactory` / `ClearAssetReloadObserverFactory`), bound by
  CortexBlueprint at startup like the existing serialization handler.
- `FCortexAssetOps::ReloadAsset` creates the observer for a non-dry-run reload, captures the assets whose packages are
  actually reloaded before `UPackageTools::ReloadPackages`, and merges its report after: per result entry
  `embedded_owners: [{asset_path, widget_name, null: true}]` (outer asset path + template name), a top-level
  `embedded_instruction`, and a `Result.Warnings` entry.
- The Blueprint observer captures every loaded template of each reloaded Widget Blueprint's generated class by outer path
  and widget name (`FCortexBPEmbeddedTemplates::Capture` keys), then resolves outer + widget after the reload. A missing
  or null widget is reported; a live widget is not. Non-Blueprint or non-Widget assets produce no entries.
- Captured owners are read-only: the observer never loads, dirties, or saves an outer.

### 4. Tree and embedded-value readers list null children

- `umg.get_tree`: every panel slot is listed. A null `Content` becomes `{name: null, null: true, slot_index: N}`;
  `child_count` already counts it, and `total_widgets` / `returned_widgets` now include it. `CountWidgets` counts a null
  slot (with a null-root guard in `GetTree`). The node budget treats a null entry like any returned node.
- `umg.get_embedded_widget_values` and `umg.get_embedded_widget_diff` walk the designer tree themselves. A null embedded
  child is listed as `{widget_name: null, null: true, parent: <name>, slot_index: N}`; `widget_count` includes it and
  `null_count` reports how many. A null entry has no properties/differences. `widget_name` filtering of a real widget is
  unchanged; a null slot cannot be addressed by name.
- Null entries are sorted after named entries by parent name and slot index.

## Non-goals

- No automatic save of outer assets without a request; no silent value rewrite.
- No new CortexCore → UMG dependency and no per-domain command calls from core.
- Null slots carry no class attribution (the object is gone); the readers report parent and slot index only.
- `blueprint.adopt_native_member` keeps its existing instance-value acknowledgement and report.

## Acceptance ledger

| Request/criterion | Evidence route | Test | Exit |
|---|---|---|---|
| Rename reports every loaded dependent holding an old-name instance override | live handler JSON, dry run and apply | `Cortex.Blueprint.RenameMember.EmbeddedOverrides` | overrides list only the overriding template; owners + instruction present; no dirty on dry run |
| Rename either rewrites/saves on request or returns follow-up | `persist_embedded` + save, reload from disk | `Cortex.Blueprint.RenameMember.EmbeddedOverridesPersist` | saved outer reloads with the override under the new name; without opt-in the instruction warns |
| Reparent/class-default commands state stale owners and consequences | handler JSON | `Cortex.Blueprint.EmbeddedTemplates.StaleOwners` | `embedded_stale_owners` + `embedded_instruction`, resynced entries silent |
| Null embedded templates are reported with fresh-process advice | reparent with a post-run nulled slot | `Cortex.Blueprint.EmbeddedTemplates.NullTemplate` | `null: true` entry, owner list, instruction, warning |
| Reload observer detects a null embedded child | direct observer capture → null → report | `Cortex.Blueprint.EmbeddedTemplates.ReloadObserverNull` | one owner, `null: true`, `null_count` 1; live capture reports nothing |
| `core.reload_asset` merges the observer report and never claims a live owner | fake observer + real reload route | `Cortex.Core.Asset.ReloadAsset.ObserverReport`, `Cortex.Blueprint.EmbeddedTemplates.ReloadRoute` | per-entry `embedded_owners` + instruction/warning; real route reports no owners when every template stayed live |
| `umg.get_tree` lists a null child | handler JSON | `Cortex.UMG.GetTree.NullChild` | `null:true` child, `total_widgets`/`returned_widgets` include it |
| Embedded readers list a null child | handler JSON | `Cortex.UMG.EmbeddedWidgetValues.NullChild`, `Cortex.UMG.EmbeddedWidgetDiff.NullChild` | null entry, `widget_count`/`null_count` include it |

## Shared contracts and generated artifacts

- New params/commands are declared in `GetSupportedCommands`; the router rejects undeclared params.
- `MCP/tests/fixtures/capabilities_cache_full.json` and `_fallback_generated.py` refresh at integration.
- System docs (`CortexSandbox/docs/systems/`) update at integration; verification lands in
  `docs/verification/2026-11-30-issue285.md`.
