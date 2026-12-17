# Issue 442: asset hygiene — implementation plan

- **Design:** `Plugins/UnrealCortex/docs/plans/2026-12-17-issue442-asset-hygiene-design.md`
- **Issue:** https://github.com/etelyatn/UnrealCortex/issues/442
- **Branch:** `Plugins/UnrealCortex`, `feat/issue442-asset-hygiene`
- **Plan review:** independent reviewer (source-only) found 13 issues in the first plan and 4 more in
  the second pass; all verified against UE 5.8 source and resolved in the revised design/plan:
  1. strict asset resolution (no `ResolveLiteralAssetPath` package fallback for object-qualified input)
  2. `validate_assets(fix=true)` one-shot dispatch + bounded outcome (no post-fix `format_native_page`
     refusal/retry advice), `validate_assets` mutation vs read-only router split
  3. fixer-owned side effects disclosed (`FAutoSavingFixer` may prompt/save); capture
     `saved_packages` via `PackageSavedWithContextEvent` and `changed_packages` via
     `PackageMarkedDirtyEvent`
  4. redirector real outcomes: referenced redirectors refuse before mutation instead of blocking the
     modal `SFixupRedirectorsReport`; observe `deleted_packages`/`saved_packages`, use
     `referencer_packages` for preview
  5. redirector classification uses package-category registry query plus live `FReferencerFinder`
     referencer scan; in-memory scope predicate respects `recursive`
  6. exported `CORTEXCORE_API` redirector ops; migrate `CortexBPRenameTest.cpp` includes/calls
  7. direct reflected diff walker with per-leaf export-text fallback; canonical sorted sets/maps;
     no asset-wide fallback for benign serializer partial flags
  8. exact type-aware leaf equality (case-sensitive strings, exact int64, fixed-array `ArrayDim`)
  9. metadata storage-string representation (`GetStorageString`), explicit absent/empty tag as JSON
     `null`, registry query note
  10. resident redirectors respect `recursive=false`
  11. validation response built from input page slice; missing details are `result:"skipped"`; define
      `valid` independently; document `IsDataValid` short-circuit
  12. DataValidation dependency/plugin entry landed before the native Red test build; wrap validation
      calls in `FMessageLogScopedOverride(...).SuppressLoggingToOutputLog(true)`; correct settings
      field names (`bCaptureAssetLoadLogs`, `bCaptureLogsDuringValidation`)
  13. blueprint alias fixture entry gains `dry_run`; assert alias param parity before regenerating
      fallback/toolkit surface
  14. batch bypass: native handler refuses real fixes inside `FCortexCommandRouter::IsInBatch()`;
      Python batch routes refuse a `validate_assets(fix=true, dry_run=false)` step before dispatch;
      strict JSON boolean parsing for new bool params
  15. redirector referencer scan covers unsaved soft object paths (`FSoftObjectProperty`/
      `FSoftClassProperty`/`FSoftObjectPath` walk) plus hard/weak referencers, and keeps the
      writable-mount guard (`IsWritableMountedContentPath`)
  16. metadata staging refuses instanced/`FInstancedStruct` backing properties before
      `JsonToProperty` can allocate live sub-objects (including in `dry_run`)
  17. set/map canonical ordering uses a recursive exact typed comparator, not export-text sort keys
      (colliding float/double export text cannot make reversed insertion non-deterministic)
  18. loaded-object soft-reference scan also walks `UDataTable::GetRowMap()` rows via `GetRowStruct()`
      (unreflected row storage), with an unsaved-row referencer test proving preview classification
      and real-call refusal without deletion

## Changes

