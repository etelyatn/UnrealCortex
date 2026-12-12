# Issue 367 — data creation gaps: implementation guide

Design: `2026-12-12-issue367-data-creation-gaps-design.md`.

## Files

| File | Change |
|---|---|
| `Source/CortexData/Private/Operations/CortexLocalizationOps.h` | new: `CreateStringTable` |
| `Source/CortexData/Private/Operations/CortexLocalizationOps.cpp` | new: create/save path for `UStringTable`, namespace handling |
| `Source/CortexData/Private/Operations/CortexDataAssetOps.h` | new: `ListDataAssetClasses`; shared concrete-class collector |
| `Source/CortexData/Private/Operations/CortexDataAssetOps.cpp` | new: class listing; abstract refusal names concrete candidates |
| `Source/CortexData/Private/CortexDataCommandHandler.cpp` | dispatch + declared contracts for `create_string_table`, `list_data_asset_classes` |
| `Source/CortexData/Private/Tests/CortexDataCreateStringTableTest.cpp` | new: create success/namespace/duplicate/path/save-failure tests |
| `Source/CortexData/Private/Tests/CortexDataAssetClassDiscoveryTest.cpp` | new: listing, include_abstract, filter, creatable class, refusal text |
| `MCP/tests/fixtures/capabilities_cache_full.json` | regenerated from the running 0.4.83 editor |
| `MCP/src/cortex_mcp/_fallback_generated.py` | regenerated with `scripts/sync_fallback.py --from-fixture` |
| `MCP/tests/test_capabilities.py` | pinned fixture plugin version 0.4.83 |
| `docs/verification/2026-12-12-issue367.md` | evidence record |
| `UnrealCortex.uplugin`, `README.md` | plugin version bump to 0.4.83 (Version integer and VersionName) |
| `MCP/pyproject.toml`, `MCP/uv.lock` | Python package patch bump 0.2.75 → 0.2.76 (`uv lock`) |

## Plan

### 1. Create command

`FCortexDataLocalizationOps::CreateStringTable`:

1. Parse `string_table_path` (required, non-empty) and `namespace` (optional). A present
   `namespace` must be a string and non-empty; absent keeps the engine default.
2. `FPackageName::ObjectPathToPackageName` + `GetShortName`; refuse an invalid/new package name
   with `INVALID_FIELD` via `FCortexEditorUtils::ValidateNewAssetPackageName`.
3. Refuse an existing package (`FindPackage` or `DoesPackageExist`) with `ASSET_ALREADY_EXISTS`.
4. Open `FScopedTransaction`, `CreatePackage`, `NewObject<UStringTable>(Package, ..., RF_Public | RF_Standalone)`.
5. Apply the explicit namespace with `GetMutableStringTable()->SetNamespace` when provided.
6. `MarkPackageDirty`, `FAssetRegistryModule::AssetCreated`, create the target directory, save with
   `FSavePackageArgs{TopLevelFlags=RF_Public|RF_Standalone, SaveFlags=SAVE_NoError}`.
   A refused save marks the asset and package garbage and returns `SAVE_FAILED`.
7. `FCortexEditorUtils::NotifyAssetModified`, log, return
   `{string_table_path, namespace, created}` with the namespace read back from the asset.

### 2. Discovery command

`FCortexDataAssetOps::CollectDataAssetClasses(bool bIncludeAbstract, const FString& PathFilter)`
is the shared private helper:

- start from `GetDerivedClasses(UDataAsset::StaticClass(), true)`, add `UDataAsset::StaticClass()`
  when `bIncludeAbstract`;
- skip null/invalid, `SKEL_`/`REINST_` names and `CLASS_NewerVersionExists`;
- apply `CLASS_Abstract` and class-path prefix filters;
- sort by `GetName()`, then `GetPathName()`;
- deduplicate by `UClass*`.

`ListDataAssetClasses` serializes `class_name` (`GetName()`), `class_path`
(`GetClassPathName().ToString()`), `abstract` (`CLASS_Abstract`), `is_blueprint`
(`IsA<UBlueprintGeneratedClass>()`), plus `count` and the echoed `include_abstract`.

`ResolveDataAssetClass` on an abstract class calls the collector with concrete-only and names up
to five results in the existing `INVALID_OPERATION` message, followed by
`data.list_data_asset_classes`.

### 3. Command declarations

Add to `DataCommandInfos()` (both `StrictParams()`):

