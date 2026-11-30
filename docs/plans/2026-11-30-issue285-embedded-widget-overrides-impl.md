# Issue 285 implementation plan

**Goal:** deliver every item of [UnrealCortex#285](https://github.com/etelyatn/UnrealCortex/issues/285) per
`2026-11-30-issue285-embedded-widget-overrides-design.md` (the spec; read it first).

**Execution:** inline TDD on branch `fix/285-embedded-widget-overrides`, tests first (one RED build records all
failures), then implementation (one GREEN build), then evidence, docs, version bump, review, PR and merge.

## Global constraints

- UE 5.8, Epic coding standard. Game thread only. Writes that change values get `FScopedTransaction`.
- New params declared in `GetSupportedCommands`; the router rejects undeclared params.
- Tests drive the public command route (handler/router JSON). New test paths are siblings, never children of an
  existing leaf test. Helpers are unity-build safe (unique names, no file-scope `using namespace`).
- No cross-module dependency: CortexCore gets the observer interface/factory only; CortexBlueprint binds the factory.

## Tasks and tests

| Task | Files | Test |
|---|---|---|
| 1. `umg.get_tree` null children | `CortexUMGUtils.h` (`CountWidgets`), `CortexUMGWidgetTreeOps.cpp` (`GetTree`, `BuildWidgetTreeJson`) | `Cortex.UMG.GetTree.NullChild` |
| 2. Embedded value readers null children | `CortexUMGEmbeddedValueOps.cpp` | `Cortex.UMG.EmbeddedWidgetValues.NullChild`, `Cortex.UMG.EmbeddedWidgetDiff.NullChild` |
| 3. Stale/missing template report | `CortexBPEmbeddedTemplates.{h,cpp}` | `Cortex.Blueprint.EmbeddedTemplates.StaleOwners`, `.NullTemplate` |
| 4. Rename report/persist | `CortexBPRenameMemberOps.cpp`, `CortexBPCommandHandler.cpp` | `Cortex.Blueprint.RenameMember.EmbeddedOverrides`, `.EmbeddedOverridesPersist` |
| 5. Core reload observer API | `CortexCoreDelegates.h`, `CortexCoreModule.{h,cpp}`, `CortexAssetOps.cpp` | `Cortex.Core.Asset.ReloadAsset.ObserverReport` |
| 6. Blueprint reload observer | `CortexBlueprintModule.cpp`, new `Operations/CortexBPEmbeddedReloadObserver.{h,cpp}` | `Cortex.Blueprint.EmbeddedTemplates.ReloadObserverNull`, `.ReloadRoute` |

## Task details

### 1. `get_tree`
- `CortexUMGUtils::CountWidgets(nullptr)` returns 1 so a null slot is a node; `GetTree` passes `RootWidget ? CountWidgets(RootWidget) : 0`.
- `BuildWidgetTreeJson` child loop: a null `Panel->GetChildAt(i)` adds `{name: null, null: true, slot_index: i}` and consumes/increments the same budget as a real child.

### 2. Embedded readers
- Add `CollectNullPanelChildren(UWidget* Parent, TArray<FNullChild>& Out)` (recursive, records parent name + slot index).
- `GetEmbeddedWidgetValues`: instances (existing) then null entries; `widget_count` includes both, `null_count` added.
- `GetEmbeddedWidgetDiff`: same; null entries have `difference_count: 0`, `differences: []`, `null: true`.

### 3. `ReportInto`
- Compare `Before.FollowsDefault` keys with the post-mutation `CollectInstances` keys; a missing key becomes an `embedded_instances` entry with `null: true`, `properties: []`, `resynced: false`.
- Add `embedded_stale_owners` (unique, sorted) and `embedded_instruction`; append the instruction to `OutWarnings`. Resynced entries produce nothing.

### 4. `rename_member`
- In `BuildPlan`, for `kind: variable`, `FCortexBPEmbeddedTemplates::Capture(Blueprint)` and keep overrides whose property is the old name and outer is not the target. Store `{OuterPath, WidgetName, Property}` in `FPlan`.
- `FPlan::AppendTo` adds `embedded_instance_overrides` and `embedded_stale_owners`; it never sets an instruction (blocked/failed responses report only the plan). The dry run sets an instruction that suggests `persist_embedded:true, save:true`; a successful apply without the opt-in sets an instruction naming the owners to save (a rerun cannot work: the old name is gone); a successful persist removes the instruction.
- New optional `persist_embedded` (default false); refused with `compile:false`. Dry run reports `embedded_persist_pending` only. Apply: after the guarded success, mark each listed outer with `FBlueprintEditorUtils::MarkBlueprintAsModified`; with `save:true` save each with `FCortexBPAssetOps::Save`, report `embedded_saved_assets`, and warn on a failed save. On success set `embedded_persisted: true` and drop the pending instruction.

### 5. Core observer
- `FCortexCoreDelegates.h`: `FCortexAssetReloadObserver` (`CaptureBeforeReload`, `BuildAfterReloadReport`) and `FOnCortexCreateAssetReloadObserver`.
- `FCortexCoreModule`: set/clear/create factory (single binding, checked).
- `FCortexAssetOps::ReloadAsset`: create the observer before capture, call `CaptureBeforeReload` for the asset object paths actually reloaded (not dry run), and after reload merge `owners` into matching result entries as `embedded_owners`, add top-level `embedded_instruction` when any owner is null, and append a warning.

### 6. Blueprint observer
- New `FCortexBPEmbeddedReloadObserver : public FCortexAssetReloadObserver`; `Create` static bound in `FCortexBlueprintModule::StartupModule` (cleared on shutdown).
- Capture: for each reloaded asset, `FindObject<UBlueprint>` → `Capture` → record every instance key `{reloaded asset, outer path, widget name}`.
- Report: resolve each outer, find the widget by name; a missing/null widget becomes `{reloaded_asset, asset_path, widget_name, null: true}`; sort and count.

## Integration (controller)

1. RED build + run the table; GREEN build + run `Cortex.Blueprint+`, `Cortex.UMG+`, `Cortex.Core+`.
   - Known pre-existing red on `main`: `Cortex.Core.Capabilities.Snapshot` compares live `level.spawn_actor`
     (10 params, `world` added by #266) against `MCP/tests/fixtures/mcp_tool_signature_snapshot.json` (9). Unrelated to
     issue 285; the task's own Core test is green.
2. Regenerate `MCP/tests/fixtures/capabilities_cache_full.json` from the live editor and `_fallback_generated.py`; run the Python non-e2e suite.
3. Docs (design, impl, verification, system docs), patch version bump to 0.4.34, Clang syntax gate, live MCP smoke.
4. Independent review, fixes, PR, merge, cleanup.
