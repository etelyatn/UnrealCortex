# Issue 444: user-defined struct and enum creation and editing — implementation plan

- **Design:** `Plugins/UnrealCortex/docs/plans/2026-12-17-issue444-user-types-design.md`
- **Issue:** https://github.com/etelyatn/UnrealCortex/issues/444
- **Branch:** `Plugins/UnrealCortex`, `feat/issue444-user-types`
- **Plan review:** independent reviewer verified engine APIs against UE 5.8 source and found:
  (B1) compiled Blueprint enum defaults live in the GeneratedClass CDO (NewVariables DefaultValue
  is cleared after full compile; scan must read CDO values recursively and only parse pre-compile
  token strings); (B2) enum removal renumbers surviving values and `BroadcastChanges` does not
  remap raw UDataTable row memory (must scan/refuse on all meaning-changed values and rewrite or
  warn on forced removal); (M1/M2) enum add/create must build full `GenerateFullEnumName` names,
  check `SetEnums` return, call `EnsureAllDisplayNamesExist`/`SetEnumeratorDisplayName` for the
  public refresh path, and limit UDE values to 254; (M3) validation must simulate final field
  names, pre-validate types/defaults with engine helpers to avoid warning logs, handle engine
  no-op `false` returns and check `Struct->Status`; (M4) default validation needs a throwaway probe
  struct; (M5) dependent refresh schema/status and silent compiler log must be explicit;
  (M6) value retention applies to add/rename (compatible types), not remove/change_type.
  All findings are folded into the design and steps below.
  Implementation note: the Asset Registry dependency graph is refreshed synchronously after
  `create_datatable`, `create_data_asset` and user-type saves; `CollectAffectedAssets` also
  discovers DataAsset instances of Blueprint `UDataAsset` subclasses that use the type, and
  set/map enum members are scanned alongside struct/array members; set elements and map keys that
  would change are refused before mutation.
  Independent candidate review (Issue444Review, CHANGES_REQUIRED) found and the implementation
  addressed: compiled Blueprint CDO scanning covers nested/inherited struct defaults; affected
  asset/usage scans include loaded (including unsaved `save=false`) structs/blueprints; enum and
  DataTable row undo use custom `FChange` snapshots (standard UEnum transaction serialization
  asserts; DataTable redo was verified via one-step undo/redo); probe mutations suppress editor
  transaction recording so redo history survives dry runs; enum display-name application uses
  collision-safe ordering; append uses the engine add path and maps old `_MAX` to new `_MAX` for
  rows and reflected CDOs; intermediate add count >254 refuses; unloaded mounted row structs
  resolve through `CortexDataStructResolver`; case-only struct renames refuse in preflight and
  failed updates cancel transactions; declared JSON strings/booleans require exact JSON types;
  hashed set/map key remaps refuse in a preflight pass.
  Pass-2 review findings were also addressed: in-memory reference traversal runs at every hop
  (unsaved struct chains); generated `_MAX` display names participate in display planning and late
  setter failures restore the pre-mutation enum/reflected snapshot; dry_run runs the hashed-container
  preflight; enum undo snapshots path-keyed reflected UObject values (Blueprint CDO and DataAsset
  instances survive Blueprint reinstancing); `RF_Transactional` is restored after every update and
  enum creation suppresses standard enum transaction capture.
  Pass-3 review findings were also addressed: planned post-add/post-remove `_MAX` display names are
  validated against final value displays before preview or mutation; reflected UObject enum cells
  are captured recursively (structs, arrays, sets, maps) for affected Blueprint CDOs and DataAsset
  instances, with hashed container changes refused before mutation and non-hashed cells explicitly
  remapped and restored on undo/redo (including container-only enum properties the engine
  `BroadcastChanges` path does not discover); loaded in-memory DataAsset instances of dirty
  Blueprint classes are included in affected-asset discovery and usage scans. New regressions:
  `EnumSentinelDisplayPreview`, `EnumReflectedMapKeyRefusal`, `EnumArrayDataAssetRemap`,
  `EnumUnsavedDataAssetInstanceInUse`.
  Pass-4 review findings were also addressed: preflight validates generated name lengths for struct
  fields and enum tokens, explicit object-path create names must match the package leaf, and enum
  value keys resolve stable tokens before display labels; broken-struct updates restore the
  pre-call struct descriptions instead of deleting fields and discarding the undo record; enum
  usage scans include standalone UDS default instances (`struct_default`), inherited DataAsset
  properties, and loaded/unsaved DataTables by row-struct identity; forced enum removal/append and
  undo/redo remap UDS defaults and resynchronize valid default strings with UDS transaction capture
  suppressed; DataTables emit `HandleDataTableChanged()` after remaps and undo/redo restoration;
  sentinel validation simulates the engine `TryNum` suffix loop at apply and final shapes; update
  responses bound embedded referencers (100 total, per-operation counts/flags) and accept `out_path`
  to write the complete report; oversized failure reports no longer replace a saved mutation with a
  transport error. New regressions: `EnumTokenPrecedence`,
  `CreatePathAndNameLengthLimits`, `EnumStructDefaultUsage`, `EnumInheritedDataAssetUsage`,
  `EnumUnsavedDataTable`, `StructFailedUpdateKeepsFields`, `EnumLargeReferencerReport`.
  Pass-5 review corrections: `out_path` is restricted to `.json` files under the project `Saved`
  directory and validated before preview/mutation; applied responses that would exceed 30,000
  serialized chars or 100 inline referencers automatically write the complete report under
  `Saved/CortexUserTypes/`, and the MCP response boundary reduces user-type update detail by
  serialized size while preserving the applied/saved outcome and `report_path`; UDS defaults keep
  their complete field strings (nested unrelated overrides and array defaults survive append/
  undo/redo), while defaults mapping to `_MAX` are refused because native UDS save/reload exports
  that sentinel as `(INVALID)`; renumbered surviving defaults round-trip save/reload; late struct
  failures finalize and undo the transaction by id and restore a pre-mutation snapshot of affected
  DataTable rows, DataAsset/Blueprint CDO properties and referencing UDS defaults; generated sentinel
  names (including collision suffixes and every staged remove shape) are length-validated before any
  `FName` construction. New regressions: `EnumNestedDefaultPreservation`,
  `StructLateFailureRollback`, `EnumOversizedAutoReport`, extended
  `CreatePathAndNameLengthLimits`, `EnumStructDefaultUsage`, `EnumLargeReferencerReport`, and MCP
  response budget tests in `MCP/tests/test_response.py`.
  Pass-6 review corrections: dependent rollback snapshots export/import with
  `PPF_Copy | PPF_IncludeTransient` so enum `_MAX` cells restore as their enumerator instead of
  `(INVALID)` and nested transient fields survive rollback (import failures append an
  incomplete-rollback note to the error); `create_user_enum` validates the asset
  name against the engine's initial `AssetName::AssetName_MAX` `FName` length limit before
  `CreateUserDefinedEnum`; MCP user-type error payloads (for example oversized `HAS_REFERENCES`
  with renumbering/referencer lists) keep `_error`, `_message`, scalar metadata and list counts
  while explicitly omitting optional lists, and shorten only `_message` head/tail when it alone is
  oversized (preserving trailing `force=true` guidance); struct save failure retains the documented
  applied/dirty contract, matching `update_user_enum`. New regressions: `StructRollbackPreservesMaxEnum`,
  the transient nested-field assertions in `StructLateFailureRollback`, the overlong enum asset
  name checks in `CreatePathAndNameLengthLimits`, and
  `test_oversized_has_references_error_preserves_code_message_and_counts`.