| File | Change |
|---|---|
| `Source/CortexCore/CortexCore.Build.cs` | Private dependency `DataValidation` |
| `UnrealCortex.uplugin` | Explicitly enable engine plugin `DataValidation` |
| `Source/CortexCore/Public/CortexRedirectorOps.h` + `Private/Operations/CortexRedirectorOps.cpp` | Exported (`CORTEXCORE_API`) `FCortexRedirectorOps::FixupRedirectors`: writable-mount guard, shared scope predicate, package-category registry referencers + live `FReferencerFinder` + loaded soft-path referencer scan, dry_run preview, refusal for referenced real fixup with `UNSUPPORTED_OPERATION`, force-delete unreferenced, observed deleted/saved packages |
| `Source/CortexCore/Private/Operations/CortexAssetHygieneOps.{h,cpp}` | Strict asset resolver; strict JSON bool parser; `ValidateAssets` (page slice, validation with per-asset details, message-log override, fix tokens/fix/dry_run/side-effect capture, re-validation, in-batch refusal), `GetAssetMetadata` (storage tags), `SetAssetMetadata` (instanced-property refusal, staged strict imports, writable tag rules, `AssetUpdateTags`), `DiffAsset` (reflected walker: structs/arrays/fixed ArrayDim/sets/maps canonical via `ComparePropertyValues`, exact leaf equality, DataTable rows, class-mismatch export-text map) |
| `Source/CortexCore/Private/CortexCoreCommandHandler.cpp` | Dispatch + `FCortexCommandInfo` declarations for `validate_assets`, `get_asset_metadata`, `set_asset_metadata`, `diff_asset`, `fixup_redirectors` (every accepted param declared; unknown params already refused) |
| `Source/CortexCore/Private/Tests/CortexAssetHygieneTestTypes.h` | Fixtures: `UDataAsset` subclass with writable `CPF_AssetRegistrySearchable` tag, `VisibleAnywhere` read-only searchable tag, nested struct, arrays, fixed array `int32 Fixed[3]`, `TSet<int32>`, `TMap<FName, int32>`, `int64`, `FString` title, `IsDataValid` override; DataTable row struct; delegate property fixture for export-text leaf; `UEditorValidatorBase` subclass emitting error with fix token; `UCortexAssetHygieneTestValidator` |
| `Source/CortexCore/Private/Tests/CortexAssetHygieneTest.cpp` | Tests: `Cortex.Core.AssetHygiene.ValidateAssets`, `.Metadata`, `.DiffAsset`, `.FixupRedirectors`, `.CommandDeclarations` (router via `FCortexCoreModule`; temp `/Game/Temp/AssetHygiene_<suffix>`; `ON_SCOPE_EXIT` cleanup; validator add/remove; expected diagnostics handled) |
| `Source/CortexBlueprint/Private/Operations/CortexBPRedirectorOps.{h,cpp}` | Deleted; moved to core |
| `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp` | `fixup_redirectors` dispatches to `FCortexRedirectorOps::FixupRedirectors`; declaration gains optional `dry_run` |
| `Source/CortexBlueprint/Private/Tests/CortexBPRenameTest.cpp` | Replace removed header include and `FCortexBPRedirectorOps::FixupRedirectors` calls with core ops |
| `Source/CortexBlueprint/Private/Tests/CortexBPMetadataTest.cpp` | `Cortex.Blueprint.AssetHygiene.Metadata`: create Blueprint via handler, call `core.get_asset_metadata`, assert `GeneratedClass`/`ParentClass` tags; cleanup via handler |
| `Source/CortexBlueprint/Private/Tests/CortexBPRedirectorTest.cpp` / `CortexBPMountedPathTest.cpp` | Keep compatibility assertions; add dry-run alias assertion |
| `MCP/src/cortex_mcp/tools/routers.py` | Add `("core","validate_assets")` to `NATIVE_LIMIT_COMMANDS`; add dedicated real-fix branch using `send_command_once`, cursor refusal, `UECommandNotDispatchedError`/`ConnectionError` envelopes, `format_validate_assets_fix_outcome`; add batch pre-dispatch refusal for a real-fix step (normalized command names `validate_assets` / `core.validate_assets`, strict `fix is True and dry_run is not True`) |
| `MCP/src/cortex_mcp/response.py` | `format_validate_assets_fix_outcome`: bounded outcome preserving fixed_count/changed_packages/saved_packages/applied_fixes, never suggests retry; oversize read-only pages remain complete-or-refuse |
| `MCP/tests/fixtures/capabilities_cache_full.json` | Five new core command declarations/params + `dry_run` on blueprint `fixup_redirectors` (targeted edit; do not copy live-only `anim`); release commit bumps `plugin_version` |
| `MCP/src/cortex_mcp/_fallback_generated.py` | Regenerate from fixture via `scripts/sync_fallback.py --from-fixture` |
| `MCP/tests/test_asset_hygiene.py` | Offline assertions: fixture entries/param parity (core + blueprint alias), `NATIVE_LIMIT_COMMANDS`, read-only native limit forwarding/refusal, real-fix one-shot dispatch (not sent retry on not-dispatched; `UNKNOWN_OUTCOME` on lost response; bounded outcome preserves applied fields), oversized read-only page refusal, batch pre-dispatch refusal of real fix |
| `MCP/tests/test_capabilities.py` | Update pinned fixture version assertion in release commit |
| `docs/systems/cortex-core.md`, `docs/systems/INDEX.md` | Document new neutral commands and redirector promotion/refusal |
| `docs/systems/cortex-blueprint.md` if it lists `fixup_redirectors` | Note alias delegates to core and gains `dry_run` |
| `Plugins/UnrealCortex/docs/verification/2026-12-17-issue442.md` | Verification report: acceptance ledger, commands/results, limits, reviewer findings |
| `cortex-toolkit/resources/mcp-tool-reference.md`, `cortex-toolkit/tests/fixtures/cortex-mcp-surface.json` | Document new core commands, `dry_run`, redirector refusal; re-pin surface fixture; toolkit version bump |
| `UnrealCortex.uplugin`, `README.md`, `MCP/pyproject.toml`, `MCP/uv.lock` | Patch bump plugin `0.4.108 -> 0.4.109` (Version 129 -> 130), MCP `0.2.101 -> 0.2.102` in a separate release commit |

