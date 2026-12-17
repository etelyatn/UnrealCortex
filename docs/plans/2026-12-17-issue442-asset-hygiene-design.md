# Issue 442: asset hygiene — validation, registry metadata/tags, structured diff, neutral redirector fixup — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/442
Owner: UnrealCortex — `CortexCore` (new asset-hygiene operations) and `CortexBlueprint` (compatibility alias)
Related docs: `docs/systems/cortex-core.md`, `cortex-toolkit/resources/mcp-tool-reference.md`

## Problem

Cortex has the start of an asset-hygiene surface (`core.list_redirectors`,
`blueprint.fixup_redirectors`, blueprint snapshots/compare, fingerprints) but an agent cannot:

- run the editor's Data Validation subsystem (`UEditorValidatorSubsystem::ValidateAssetsWithSettings`)
  over assets or a content folder, including project-defined `UEditorValidatorBase` validators and
  fix tokens attached to validation messages;
- read or write the Asset Registry tags the editor actually holds for an asset;
- get a deterministic structured property diff between two assets;
- run redirector fixup from a neutral `core` command with a dry-run preview.

## Current source evidence (UE 5.8)

- `UEditorValidatorSubsystem::ValidateAssetsWithSettings(const TArray<FAssetData>&, const FValidateAssetsSettings&, FValidateAssetsResults&)`
  lives in the enabled-by-default `DataValidation` editor plugin. With `bCollectPerAssetDetails=true`
  it fills `FValidateAssetsResults::AssetsDetails` keyed by object path; each `FValidateAssetsDetails`
  carries `Result`, `ValidationErrors`, `ValidationWarnings`, and `ValidationMessages`
  (`TArray<TSharedRef<FTokenizedMessage>>`). `SplitIssues` fills all three from the same issues.
  Assets skipped by the subsystem (excluded directories, `PKG_Cooked`) get no details entry; an
  `IsDataValid` `Invalid` result short-circuits project validators for that asset
  (`EditorValidatorSubsystem.cpp:655-665`).
- Validation fixes are `FFixToken` tokens inside `ValidationMessages` (`Misc/DataValidation/Fixer.h`,
  `Logging/TokenizedMessage.h`): a fix token carries a shared `IFixer` plus fix index;
  `GetFixer()->GetApplicability(FixIndex)` returns `CanBeApplied` / `Applied` / `DidNotApply`, and
  `ApplyFix(FixIndex)` returns `FFixResult { bIsSuccess, Message }`. The Message Log UI applies fixes
  by iterating message tokens and calling those methods (`SMessageLogMessageListRow.cpp:431-475`).
  `IFixer::ApplyFix` has no no-save/no-UI contract: UE's `FAutoSavingFixer` fixes and then calls
  `FEditorFileUtils::PromptForCheckoutAndSave` (`DataValidationFixers.cpp:93-113`).
- `FValidateAssetsDetails` has no per-message validator identity. Validators append their class name
  to `AssetFails`/`AssetWarning` text, but `Context.AddError`/`AddMessage` carry no validator field.
- Validation message logging mirrors messages into the Output Log during `FMessageLog::Flush` unless
  a `FMessageLogScopedOverride` suppresses it (`Logging/MessageLog.h:164-183`,
  `MessageLog.cpp:267-336`). `FMessageLogScopedOverride(UE::DataValidation::MessageLogName).SuppressLoggingToOutputLog(true)`
  suppresses mirroring without changing the collected `FValidateAssetsDetails`.
- Asset registry tags are read from `FAssetData::TagsAndValues` (`FAssetDataTagMapSharedView::ForEach`
  yields `(FName, FAssetTagValueRef)`). `FAssetTagValueRef::GetStorageString()` returns the stored
  value; `AsString()` localizes complex text (`AssetDataTagMap.cpp:1882-1885`). `GetTagByObjectPath`
  for a loaded object may recompute tags through `FAssetData(UObject*, AssetRegistryQuery)` while
  `AssetUpdateTags(Object, FullUpdate)` writes the full-update tag set into the in-memory registry
  (`AssetRegistry.cpp:2791-2818,4513-4526`). Empty tag values are omitted from the tag map
  (`Obj.cpp:2583-2597`).