## Changes

| File | Change |
|---|---|
| `Source/CortexData/Private/Operations/CortexDataUserTypeOps.h/.cpp` | New operation class: `ListUserTypes`, `CreateUserStruct`, `GetUserStruct`, `UpdateUserStruct`, `CreateUserEnum`, `GetUserEnum`, `UpdateUserEnum`; type parser/formatter; probe validation; referencer walk; enum value usage scan; DataTable row enum remapping; dependent Blueprint compile/report; asset save/cleanup helpers |
| `Source/CortexData/Private/CortexDataCommandHandler.cpp` | Dispatch the seven commands and add their `FCortexCommandInfo` contracts (all `.StrictParams()`) |
| `Source/CortexData/Private/Operations/CortexDataTableOps.cpp` | `ResolveRowStruct` accepts `UUserDefinedStruct` (keeping `FTableRowBase` compatibility, rejecting transient-package structs) and falls back to `CortexDataStructResolver` for mounted paths; `create_datatable` refreshes the saved package in the Asset Registry synchronously |
| `Source/CortexData/Private/Operations/CortexDataAssetOps.cpp` | `create_data_asset` refreshes the saved package in the Asset Registry synchronously so immediate user-type impact queries see the new instance |
| `Source/CortexData/Private/Operations/CortexDataStructResolver.h/.cpp` | Add enum lookup (`ResolveEnumByName`) used by the type parser |
| `Source/CortexData/Private/Tests/CortexDataUserTypesTest.cpp` | New automation tests under `Cortex.Data.UserTypes.*` (TDD red first) |
| `docs/plans/2026-12-17-issue444-user-types-design.md`, this file | Design and implementation plan |
| `docs/verification/2026-12-17-issue444.md` | Verification report with acceptance ledger, commands, evidence and limits |
| `MCP/tests/fixtures/capabilities_cache_full.json` | Add the seven command contracts copied from the live capabilities cache (curated fixture; do not regenerate unrelated entries) |
| `MCP/src/cortex_mcp/_fallback_generated.py` | Regenerated with `uv run python scripts/sync_fallback.py`; `--from-fixture --check` must pass |
| `UnrealCortex.uplugin`, `README.md`, `MCP/pyproject.toml`, `MCP/uv.lock` | Patch version bump in a separate `chore(release)` commit |
| Parent `docs/systems/cortex-data.md`, parent verification/system/context docs | Parent-workspace documentation updated as separate scope |
| `cortex-toolkit/resources/mcp-tool-reference.md`, data domain docs, toolkit surface fixture | Toolkit sync (`cortex-sync-toolkit`) with toolkit patch bump as separate scope |