## Ordered steps (TDD)

1. **Dependency first:** add `DataValidation` private dependency + `.uplugin` plugin entry so the test
   fixture header (`EditorValidatorBase`) builds (finding 12).
2. **Red (native):** add `CortexAssetHygieneTestTypes.h` + `CortexAssetHygieneTest.cpp` and
   `CortexBPMetadataTest.cpp` (fixtures + assertions against not-yet-registered commands). Build; run
   targeted tests and confirm failures are missing commands/behavior, not compile/typo errors.
3. **Red (Python):** add `MCP/tests/test_asset_hygiene.py`; run focused pytest and confirm failures.
4. **Green (core):** implement `CortexRedirectorOps` and `CortexAssetHygieneOps`; wire handler
   dispatch/declarations; migrate Blueprint `fixup_redirectors` + `CortexBPRenameTest.cpp`; delete old
   Blueprint ops. Build; run targeted native tests; fix until green with zero warnings. Verify:
   - `Cortex.Core.AssetHygiene.ValidateAssets` (folder errors/warnings from `IsDataValid` + registered
     validator, paging/refusals, dry-run preview no mutation, fix applies token + reports
     `fixed`/`applied_fixes`/`changed_packages`/`saved_packages`, revalidation valid, skipped row
     behavior if feasible)
   - `Cortex.Core.AssetHygiene.Metadata` (DataTable `RowStructure`; writable tag get/set/dry-run/
     save+reload persistence; read-only tag `PROPERTY_NOT_EDITABLE` with reason; unknown tag; missing
     asset; strict path typo refusal)
   - `Cortex.Core.AssetHygiene.DiffAsset` (nested paths/values, identical same:true, summary omits
     values, case-only string change detected, int64 precision change detected, fixed-array index 2
     change, set/map insertion-order equality, DataTable rows, class-mismatch export_text, delegate
     leaf export text, strict missing/tpyo refusal)
   - `Cortex.Core.AssetHygiene.FixupRedirectors` (dry-run summary with referencer package, no mutation
     or dirt; real unreferenced delete + `deleted_packages` + file gone; referenced real refusal before
     mutation for a saved referencer, an unsaved loaded soft referencer, and an unsaved DataTable row
     soft referencer; resident child redirector excluded by `recursive:false`; `/Engine` refusal)
   - `Cortex.Blueprint.AssetHygiene.Metadata`, `Cortex.Blueprint.Redirectors.Fixup`,
     `Cortex.Blueprint.MountedPaths.RedirectorFixup`, `Cortex.Blueprint.Rename` (migrated)
5. **Green (MCP):** update fixture entries (core + blueprint `dry_run`), regenerate fallback via
   `scripts/sync_fallback.py --from-fixture`; implement router/response changes; run focused Python
   tests (`test_asset_hygiene.py`, `test_capabilities.py`, `test_capability_index.py`,
   `test_pagination_contract.py`, `test_tool_listing_contract.py`, `test_tool_surface_budget.py`,
   `test_routers.py`, `test_capabilities_contract.py`) and `sync_fallback.py --from-fixture --check`.
6. **Native regression:** run `Cortex.Core+` (raise `-Timeout`), affected Blueprint tests/suite,
   Clang syntax gate on changed plugin C++ (`python cli/clang/clang-syntax-check.py`); add
   `CortexEngineCompat`/preprocessor guards only if 5.6/5.7 source compatibility requires them
   (report 5.6/5.7 as unverified).
7. **Docs + toolkit:** update parent `docs/systems/cortex-core.md`, `INDEX.md`, `cortex-blueprint.md`
   if needed, plugin verification report; update toolkit `mcp-tool-reference.md`, re-pin
   `cortex-mcp-surface.json`; run toolkit `sync-cortex-mcp-surface.py --check`,
   `test_cortex_tool_names.py`, `test-skill-taxonomy.sh`, ad-hoc version parity check.
8. **Release/commit:** separate patch-bump commits in plugin (`UnrealCortex.uplugin`, `README.md`,
   `MCP/pyproject.toml`, `MCP/uv.lock`, fixture `plugin_version`, `test_capabilities.py`) and toolkit
   manifests; rerun affected assertions. Independent candidate review (source-backed findings), fix,
   refresh affected evidence; PR, checks, merge, reconcile issue labels/state, clean branches, update
   parent gitlinks/docs in separate scoped commits.

## Verification matrix