- `UObject::GetAssetRegistryTags(FAssetRegistryTagsContext)` emits:
  - every `CPF_AssetRegistrySearchable` UPROPERTY on the class/sparse class data, with the property
    name as the tag name and the property's export text as the value (`Obj.cpp`
    `GetAssetRegistryTagsFromSearchableProperties` / `GetAssetRegistryTagFromProperty`);
  - class-specific tags, e.g. `UDataTable` adds `RowStructure`, `UBlueprint` adds
    `GeneratedClass`, `ParentClass`, `NativeParentClass` plus `BlueprintDescription`,
    `BlueprintCategory`, `BlueprintDisplayName` from its `EditAnywhere` `FString` properties
    (`Blueprint.cpp:1079-1094`).
- `ResolveLiteralAssetPath` (`CortexAssetOps.cpp:149-175`) falls back to the first asset in the
  package when an object-qualified lookup misses; editing commands must not use that fallback.
- `FReferenceFinder::GetAllReferencers` (`UObject/ReferencerFinder.h`) finds live in-memory
  referencers; `IAssetRegistry::GetReferencers` only reports on-disk references
  (`IAssetRegistry.h:570-601`). `FReferencerFinder` supports `SkipInnerReferences` and
  `SkipWeakReferences`.
- `CortexBlueprint/Operations/CortexBPRedirectorOps.cpp` owns redirector fixup today. It scans
  registry plus in-memory `UObjectRedirector`s, force-deletes unreferenced redirectors, and calls
  `IAssetTools::FixupReferencers(..., false, DeleteFixedUpRedirectors)` for referenced ones.
  `FixupReferencers` returns `void`, can refuse/skip locked or failed packages, and always opens the
  modal `SFixupRedirectorsReport::ShowModalDialog` (`AssetFixUpRedirectors.cpp:938-951`), which blocks
  the Game Thread and an MCP caller. Its in-memory iterator also ignores `recursive=false`.
- `UPackage::PackageMarkedDirtyEvent` and `UPackage::PackageSavedWithContextEvent` report packages
  marked dirty / saved during a call (`UObject/Package.h:269,288`).
- `FJsonValue::CompareEqual` compares strings case-insensitively (`JsonValue.cpp:265-269`) and the
  serializer converts `int64` to `double` (`CortexSerializer.cpp:1985-1988`), and its struct walker
  visits only index 0 of a fixed array; JSON tree comparison cannot be the equality oracle for
  `diff_asset`.
- `FCortexSerializer::JsonToProperty` performs strict JSON-to-property conversion with type
  warnings; `FProperty::ExportTextItem_Direct` is the exact text export for a leaf value.
- Python MCP exposes all `core.*` commands through the generic `core_cmd` router; commands with
  native `limit`/`offset` paging belong in `NATIVE_LIMIT_COMMANDS` (`MCP/src/cortex_mcp/tools/routers.py`)
  so Python forwards the page, refuses a Python cursor, and uses complete-or-refuse budgeting
  (`format_native_page`). One-shot mutations use `connection.send_command_once` and dedicated
  unknown-outcome envelopes (`graph_patch_boundary.py`, `graph_text_boundary.py`,
  `replay_boundary.py`). `core.get_operation_schema` and `get_capabilities` are generated from
  `FCortexCommandInfo` declarations in `CortexCoreCommandHandler.cpp`.

## Decisions

### 0. Shared module boundary and strict asset resolution

All four commands live in `CortexCore` (the only module allowed to own neutral asset operations).
`CortexCore.Build.cs` adds the `DataValidation` module (private dependency) and
`UnrealCortex.uplugin` enables the `DataValidation` plugin explicitly (it is already
`EnabledByDefault`). `CortexCore` does not import any domain module. The redirector fixup
implementation moves from `CortexBlueprint` to a public core ops class
(`CortexCore/Public/CortexRedirectorOps.h`, exported with `CORTEXCORE_API`; implementation in
`CortexCore/Private/Operations/CortexRedirectorOps.cpp`). `CortexBlueprint` keeps its
`blueprint.fixup_redirectors` command as a compatibility alias delegating to it. The obsolete
`CortexBlueprint/Private/Operations/CortexBPRedirectorOps.{h,cpp}` are deleted and all
`CortexBPRenameTest.cpp` callers are migrated.

All asset-hygiene commands resolve assets through a new strict helper (in the hygiene ops file):
- an object-qualified input (`.../Pkg.Asset`, including any sub-object path) must resolve to a real
  asset: either the exact registry object path, or a loaded object at that path whose `IsAsset()`
  is true (covers newly created/saved Blueprints whose registry state can lag); loaded embedded
  subobjects and other non-assets are refused with `ASSET_NOT_FOUND`, and an object-qualified typo
  never falls back to another asset in the package;