## Ordered steps (TDD)

1. **Red — native tests.** Add `CortexDataUserTypesTest.cpp` (`namespace CortexIssue444DataTest`,
   unique helper names to avoid unity-build collisions) asserting acceptance through
   `FCortexCommandRouter` with the data domain registered:
   - `Cortex.Data.UserTypes.StructCreateAndTableRows`: create inner struct (`int`, `string`) and
     outer struct (`float`, `FVector`, inner struct); `get_user_struct` returns names/types/guids/
     defaults/property names; `create_datatable` with the UDS row struct succeeds; `add_datatable_row`
     with returned `property_name` keys + `query_datatable` round-trips values.
   - `Cortex.Data.UserTypes.StructEditPreservesData`: create struct + DataTable rows + a
     Blueprint-derived DataAsset storing a struct value; `update_user_struct` adds a field and
     renames another → existing DataTable rows and DataAsset values reload from disk unchanged
     (GUID preservation), `get_user_struct` shows preserved GUID/new property name; removing a field
     reports the DataTable/DataAsset/Blueprint referencers in `operations[]`/`affected_assets` and
     remaining data still loads.
   - `Cortex.Data.UserTypes.EnumCreateBlueprintDefaultAndRename`: create enum with 3 values
     (`name`/`display_name`); create+compile a Blueprint with an enum variable defaulting to one
     value (CDO byte value checked); `get_user_enum` returns token/display/value; `update_user_enum`
     renames the display name and the dependent Blueprint is recompiled (`dependents[]` status
     up_to_date, `stale_dependents` empty) with the CDO default still valid; integer values stay
     `0..2`.
   - `Cortex.Data.UserTypes.EnumRemoveInUse`: removing the value used by the Blueprint CDO default
     (and a DataTable row using another value/renumbering case if included) refuses with
     `HAS_REFERENCES` listing referencers without mutating; `force=true` removes it, reports
     `renumbered`, rewrites affected DataTable row values, and reports dependent compile outcomes.
   - `Cortex.Data.UserTypes.DryRunAndValidation`: every mutation with `dry_run=true` leaves the
     asset/disk untouched and reports `would_apply`; invalid type syntax, nested container, unknown
     field/value, duplicate names, missing asset, wrong asset kind, empty/duplicate/over-limit enum
     values, reserved `MemberVar_N` names and removing the last struct field return documented errors.
   - `Cortex.Data.UserTypes.ListUserTypes`: lists created struct/enum assets with
     kind/field_count/is_blueprint, honors `kind`/`path_filter`, refuses unknown `kind`.
   - `Cortex.Data.UserTypes.UndoAndSave`: one `GEditor->UndoTransaction()` reverts a multi-op
     `update_user_struct` (and `update_user_enum` rename/add) and redo restores it; saved assets
     reload from disk with values preserved.
   - Build the plugin and run the new filter; confirm behavioral assertions fail (Red).