| Acceptance criterion | Minimal proof |
|---|---|
| `validate_assets` on a folder returns per-asset errors/warnings from engine (`IsDataValid`) and project (`UEditorValidatorBase`) validators, paged within budget | `Cortex.Core.AssetHygiene.ValidateAssets`: folder fixture with valid, engine-invalid and project-invalid assets; assertions on errors/warnings + `total`/`offset`/`limit`/`returned_count`/`has_more`, page slices and refusals (`limit > 200`, `limit < 1`, missing asset, both/neither scope, typo object path) |
| `validate_assets(fix=true)` resolves a fixable validation error and reports what changed | Same test: `fix:true, dry_run:true` reports planned fixes without mutation; `fix:true` applies the test validator's `FFixToken`, asset property becomes fixed, `fixed`/`applied_fixes`/`changed_packages` populated, re-validation returns valid; `dry_run` leaves package clean; Python one-shot/bounded-outcome tests |
| `get_asset_metadata` shows DataTable `RowStructure` and Blueprint generated/parent tags | `Cortex.Core.AssetHygiene.Metadata` DataTable assertion; `Cortex.Blueprint.AssetHygiene.Metadata` Blueprint `GeneratedClass`/`ParentClass` assertion |
| `set_asset_metadata` on a writable tag persists through save and refuses a read-only tag with reason | `Cortex.Core.AssetHygiene.Metadata`: writable `AssetRegistrySearchable` `TagLabel` set -> immediate storage tag readback -> `core.save_asset` -> reload/get still changed; `dry_run` unchanged; `ReadOnlyMeta` (`VisibleAnywhere`/EditConst) and DataTable `RowStructure` refused with `PROPERTY_NOT_EDITABLE` + reason; unknown tag `INVALID_FIELD`; missing/typo asset `ASSET_NOT_FOUND` |
| `diff_asset` between two DataAssets returns changed property paths/values; identical assets are `same:true` with no changes | `Cortex.Core.AssetHygiene.DiffAsset`: differing DataAssets -> changed nested/fixed-array paths with old/new; identical pair and self-diff -> same:true, empty; summary omits values; case/int64 tests; set/map order equality and colliding-export-text key ordering; DataTable mode; class mismatch export_text; delegate leaf; missing/typo refusal |
| `fixup_redirectors` works from neutral asset command with dry-run summary | `Cortex.Core.AssetHygiene.FixupRedirectors`: dry_run counts/referencer packages, no mutation/dirt; real unreferenced delete + `deleted_packages` + file gone; referenced real refuses before mutation for saved, unsaved-soft, and unsaved-DataTable-row referencers; resident child excluded by `recursive:false`; `/Engine` refused; Blueprint compatibility tests pass |
| MCP surface/contract parity | Fixture contains exact five core commands/params + blueprint alias `dry_run`; fallback regenerated/check; native-limit and one-shot/bounded-outcome tests; focused Python tests; toolkit surface check |
| Zero-warning / portability | `Cortex.Core+`, affected Blueprint tests, Clang syntax gate output |

## Risks / refusals

- **Referenced redirector real fixup is refused.** Engine `IAssetTools::FixupReferencers` opens the
  modal `SFixupRedirectorsReport::ShowModalDialog` unconditionally and blocks the Game Thread/MCP
  caller. `core.fixup_redirectors`/`blueprint.fixup_redirectors` refuse referenced real fixup before
  mutation with `UNSUPPORTED_OPERATION`; `dry_run` reports the classification/referencer packages.
- **Fixer-owned side effects.** `IFixer::ApplyFix` may auto-save/prompt (engine `FAutoSavingFixer`);
  the command cannot forbid it. `changed_packages`/`saved_packages` report observed events; tests use
  a non-saving fixer. Other projects' auto-saving fixers may still raise editor dialogs.
- **Validation output-log mirroring.** Suppressed with `FMessageLogScopedOverride`; validation
  messages are still populated in `FValidateAssetsDetails`. If the override API differs on UE 5.6/5.7,
  guard it in `CortexEngineCompat` and report 5.6/5.7 unverified (sandbox host is UE 5.8).
- **UE 5.8 APIs.** `EAssetRegistryTagsCaller::FullUpdate`, `IAssetRegistry::AssetUpdateTags`,
  `FFixToken`/`IFixer`, `UEditorValidatorSubsystem::ValidateAssetsWithSettings`,
  `FReferencerFinder`, `PackageSavedWithContextEvent` verified in UE 5.8 headers. 5.6/5.7 source
  compatibility is not verified in this sandbox.
- **Validation message attribution.** `FValidateAssetsDetails` has no validator field per message;
  response omits `validator` rather than guessing.
- **Strict path resolution.** Object-qualified paths never fall back to another asset in the package;
  package-only paths refuse when a package contains multiple assets.