- a package-only input (`/Game/Path/Pkg`) resolves only when the package contains exactly one asset;
  zero -> `ASSET_NOT_FOUND`, multiple -> `INVALID_FIELD` ("specify the full object path");
- an input whose package does not exist -> `ASSET_NOT_FOUND`.
This prevents a typo from mutating or validating another asset.

### 1. `core.validate_assets`

Parameters (all declared on `FCortexCommandInfo`; unknown params are refused by the router):

| Param | Type | Required | Behavior |
|---|---|---|---|
| `assets` | array | no | Explicit asset paths. Mutually exclusive with `path`; at least one of `assets`/`path` is required. |
| `path` | string | no | Content folder (mounted long package path) to discover assets from the Asset Registry. |
| `recursive` | boolean | no | With `path`: include subfolders; default `true`. |
| `fix` | boolean | no | Apply validator fix tokens for the returned page; default `false`. |
| `dry_run` | boolean | no | With `fix`: report applicable fixes without applying; default `false`. Validation itself is read-only. |
| `limit` | number | no | Assets per page, `1..200`, default `50`. |
| `offset` | number | no | Assets to skip in the deterministic sorted asset list, `>= 0`, default `0`. |

- `assets` entries are resolved with the strict helper; an unresolved asset refuses the whole call
  with `ASSET_NOT_FOUND` (`details.asset_path`).
- `path` is normalized with `FCortexEditorUtils::NormalizeMountedContentPath` and must be a valid
  long package path. When the folder exists on disk, `ScanPathsSynchronous({path}, false)` runs so
  newly saved assets are visible (same as `core.list_redirectors`). Discovery uses a `FARFilter` on
  `PackagePaths` with `bRecursivePaths = recursive`.
- Asset paths are de-duplicated and sorted case-sensitively; `total` is the full matched count.
  The page is sliced **before** validation (`limit`/`offset`), so each call validates at most
  `limit` assets and `fix` applies only to the returned page. `offset > total` returns an empty page
  (`has_more: false`).
- Validation runs through `UEditorValidatorSubsystem::ValidateAssetsWithSettings` with
  `bCollectPerAssetDetails=true`, `bSilent=true`, `bShowIfNoFailures=false`,
  `ShowMessageLogSeverity` reset (never opens the Message Log), `ValidationUsecase=Manual`,
  `bSkipExcludedDirectories=true`, `bLoadAssetsForValidation=true`,
  `bUnloadAssetsLoadedForValidation=false`, `bLoadExternalObjectsForValidation=true`,
  `bCaptureAssetLoadLogs=true`, `bCaptureLogsDuringValidation=true`. The call (and the post-fix
  re-validation) is wrapped in `FMessageLogScopedOverride(UE::DataValidation::MessageLogName)`
  with `SuppressLoggingToOutputLog(true)` so expected validation failures do not mirror into the
  Output Log / automation warnings. This wraps engine `UObject::IsDataValid` and every enabled
  project/Blueprint `UEditorValidatorBase`.
- Response rows are built from the **input page slice**, not only from `AssetsDetails`: a page asset
  missing from `AssetsDetails` (skipped excluded/cooked asset) is reported as
  `result: "skipped"` with no errors; a processed asset maps `Result` to `valid` / `invalid` /
  `not_validated`. `IsDataValid` returning `Invalid` short-circuits project validators for that
  asset (engine behavior; documented).
- Message extraction uses `FValidateAssetsDetails::ValidationMessages` (tokenized) so fix tokens are
  available; if a message list is empty, fall back to `ValidationErrors`/`ValidationWarnings`.
  Severity maps `Error` -> `errors`, `Warning`/`PerformanceWarning` -> `warnings`; other severities
  are ignored. Each issue is `{severity, message, fixable}` where `fixable` is true when the message
  carries an `FFixToken` whose applicability is `CanBeApplied`. The engine exposes no per-message
  validator identity in `FValidateAssetsDetails`; the response does **not** invent a `validator`
  field.
- `valid` semantics: per asset, `valid` is true for `valid` and `not_validated` (no errors and not
  skipped), false for `invalid` and `skipped`. Top-level `valid` is true when every returned asset is
  valid. This is independent of the engine's `NumWarnings + NumInvalid` return count.
- Boolean parameters (`recursive`, `fix`, `dry_run`) are parsed strictly (the JSON value must be a
  JSON boolean; UE's `TryGetBoolField` accepts strings and numbers, which is refused with
  `INVALID_FIELD`).