2. **Green — operations and contracts.** Implement `FCortexDataUserTypeOps` and contracts; allow
   UDS in `ResolveRowStruct`; add enum resolver. Build; run `Cortex.Data.UserTypes+` and
   `Cortex.Data+` (zero warnings).
3. **MCP/fixture sync.** Run an editor test pass to refresh `Saved/Cortex/capabilities-cache.json`,
   copy the seven new command entries into `MCP/tests/fixtures/capabilities_cache_full.json`
   (preserving curated fixture fields), regenerate `_fallback_generated.py`, run
   `sync_fallback.py --from-fixture --check`, and run focused MCP tests
   (`test_capabilities.py`, `test_tool_surface_budget.py`, `test_tool_listing_contract.py`,
   contract/router tests).
4. **Docs and toolkit sync.** Write the plugin verification report; update parent
   `docs/systems/cortex-data.md` and any parent context/verification docs; run
   `cortex-sync-toolkit` to update toolkit docs/templates and regenerate the pinned MCP surface
   fixture; run toolkit tests (`test_cortex_tool_names.py`, version-parity shell tests via LF copies
   if needed).
5. **Clang syntax gate** on changed plugin C++.
6. **Version bumps** in plugin and toolkit as separate `chore(release)` commits; rerun affected
   assertions after the bump; independent candidate review; PR/merge and issue reconciliation.

## Verification matrix

| Accepted criterion | Minimal proof |
|---|---|
| Create struct with 3 fields (`float`, `FVector`, second user struct), read back, use as DataTable row struct in `create_datatable` + row add/query | `Cortex.Data.UserTypes.StructCreateAndTableRows` through the router |
| Add field and rename another; DataTable/DataAsset instances still load and keep values (GUIDs preserved); removed field reports referencing instances | `Cortex.Data.UserTypes.StructEditPreservesData` (in-memory and disk reload + `affected_assets`/operation referencers) |
| Create enum with 3 values; use one as Blueprint variable default; rename value → dependent recompiles; remove in-use value refuses unless forced and lists referencers | `Cortex.Data.UserTypes.EnumCreateBlueprintDefaultAndRename` and `Cortex.Data.UserTypes.EnumRemoveInUse` |
| All mutations support `dry_run`, are undoable in the editor where possible, save through standard asset save path | `Cortex.Data.UserTypes.DryRunAndValidation` and `Cortex.Data.UserTypes.UndoAndSave` |
| Type names accept documented engine strings and reject unsupported types clearly | Struct tests (`float`/`FVector`/`TArray<T>`/object refs) + validation refusals |
| Existing domain behavior preserved | `Cortex.Data+` suite; focused MCP tests; Clang syntax gate |

## Risks

- Engine editor utilities compile/reinstance synchronously per operation and open nested
  transactions; tests verify one undo step per update and clean undo history before GC.
- Blueprint enum defaults are CDO byte values after full compile; scanner must read CDO values
  (including containers/nested structs) and pre-compile token strings only.
- UDE removal renumbers surviving values and raw DataTable rows are not remapped by the engine;
  forced removal rewrites reflected DataTable row values and warns where it cannot.
- DataTable row memory with UDS is restored by `CleanBeforeStructChange`/`RestoreAfterStructChange`
  during `CompileStruct`; tests exercise add+rename and assert rows keep values after reinstance
  and disk reload.
- Capabilities fixture is curated: only the seven new command entries are added; fallback drift
  check must pass.