- `create_string_table`: required `string_table_path`, optional `namespace`.
- `list_data_asset_classes`: optional `include_abstract`, optional `path_filter`.

Add the two dispatch branches next to the existing localization and DataAsset branches.

### 4. Tests (red first)

`Cortex.Data.CreateStringTable.*`:

- `CreateBasic`: response fields, loadable asset, file on disk, default namespace = asset name,
  `list_string_tables` sees it, then `set_translation` + `get_translations` round-trip.
- `CreateWithNamespace`: explicit namespace is reported by `get_translations`.
- `CreateDuplicatePath`: second call `ASSET_ALREADY_EXISTS`.
- `CreateInvalidPath`: bare name / double slash / `/Engine` are `INVALID_FIELD` with no package.
- `CreateEmptyNamespace`: explicit empty namespace is `INVALID_FIELD`.
- `CreateSaveFailure`: read-only directory at the package filename yields `SAVE_FAILED` and no
  package on disk (same fixture shape as `Cortex.Data.Create.SaveFailure`).

`Cortex.Data.DataAsset.ListClasses` and `.CreateAbstractClassCandidates`:

- default listing returns `CortexTestDataAsset` with `abstract=false`, and not `DataAsset`;
- `include_abstract=true` adds `DataAsset` with `abstract=true`;
- `path_filter=/Script/CortexData` keeps the fixture class, an unmatched prefix is empty;
- every listed concrete class is resolvable: `create_data_asset` succeeds with the entry's
  `class_path` (and the fixture's short `class_name`), then the asset is deleted;
- a loaded Blueprint subclass of the Blueprintable `UPrimaryDataAsset` base is listed with
  `is_blueprint: true` and its `/Game/..._C` generated-class path, and `create_data_asset`
  accepts that listed path;
- the abstract refusal keeps `INVALID_OPERATION` and names a concrete fixture plus
  `list_data_asset_classes`.

### 5. Surface and docs

- Bump `UnrealCortex.uplugin` (`Version` + `VersionName`) and `README.md` to 0.4.83 **before** the
  editor run that writes the capabilities cache: the cache stores the plugin version, and
  `MCP/tests/test_capabilities.py` pins the fixture's `plugin_version`. Separately bump the MCP
  Python package to 0.2.76 in `MCP/pyproject.toml` and refresh `MCP/uv.lock`.
- Build `CortexSandboxEditor`, open the project once so the 0.4.83 capabilities cache is written,
  copy `Saved/Cortex/capabilities-cache.json` to `MCP/tests/fixtures/capabilities_cache_full.json`,
  update the pinned `plugin_version` assertion if it is still the old value, run
  `scripts/sync_fallback.py --from-fixture`, then `test_capabilities.py`.
- Live TCP smoke (after `get_status` confirms `project_name == CortexSandbox`): create a temp
  StringTable, set and read one translation, list classes, and refuse an abstract create.
- Sync `cortex-toolkit` data skill/resources and re-pin `tests/fixtures/cortex-mcp-surface.json`;
  bump the toolkit patch version because the shipped toolkit surface changes.
- Parent `docs/systems/cortex-data.md`, `docs/systems/INDEX.md`, `docs/plans/INDEX.md`,
  `.cortex/domains/data.md`.

## Verification commands

| Check | Command |
|---|---|
| Build | UBT `CortexSandboxEditor Win64 Development` |
| Red/green tests | `cli/Testing/RunTests.ps1 'Cortex.Data.CreateStringTable+Cortex.Data.DataAsset.ListClasses+Cortex.Data.DataAsset.CreateAbstractClassCandidates' -Timeout 1800` |
| Data domain regression | `cli/Testing/RunTests.ps1 'Cortex.Data+' -Timeout 1800` |
| Python unit suite | `Plugins/UnrealCortex/MCP: uv run pytest tests/ -m "not e2e and not scenario and not stress"` |
| Capabilities drift | `uv run pytest tests/test_capabilities.py -v` |
| Toolkit surface | `cortex-toolkit: python -m pytest tests/test_cortex_tool_names.py` + `bash tests/test-skill-taxonomy.sh` |
| Clang gate | `python cli/clang/clang-syntax-check.py` on the final head |

## Post-merge reconciliation

Main advanced to 0.4.82 (UMG live-screen commands #376) while this branch was in review. The
branch merged `origin/main` at `fce10df0`; the final release is 0.4.83, the fixture/fallback are
regenerated from the 0.4.83 editor cache (UMG live-tree/find/act retained), and the README data
command count reflects the 43 published commands.