- Real fixes are one-shot mutations: a `fix: true, dry_run: false` call inside a native batch is
  refused by the handler (`FCortexCommandRouter::IsInBatch()` -> `INVALID_OPERATION`), and the
  Python `core_cmd(batch/batch_query)` router refuses such a step before dispatch (a `$ref` cannot
  bypass this because the native handler refuses inside-batch real fixes after resolution), so a
  batch can never bypass the one-shot transport or bounded outcome formatter.
- Fix application (`fix: true`): iterate the page assets' message fix tokens in message order, skip
  duplicates by `(IFixer*, FixIndex)`, re-check `GetApplicability(FixIndex)`, and when `CanBeApplied`:
  - with `dry_run: true`: record `{label, applicable: true}` in the asset's `planned_fixes` without
    applying;
  - otherwise re-check `GetApplicability(FixIndex)` immediately before calling `ApplyFix(FixIndex)`
    (a prior fix can make a mutually exclusive alternative inapplicable) and record
    `{label, success, message}` in `applied_fixes`; any successful fix marks the asset `fixed: true`.
  Fixers are applied as the validator authored them: an `FAutoSavingFixer` may prompt/save on its
  own. The command does no implicit save and reports observed side effects separately:
  - `changed_packages`: sorted unique packages reported by `UPackage::PackageMarkedDirtyEvent`
    during the fix phase;
  - `saved_packages`: sorted unique packages reported by `UPackage::PackageSavedWithContextEvent`
    during the fix phase.
  If at least one fix was applied, the whole page is re-validated once with the same settings (a
  fixer on one asset can modify another page asset), preserving each row's `fixed`/`applied_fixes`
  history while updating `result`/`valid`/errors/warnings. Initial and post-fix detail lookup indexes
  `FValidateAssetsDetails::ExternalObjects` by `(PackageName, AssetName)`; an explicit external
  actor row looks up that pair and carries `owner_asset_path`; because those results belong to the
  owner, owner-level fix tokens are marked non-fixable and are never applied through an
  external-actor row. Callers persist remaining dirty packages with `core.save_asset`.
- Response:

```json
{
  "valid": true,
  "total": 3,
  "offset": 0,
  "limit": 50,
  "returned_count": 3,
  "has_more": false,
  "fix": false,
  "dry_run": false,
  "fixed_count": 0,
  "changed_packages": [],
  "saved_packages": [],
  "assets": [
    {
      "asset_path": "/Game/.../DT.DT",
      "class": "DataTable",
      "valid": false,
      "result": "invalid",
      "errors": [{"severity": "error", "message": "...", "fixable": true}],
      "warnings": [],
      "fixed": false,
      "applied_fixes": [{"label": "Fix: ...", "success": true, "message": "..."}],
      "planned_fixes": [{"label": "Fix: ...", "applicable": true}]
    }
  ]
}
```

  `fixed` / `applied_fixes` are present only when `fix` is true (and `applied_fixes` only when not
  `dry_run`); `planned_fixes` is present only when `fix && dry_run`. `fixed_count` counts returned
  assets with `fixed: true`.
- Refusals: both `assets` and `path`, neither, bad types -> `INVALID_FIELD`; `limit` > 200 ->
  `LIMIT_EXCEEDED` (`details.max_limit = 200`); `limit < 1` or `offset < 0` -> `INVALID_FIELD`;
  invalid folder path -> `INVALID_FIELD`; missing explicit asset -> `ASSET_NOT_FOUND`.
- Python MCP (mutation safety):
  - read-only forms (`fix` false, or `fix && dry_run`) join `NATIVE_LIMIT_COMMANDS`:
    `("core", "validate_assets")` in `routers.py`; native `limit`/`offset` forwarded untouched,
    Python `cursor` refused before dispatch, oversized page complete-or-refuse (no mutation happened).
  - real fixes (`fix is True and dry_run is not True`, matched case-insensitively because Unreal
    command dispatch accepts mixed-case names) take a dedicated branch before the native limit
    branch: reject `cursor` before dispatch; dispatch with `connection.send_command_once`
    (no replay after dispatch) and dedicated envelopes:
    - `UECommandNotDispatchedError` -> `CONNECTION_ERROR` "not dispatched; no fixes were applied;
      safe to retry";
    - `ConnectionError` after dispatch -> `UNKNOWN_OUTCOME` "dispatched; outcome unknown; do not
      re-run with fix=true; reconcile with core.list_dirty_packages and validate_assets(fix=false)";
    - `UECommandError` -> normal native error formatting;
    - success -> `format_validate_assets_fix_outcome(data)` in `response.py`: if the response exceeds
      `MAX_RESPONSE_CHARS`, never replace it with a retry recommendation or drop the applied outcome.
      Preserve top-level outcome fields (`valid`, `total`/`offset`/`limit`/`returned_count`/`has_more`,
      `fix`, `dry_run`, `fixed_count`, `changed_packages`, `saved_packages` — list fields bounded with
      `_truncated`/count metadata), keep per-asset `{asset_path, valid, result, fixed, applied_fixes}`
      while dropping `errors`/`warnings`, cap oversized applied-fix labels (`label_truncated`) and
      truncate per-asset applied-fix entry lists past 8 (`applied_fixes_truncated`/`applied_fixes_total`)
      before       package truncation so saved/changed package identities survive, binary-search the kept asset
      rows with `assets_truncated`, `assets_total` (trimming asset rows while package identities fit
      before truncating package lists), set `reader_complete: false`, `_outcome_detail_omitted`, and
      a suggestion to read remaining details with `fix=false` and `limit`/`offset` and never re-run
      `fix=true`.

### 2. `core.get_asset_metadata`

Parameters: `asset_path` (string, required, `StrictParams`).

- Resolve with the strict helper (registry exact object path / unique package fallback). Missing ->
  `ASSET_NOT_FOUND`.
- Read the registry's current `FAssetData::TagsAndValues` (`ForEach`) into a JSON object with
  sorted keys; values are the stored registry strings (`FAssetTagValueRef::GetStorageString()`, not
  the localized display string).
- Response:

```json
{
  "asset_path": "/Game/.../DT.DT",
  "package_path": "/Game/.../DT",
  "asset_class": "DataTable",
  "tags": {"RowStructure": "/Script/CortexCore.CortexAssetHygieneTestRow"}
}
```

- `asset_class` is `AssetData.AssetClassPath.GetAssetName().ToString()`. `asset_user_data` is
  omitted (optional in the request; no generic engine field exists on arbitrary assets).

### 3. `core.set_asset_metadata`

Parameters: `asset_path` (string, required), `tags` (object, required, non-empty),
`dry_run` (boolean, optional, default false); `StrictParams`.

- Resolve with the strict helper, then load with `LoadAssetWithFallbacks`; missing/unloadable ->
  `ASSET_NOT_FOUND`.
- Writable tag rule (the only tags the engine exposes as editable):
  1. a `FProperty` on the loaded asset's class named exactly like the tag with
     `CPF_AssetRegistrySearchable`, or
  2. for `UBlueprint` assets, the explicit `BlueprintDescription`, `BlueprintCategory` and
     `BlueprintDisplayName` tags, which are backed by the same-named `EditAnywhere` `FString`
     properties in `UBlueprint` and emitted by `UBlueprint::GetAssetRegistryTags`.
  The backing property must be writable by the existing object-set rule: no `CPF_EditConst`,
  `CPF_Transient` or `CPF_Deprecated`. A known registry tag with no writable backing property is
  refused with `PROPERTY_NOT_EDITABLE` and `details {asset_path, tag, reason}` (e.g.
  `RowStructure` is engine-derived, `VisibleAnywhere` gives `EditConst`). A tag name that is not a
  registry tag and has no backing property is refused with `INVALID_FIELD` (`Unknown asset registry
  tag`).
- A backing property that is or contains an instanced sub-object reference (`CPF_InstancedReference`
  anywhere in the property/struct/container tree, or an `FInstancedStruct`) is refused with
  `UNSUPPORTED_OPERATION` and `details {asset_path, tag, reason}` because `JsonToProperty` can
  allocate live sub-objects on the asset even during staging/`dry_run`.
- Stage every requested tag before mutating: allocate temporary property memory, initialize it,
  import the JSON value with the strict `FCortexSerializer::JsonToProperty` path (string/number/bool
  mismatch refuses with `INVALID_PROPERTY_VALUE`; malformed values are never silently coerced),
  compare with the live property via the exact property comparison used by `diff_asset` to decide
  whether it changed, and compute `new` with the engine tag export rule (`FTextStringHelper::WriteToBuffer`
  with `bStripPackageNamespace=true` for `FText`, `ExportTextItem_Direct` otherwise). Tag values are
  modelled explicitly: an empty exported value is omitted by the engine tag map, so `old` / `new`
  are that stored string, or JSON `null` when the tag is absent/empty. Any unknown, read-only or
  unconvertible tag refuses the whole call before a transaction or mutation.
- `dry_run: true` returns prospective `changed` entries without mutating or dirtying.
- Apply: `FScopedTransaction("Cortex: Set asset metadata on <AssetName>")`, `Asset->Modify()`,
  `Property->CopySingleValue` (fixed arrays expose only element zero as the tag; other elements are
  preserved), `FPropertyChangedEvent` + `Asset->PostEditChangeProperty`, then
  `IAssetRegistry::AssetUpdateTags(Asset, EAssetRegistryTagsCaller::FullUpdate)` so a follow-up
  `get_asset_metadata` sees the new tags immediately. Save remains explicit through
  `core.save_asset` (which uses `SAVE_NoError` and refreshes the package header on disk). Note:
  `get_asset_metadata` on a loaded object may report query-recomputed tags; `AssetUpdateTags`
  keeps the registry's full-update map aligned as well.
- Response:

```json
{
  "asset_path": "/Game/.../DA.DA",
  "package_path": "/Game/.../DA",
  "dry_run": false,
  "applied": true,
  "changed": [{"tag": "TagLabel", "old": "initial", "new": "changed"}],
  "unsaved": true
}
```

  `changed` lists only tags whose stored value differs; a no-op call succeeds with `changed: []`,
  `applied: false`. `unsaved` is `Package->IsDirty()` after the call (unchanged in `dry_run`).

### 4. `core.diff_asset`

Parameters: `asset_a` (string, required), `asset_b` (string, required), `detail` (string, optional,
`summary` or `full`, default `full`); `StrictParams`.

- Resolve both with the strict helper; missing/unloadable -> `ASSET_NOT_FOUND` with
  `details {asset: "asset_a"|"asset_b", asset_path}`. `detail` other than `summary`/`full` ->
  `INVALID_FIELD`.
- Same asset object path (or same loaded object pointer) short-circuits to
  `same: true, class_match: true, changes: [], counts {added: 0, removed: 0, changed: 0}`.
- A direct reflected property walker is the equality oracle (no JSON-tree equality, no dependency on
  deep-serializer partial flags):
  - Same class (`class_match: true`): walk class properties (including inherited) with an admission
    rule that skips `CPF_Transient`, `CPF_DuplicateTransient`, `CPF_TextExportTransient` and
    `CPF_Deprecated`. For each property handle `ArrayDim > 1` fixed arrays by comparing every
    element (`Prop[0]..Prop[N-1]`), not only index 0.
    - `FStructProperty` (except atomic structs `FInstancedStruct`, `FGameplayTag`,
      `FGameplayTagContainer`, `FSoftObjectPath`) recurses into members with path `Parent.Member`.
    - `FArrayProperty` compares lengths and recurses per index (`Prop[i]`), emitting
      added/removed entries for extra indices.
    - `FSetProperty` / `FMapProperty` are compared by a canonical sorted representation using a
      recursive exact typed comparator (`ComparePropertyValues`), never export-text sort keys:
      numerics compare by value (floats/doubles numerically, int64 exact), strings/names
      case-sensitively, enums by value, object/soft refs by exact identity path, structs
      member-by-member, containers canonically. Storage/insertion order never changes the result;
      a difference is one `changed` entry at the property path with canonical sorted old/new arrays
      (map entries are `{key, value}` sorted by the typed key comparator). Export-text equality is
      never used as an ordering key (UE 5.8 float/double export formatting can collide).
    - Leaves compare with exact type-aware rules: numerics/bools/enums by value (int64 kept exact),
      strings/names case-sensitively (`ESearchCase::CaseSensitive`), FText by export text, object/
      soft/class references by exact identity path, unsupported types (delegates/interfaces) by
      export text. Leaf JSON values are typed (string, number, bool, etc.) with int64 values outside
      the exact-double range emitted as decimal strings; `FText`/object/soft descriptors use
      `FCortexSerializer::PropertyToJson` where it is exact, otherwise export text.
  - Different classes (`class_match: false`): compare each asset's admitted top-level property
    export-text map (`{propertyName: ExportTextItem_Direct}`) with path `propertyName`, old/new
    strings; `mode: "export_text"`; `same: false` regardless of coincidental equal text.
  - `UDataTable` (same class): `mode: "datatable"`; compare `RowStructure` (struct path string
    change at path `RowStructure`), then rows by sorted row-name union (`Rows.<RowName>`): row
    added/removed emits the row's JSON object as `new`/`old`; common rows with the same row struct
    recurse through the property walker under `Rows.<RowName>`. If the row structs differ, compare
    row names and row JSON values only.
  - `mode` is `"datatable"` for two `UDataTable`s, `"export_text"` for class mismatch, otherwise
    `"structured"`.
- Tree paths are dotted (`Nested.Number`, `Items[0].Field`, `Rows.Row1.Value`). `counts` is
  `{added, removed, changed}`. Added/removed entries carry the whole value as `new`/`old`; changed
  entries carry both. `detail: "summary"` omits `old`/`new` (paths and kinds remain); `detail: "full"`
  includes them.
- Response:

```json
{
  "asset_a": "/Game/.../A.A",
  "asset_b": "/Game/.../B.B",
  "class_a": "CortexAssetHygieneTestAsset",
  "class_b": "CortexAssetHygieneTestAsset",
  "class_match": true,
  "same": false,
  "mode": "structured",
  "counts": {"added": 0, "removed": 0, "changed": 3},
  "changes": [{"path": "Nested.Number", "kind": "changed", "old": 1, "new": 2}]
}
```

- The engine's `IAssetTools::DiffAssets` opens an interactive diff window and is not used.

### 5. `core.fixup_redirectors` and compatibility alias

Parameters: `path` (string, required), `recursive` (boolean, optional, default true), `dry_run`
(boolean, optional, default false); `StrictParams` for the core command (unknown params already
refused). `blueprint.fixup_redirectors` keeps its name, gains optional `dry_run`, and delegates to
the same core implementation.

  Implementation moves to `FCortexRedirectorOps::FixupRedirectors` (public `CORTEXCORE_API` header;
  implementation in core). It keeps the existing writable-mount guard
  (`FCortexEditorUtils::NormalizeMountedContentPath` + `IsWritableMountedContentPath`; `/Engine` and
  other non-writable roots are refused with `INVALID_FIELD`). If `IAssetRegistry::IsGathering()` is
  true the command refuses with `EDITOR_NOT_READY` (for dry-run and real) instead of classifying
  against an incomplete registry. The scope predicate matches `core.list_redirectors` for both
  registry and in-memory discovery, so `recursive:false` excludes resident redirectors in subfolders
  too.
- Referencer classification uses the package-category registry query
  `GetReferencers(FName PackageName, TArray<FName>&)` (on-disk references, matching AssetTools), a
  live hard/weak-object referencer scan with `FReferencerFinder::GetAllReferencers(...)`, **and** an
  explicit loaded-object soft-path scan over     `FSoftObjectProperty`/`FSoftClassProperty` (including `FSoftObjectPath` structs and containers) for
  the candidate redirector object/package paths, because GC-schema referencer scans cannot see an
  unsaved `TSoftObjectPtr` path. The loaded-object scan runs over non-transient loaded objects
  including serializable CDOs and owned subobjects (with `TObjectIterator<UObject>(RF_NoFlags)` so
  `RF_ClassDefaultObject` is not skipped) and also walks every loaded `UDataTable::GetRowMap()` row
  using its `GetRowStruct()`, because row storage is outside reflected `UDataTable` properties and
  an   unsaved row soft path is invisible to both the registry and `FReferencerFinder`; fixed-array
  properties are scanned across every `ArrayDim` slot (`GetElementSize()` offset) in all of these
  walkers. Any unsaved/dirty hard or soft referencer makes the redirector count as referenced, so
  `ForceDeleteObjects` cannot silently null or dangle its references. `referencer_packages` is the
  sorted unique union of disk-referencer packages and live referencer package names.
- `dry_run: true` performs discovery, classification and referencer collection only: no asset loads
  for registry-only redirectors, no transaction, no delete, no fixup, no package dirtied.
- Real (`dry_run: false`):
  - if any candidate is referenced (disk or live): **refuse before any mutation** with
    `UNSUPPORTED_OPERATION` and `details {path, recursive, unreferenced_redirectors,
    referenced_redirectors, referencer_packages}` explaining that referenced redirector fixup uses
    Unreal's interactive Redirector Update Report dialog and cannot complete headlessly; dry_run or
    `core.list_redirectors` can inspect the refs and the editor UI can fix them. Nothing is deleted
    or saved;
  - preflight the actual expanded delete set: copy the redirectors, run
    `ObjectTools::AddExtraObjectsToDelete` (matching what `ForceDeleteObjects` does), and validate
    file writability for every object in that expanded set; a read-only file refuses before mutation
    with `UNSUPPORTED_OPERATION` (`details.read_only_packages`) instead of letting
    `ForceDeleteObjects` open the modal "Delete it anyway?" writability prompt;
  - broadcast `FEditorDelegates::OnAssetsCanDelete` on the expanded set; a veto refuses before
    mutation with `UNSUPPORTED_OPERATION` (`details.vetoed_packages`) instead of letting
    `ForceDeleteObjects` open its uncancellable `CannotDelete` dialog;
  - otherwise force-delete the unreferenced redirectors with
    `ObjectTools::ForceDeleteObjects(Objects, false)` (existing path). `deleted_packages` lists only
    packages whose resident redirector object is gone **and** whose package file is actually absent
    (a failed source-control deletion can unload the object while retaining the file);
    `retained_packages` lists candidates that did not meet that bar, and `redirectors_fixed` counts
    individual redirector candidates with both object gone and file absent (separate from the
    deduplicated `deleted_packages` list); `saved_packages` lists packages reported by
    `UPackage::PackageSavedWithContextEvent` during the call (usually empty for pure deletes).
- Response keeps the existing `blueprint.fixup_redirectors` fields and adds the summary:

```json
{
  "path": "/Game/...",
  "recursive": true,
  "dry_run": false,
  "redirectors_found": 2,
  "redirectors_fixed": 2,
  "unreferenced_redirectors": 2,
  "referenced_redirectors": 0,
  "referencer_packages": [],
  "deleted_packages": ["/Game/.../Old1", "/Game/.../Old2"],
  "saved_packages": []
}
```

  `redirectors_fixed` is the actual fixed count (0 on `dry_run`); `unreferenced_redirectors` /
  `referenced_redirectors` are classification counts; `deleted_packages` is empty on `dry_run`;
  `referencer_packages` previews packages that reference redirectors.

## Non-goals / excluded slices

- No new standalone MCP tool; commands are routed through `core_cmd` and discovered through
  `core.get_operation_schema`/`core.capabilities`.
- No interactive asset diff UI (`IAssetTools::DiffAssets`) and no asset export files.
- No implicit save on `set_asset_metadata` or `validate_assets(fix=true)`; fixer-owned saves are
  reported in `saved_packages`.
- No per-message validator attribution (not exposed by the engine's `FValidateAssetsDetails`).
- No referenced-redirector fixup over MCP: the engine path is an interactive modal dialog; the core
  command refuses it before mutation rather than blocking the Game Thread.
- No Blueprint snapshot/diff rewrite; `blueprint.compare_snapshots`/`export_snapshot` remain
  Blueprint-specific. `core.diff_asset` is a generic reflected diff.
- `asset_user_data` is not emitted in `get_asset_metadata`.

## Compatibility

- Additive core commands and additive optional `dry_run` on `blueprint.fixup_redirectors`; existing
  `blueprint.fixup_redirectors` response fields (`path`, `recursive`, `redirectors_found`,
  `redirectors_fixed`) are preserved. Behavior change: a real `fixup_redirectors` call with referenced
  redirectors now refuses before mutation instead of opening the blocking modal report; unreferenced
  fixup and `dry_run` behave headlessly.
- `CortexCore` gains a private `DataValidation` module dependency and the plugin enables the
  `DataValidation` engine plugin explicitly (already enabled by default in UE 5.8).
- Python MCP gains `("core", "validate_assets")` in `NATIVE_LIMIT_COMMANDS` and a one-shot mutation
  path + bounded outcome formatter for `validate_assets(fix=true)`; no tool surface names change.
- Supported matrix remains UE 5.6–5.8; implementation uses APIs verified present in UE 5.8
  (`DataValidation` plugin, `Misc/DataValidation/Fixer.h`, `AssetUpdateTags`,
  `EAssetRegistryTagsCaller`, `FReferencerFinder`, `PackageSavedWithContextEvent`). Any 5.6/5.7
  guard needed is isolated in `CortexEngineCompat`/preprocessor checks and reported as unverified on
  5.6/5.7 (sandbox host is 5.8).

## Verification intent

- Native automation tests in `CortexCore` (`Cortex.Core+`) cover all four commands, strict path
  refusals, paging, fix/dry-run/observability, metadata persistence/read-only refusal/absent tag,
  structured diff (case, int64, fixed arrays, container order, nested paths, DataTable, class
  mismatch), and redirector dry-run/real fixup/refusals; a `CortexBlueprint` test covers Blueprint
  registry tags (`GeneratedClass`, `ParentClass`) through `core.get_asset_metadata` and the
  blueprint redirector alias/migrated rename tests.
- Python offline tests cover the new fixture surface, native-limit behavior, and the one-shot
  fix mutation path/bounded formatter.
- Clang syntax check on changed plugin C++; relevant automation suites and Python tests; independent
  candidate review; verification report in `Plugins/UnrealCortex/docs/verification/`.
