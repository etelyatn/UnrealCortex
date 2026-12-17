# Issue 444: user-defined struct and enum creation and editing — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/444
Owner: UnrealCortex — `CortexData`
Related docs: `docs/systems/cortex-data.md` (parent workspace), `cortex-toolkit/resources/mcp-tool-reference.md`

## Problem

CortexData can read struct schemas, create DataTables from row structs, and `plan_type_replacement`
already inspects `UUserDefinedStruct` (UDS) and `UUserDefinedEnum` (UDE) assets, but the domain has
no command that creates or edits them. A project with no UDS/UDE cannot build a custom
DataTable/DataAsset/Blueprint property layout through the structured data surface.

Source evidence:

- `FCortexDataCommandHandler::DataCommandInfos` declares no `*_user_*` command; the replacement
  commands (`plan_type_replacement`, `verify_type_replacement`) only read/verify an existing type.
- `FCortexDataTableOps::ResolveRowStruct` refuses any struct that is not
  `IsChildOf(FTableRowBase::StaticStruct())`, although the engine's `FDataTableEditorUtils::IsValidTableStruct`
  accepts `UUserDefinedStruct` assets explicitly.
- `FCortexDataTypeReplacementOps::FindAffectedAssets` already classifies hard referencers of a
  user-type package from Asset Registry metadata (`datatable`, `blueprint`, `struct`, `enum`,
  `world`, `data_asset`, `other`) and is reusable by the new commands.
- Engine editor utilities provide the mutation primitives: `FStructureEditorUtils`
  (`CreateUserDefinedStruct`, `AddVariable`, `RemoveVariable`, `RenameVariable`,
  `ChangeVariableType`, `ChangeVariableDefaultValue`, `ChangeVariableTooltip`, `GetVarDesc`,
  `ChangeEditableOnBPInstance`, `CompileStructure`, `OnStructureChanged`,
  `CanHaveAMemberVariableOfType`) and `FEnumEditorUtils` (`CreateUserDefinedEnum`,
  `AddNewEnumeratorForUserDefinedEnum`, `RemoveEnumeratorFromUserDefinedEnum`,
  `SetEnumeratorDisplayName`, `IsProperNameForUserDefinedEnumerator`,
  `EnsureAllDisplayNamesExist`, `IsEnumeratorDisplayNameValid`). Struct edits compile through
  `FUserDefinedStructureCompilerUtils::CompileStruct`: it reinstances referencing objects and calls
  `CleanBeforeStructChange`/`RestoreAfterStructChange` on dependent DataTables, so row data survives
  field add/rename by member GUID. Enum edits call `BroadcastChanges`, which remaps reflected UObject
  properties and UDS defaults and refreshes dependent Blueprint nodes; DataTable row memory is not
  reflected and needs explicit handling for renumbering removals.

## Decision

Add seven `data.*` commands backed by a new `FCortexDataUserTypeOps` operation class and the
existing command contract table.

### Command surface

All commands use `.StrictParams()`. `asset_path` accepts a package path or an object path
(`/Game/Dir/UDS_Row` or `/Game/Dir/UDS_Row.UDS_Row`); create paths must be writable mounted paths
validated by `FCortexEditorUtils::ValidateNewAssetPackageName` and an explicit object component
must match the package leaf name. Struct field names reserve the generated `_<uint32>_<GUID>`
overhead below the `FName` length limit; enum tokens are validated against `EnumName::` plus the
name length limit before constructing any `FName`.

| Command | Params | Success data |
|---|---|---|
| `list_user_types` | `kind?` (`struct`\|`enum`), `path_filter?` | `user_types: [{name, asset_path, kind, field_count, is_blueprint}]`, `count` |
| `create_user_struct` | `asset_path`, `fields?: [{name, type, default?, tooltip?}]`, `dry_run?` | `asset_path`, `kind: "struct"`, `created`, `dry_run`, `would_create`, `fields[]` |
| `get_user_struct` | `asset_path` | `asset_path`, `name`, `kind: "struct"`, `status`, `field_count`, `fields: [{name, property_name, type, guid, default, tooltip, editable}]` |
| `update_user_struct` | `asset_path`, `add?`, `remove?`, `rename?`, `change_type?`, `dry_run?`, `save?`, `out_path?` | `asset_path`, `kind`, `dry_run`, `applied`, `would_apply`, `saved`, `report_path?`, `referencers_truncated?`, `operations[]`, `affected_assets[]`, `dependents[]`, `stale_dependents[]`, `fields[]`, `warnings[]` |
| `create_user_enum` | `asset_path`, `values: [{name, display_name?}]`, `dry_run?` | `asset_path`, `kind: "enum"`, `created`, `dry_run`, `would_create`, `values[]` |
| `get_user_enum` | `asset_path` | `asset_path`, `name`, `kind: "enum"`, `value_count`, `values: [{name, display_name, value, hidden}]` |
| `update_user_enum` | `asset_path`, `add?`, `rename?`, `remove?`, `force?`, `dry_run?`, `save?`, `out_path?` | `asset_path`, `kind`, `dry_run`, `applied`, `would_apply`, `saved`, `report_path?`, `referencers_truncated?`, `operations[]`, `affected_assets[]`, `dependents[]`, `stale_dependents[]`, `values[]`, `warnings[]` |

Shared shapes:

- `affected_assets[]`: `{asset_path, kind, row_struct}` where `kind` is
  `datatable|blueprint|data_asset|struct|enum|world|other` (same classification as
  `FCortexDataTypeReplacementOps::FindAffectedAssets`) and `row_struct` is true only when a
  DataTable's `RowStructure` tag names the type.
- `dependents[]`: `{asset_path, kind: "blueprint", compiled, status, error_count, warning_count,
  errors[], warnings[]}`; `status` is `up_to_date|up_to_date_with_warnings|dirty|error|unknown|load_failed`;
  `errors`/`warnings` hold at most 10 compiler messages. `stale_dependents[]` is the sorted list of
  asset paths whose `compiled` is false (load failure or compile error). Compilation uses
  `FCompilerResultsLog` with `bSilentMode=true` and `bAnnotateMentionedNodes=false` so diagnostics
  are returned in the payload without polluting the editor log.
- Enum value usage entries (`referencers[]` in enum operations): `{asset_path, kind, category,
  value}` plus location fields per category: `blueprint_variable` (`variable`),
  `blueprint_pin` (`graph`, `node_class`, `pin`), `switch_enum_pin` (`graph`, `node_class`,
  `pin`), `datatable_row` (`row_name`, `property`), `data_asset_property` (`property`),
  `struct_default` (`property`). `value` is the integer index/value of the usage. Referencer lists
  embedded in update operations are capped globally at 100 entries for the response (each operation
  reports `referencer_count`, `referencers_returned`, `referencers_truncated`, and top-level
  `referencers_truncated`/`referencers_hint` flags the truncation). `out_path` must be a `.json`
  file under the project `Saved` directory (validated before preview or mutation); it writes the
  complete preview/apply result including all referencers before bounding and returns `report_path`
  (a disk write failure after mutation is reported as `report_write_error` without replacing the
  outcome). When an applied response would exceed 30,000 serialized chars or 100 inline
  referencers and `out_path` is omitted, the native command writes the complete report under
  `Saved/CortexUserTypes/<asset>_<id>.json` and returns its relative `report_path`. The MCP
  `format_response` boundary additionally reduces the user-type update response by serialized size
  (nested referencers first, then optional lists) while preserving `applied`/`saved`/`dry_run`/
  `would_apply`/`report_path` and `reader_complete:false`, so a completed write is never replaced by
  `RESPONSE_TOO_LARGE`. Refused user-type update errors (`_error` set, for example oversized
  `HAS_REFERENCES` with referencer/renumbering lists) go through the same bounded formatter:
  `success`, `_error`, `_message`, scalar metadata and list counts are preserved while optional
  detail lists are omitted explicitly, never replaced by `RESPONSE_TOO_LARGE`. When the error
  message alone exceeds the budget, only `_message` is shortened to a leading excerpt plus trailing
  guidance (keeping `force=true`), with counts retained.
- Enum value keys in `rename`/`remove` resolve stable tokens first and fall back to unique
  display labels; swapped display labels therefore cannot make tokens unreachable. Ambiguous
  display-only labels still return `INVALID_FIELD`.

Error codes: malformed or non-string params and invalid/unknown types/fields/values ->
`INVALID_FIELD`; missing package/asset -> `ASSET_NOT_FOUND`; existing asset on create ->
`ASSET_ALREADY_EXISTS`; asset of the wrong kind (struct command on an enum asset, enum command on a
struct/other asset) -> `INVALID_OPERATION`; invalid new asset path or refused save ->
`INVALID_FIELD` / `SAVE_FAILED`; removing the last struct field, engine creation returning null or
a failed compile -> `INVALID_OPERATION` / `COMPILE_FAILED`; removing an in-use enum value without
`force` -> `HAS_REFERENCES`; invalid DataTable row struct -> `INVALID_STRUCT_TYPE`.

### Struct commands

- `list_user_types`: Asset Registry query on `UUserDefinedStruct::StaticClass()->GetClassPathName()`
  and `UUserDefinedEnum::StaticClass()->GetClassPathName()`, filtered by `kind` (unknown ->
  `INVALID_FIELD`) and `path_filter` (asset-path prefix, same convention as `list_data_assets`),
  sorted by `asset_path`. `field_count` is member count for a struct and value count excluding
  `_MAX` for an enum; `is_blueprint` is `UEdGraphSchema_K2::IsAllowableBlueprintVariableType`
  (whether the type can be a Blueprint variable). Asset Registry tags do not carry counts or
  BlueprintType, so the command loads each matched UDS/UDE synchronously; this cost is documented in
  the command description.
- Field descriptor: `name` (editor friendly name; valid `FName::IsValidXName(name,
  INVALID_OBJECTNAME_CHARACTERS)`, unique case-insensitively, and not matching the engine's
  generated `MemberVar_<digits>` pattern which `AddVariable` checks with an assert),
  `type` (grammar below), `default?` (non-empty string validated with the engine's
  `ChangeVariableDefaultValue` on a throwaway probe struct), `tooltip?` (string applied with
  `ChangeVariableTooltip`). `get_user_struct` reads `FStructVariableDescription` directly:
  `name` (FriendlyName), `property_name` (VarName, the GUID-suffixed FProperty name stored by the
  engine and required by DataTable row JSON), `type` (canonical string that round-trips through
  `type`), `guid` (VarGuid), `default` (serialized `DefaultValue`, not `CurrentDefaultValue`;
  the engine normalizes float/struct defaults on compile, e.g. `1.5` is stored as `1.500000`),
  `tooltip`, `editable` (`!bDontEditOnInstance`). `status` maps `UUserDefinedStruct::Status`
  to `up_to_date|dirty|error|duplicate`. Native structs are emitted with the engine struct name
  (`Vector` for `FVector`, which the parser also accepts as `FVector`).
- Failed struct updates: an already-erroring struct (`Status == UDSS_Error`) refuses with
  `COMPILE_FAILED` before mutation; any failure after mutation finalizes the scoped transaction and
  undoes it by transaction id (`UndoTransaction(false)`), then restores a pre-mutation snapshot of
  affected DataTable rows, DataAsset/Blueprint CDO properties referencing the struct, and
  referencing UDS default strings, with field-description/compile restoration as fallback.
  Dependent snapshots are exported and imported with `PPF_Copy | PPF_IncludeTransient` so enum
  `_MAX` cells serialize as their enumerator name (not `(INVALID)`) and nested transient fields
  (skipped by text export without `PPF_IncludeTransient`) survive rollback; import failures are
  reported in the returned error message. A field or dependent value is never lost without an undo
  record.
  A save failure (`SAVE_FAILED`) keeps the documented contract: the in-memory mutation stays
  applied and dirty, matching `update_user_enum`.
- `create_user_struct`: creates the asset through `FStructureEditorUtils::CreateUserDefinedStruct`
  (guarding null, e.g. UDS disabled by config) with `RF_Public | RF_Standalone | RF_Transactional`.
  The engine creates one default boolean member; when `fields` is supplied the first field reuses
  that member (`ChangeVariableType` only when the requested type differs from bool, then
  `RenameVariable`, default, tooltip), subsequent fields use `AddVariable` (pre-checking
  `CanHaveAMemberVariableOfType` first so the engine does not log its warning) + `RenameVariable`.
  When `fields` is omitted/empty the default boolean member is kept. All fields are validated
  (names, types, Blueprint allowance, recursion via `CanHaveAMemberVariableOfType`, defaults via
  probe) before the package is created or the first mutation happens; creation happens in a
  transaction and nothing is saved until
  every field succeeds. A compile error (`Status == UDSS_Error`, `ErrorMessage`) or engine `false`
  return marks the package/objects garbage without saving and returns an error. Success saves
  through `UPackage::SavePackage` with `SAVE_NoError`, registers `AssetCreated` and calls
  `FCortexEditorUtils::NotifyAssetModified`, matching `create_datatable`. Creation on disk is not
  undoable as asset deletion.
- `update_user_struct`: one `FScopedTransaction` wraps all operations (nested engine transactions
  merge into it), so one undo reverts the whole call. Parsing/validation happens before mutation:
  `remove` is an array of field names; `rename` and `change_type` are objects mapping old field
  name -> new name / new type; `change_type` may also target a field added in the same call.
  Request keys refer to the pre-call field snapshot. The final name set (after add/remove/rename)
  must be non-empty, case-insensitively unique, valid XName and not reserved `MemberVar_<digits>`;
  the final field count must stay >= 1 (`FStructureEditorUtils::RemoveVariable` refuses empty
  structs). Apply order: remove (by captured GUID), rename (by captured GUID), add, change_type.
  A rename whose new name is still held by another field after same-call removals (swap or chain)
  refuses with `INVALID_FIELD` naming the collision; same-name renames and same-type
  `change_type` are no-ops; `rename`/`change_type` regenerate the GUID-suffixed property name while
  keeping `VarGuid` (operations report the new `property_name`), and `change_type` resets the
  member default (engine behavior; operation reports `default_reset: true`). `remove` reports the
  struct's hard referencers in `referencers` and `affected_assets`. Every engine write is
  pre-validated and its return checked; `Struct->Status == UDSS_Error` after an operation returns
  `COMPILE_FAILED` with `Struct->ErrorMessage`. Value retention through the engine reinstancer is
  guaranteed by GUID for add/rename and compatible types; type changes may convert/drop incompatible
  values and removals drop the field.
- `save?` defaults to `true`: after mutations and dependent refresh the edited package is saved
  through `UPackage::SavePackage` (`SAVE_NoError`); `save=false` leaves it dirty in memory. A
  refused save returns `SAVE_FAILED` (the in-memory mutation stays applied/dirty). `dry_run=true`
  validates every parameter, type, default, name and referencer computation in throwaway `/Temp`
  probe packages (marked garbage, never registered or saved), mutates nothing and returns
  `applied:false`, `would_apply:true` with the planned operations and `affected_assets`.

### Enum commands

- `create_user_enum`: `values` is a required non-empty array with at most 254 entries (UDE
  underlying type is `uint8`; engine `SetEnums` ensures count < 255), each `{name, display_name?}`.
  `name` is the stable short token validated with `IsProperNameForUserDefinedEnumerator` plus
  XName rules; `display_name` defaults to `name` and final display names must be unique (engine
  `SetEnumeratorDisplayName` rejects duplicates, empty/whitespace and `(INVALID)`). Before engine
  creation, `asset_path`'s asset name is validated so the engine's initial
  `AssetName::AssetName_MAX` sentinel cannot exceed the `FName` length limit. Creation uses
  `FEnumEditorUtils::CreateUserDefinedEnum` with `RF_Public | RF_Standalone | RF_Transactional`,
  builds full enumerator names with `Enum->GenerateFullEnumName(*name)` and values `0..N-1`, calls
  `SetEnums` (checking its bool return), `EnsureAllDisplayNamesExist`, then collision-safe
  `SetEnumeratorDisplayName` calls for display names (including the generated `_MAX` sentinel
  display name in validation and display names that coincide with another appended token's default
  display, with a temporary unique display name to break cycles; this sets up stable localization
  keys), marks the package dirty, registers and saves the asset like
  `create_user_struct` (transactional, nothing saved on failure, `dry_run` builds in a `/Temp`
  probe). `get_user_enum` returns `NumEnums() - 1` values (skipping `_MAX`): `name`
  (`GetNameStringByIndex`), `display_name` (`GetDisplayNameTextByIndex`), `value`
  (`GetValueByIndex`) and `hidden` (per-entry `Hidden` package metadata, false when absent).
- `update_user_enum`: one transaction; fixed apply order `add`, `rename`, `remove`.
  - `add`: array of `{name, display_name?}` (same descriptors as create; plain name strings are
    also accepted; token uniqueness and count limit validated). Applying additions before removals
    must not exceed 254 values, so a 254-value enum that adds and removes in one call refuses in
    preflight (remove in a separate update first). Existing full names/values are copied unchanged
    and new values append from the current count. To preserve old `_MAX` sentinels in reflected
    objects, the update calls the engine's public `AddNewEnumeratorForUserDefinedEnum` for each
    addition (its `BroadcastChanges` resolves old `_MAX` to the new `_MAX`), then replaces the
    generated `NewEnumeratorN` tokens with the requested full names at the same sequential values
    via `SetEnums`, calls `EnsureAllDisplayNamesExist`, and applies display names in an ordering
    that avoids intermediate collisions (temporary unique display names break swap cycles);
    `Enum->MarkPackageDirty()`.
  - `rename`: object map from current value key (`name` or `display_name`) to new display name.
    The stable short token and integer value are kept — this is the engine editor's rename
    operation (`SetEnumeratorDisplayName`), so Blueprint defaults and DataTable tokens keep
    resolving; the display name map entry is updated and `BroadcastChanges` refreshes dependents.
    The operation reports `name`, `old_display_name`, `new_display_name` and the value-usage
    `referencers` (the same scan as removal, non-blocking for rename).
  - Display-name and `_MAX` validation: the planned sentinel name is simulated using the engine's
    prefix algorithm and `TryNum` collision loop over the planned enumerator names/package lookup,
    and every generated sentinel name (including collision suffixes, apply shape, each descending
    removal shape, and final shape) is length-checked before any `FName` construction or native
    mutation; any display matching an actual sentinel is refused in preflight, including `dry_run`.
    UDS default instances keep their complete `DefaultValue`/`CurrentDefaultValue` strings (refreshed
    from memory before mutation) so nested unrelated overrides and array defaults survive engine
    recompiles; enum cells in UDS defaults are snapshotted/remapped/restored alongside reflected
    UObjects. A UDS default cell that would map to the `_MAX` sentinel is refused with
    `INVALID_OPERATION` because `PropertyValueToString` exports `_MAX` as `(INVALID)` and native
    UDS save/reload cannot persist it; surviving renumbered tokens keep their token text and round-
    trip through save/reload. UDS/EditorData transactional capture is suppressed during the enum
    update so the custom enum change owns default restore on undo/redo.
  - `remove`: array of value keys (`name` or `display_name`). Because `UUserDefinedEnum::Serialize`
    renumbers persisted values sequentially from zero, removal uses the engine's
    `RemoveEnumeratorFromUserDefinedEnum` behavior and the operation reports
    `renumbered: [{name, old_value, new_value}]` for every surviving value whose integer changes.
    The set of meaning-changed values is the removed value plus every renumbered surviving value.
    Value usage is scanned for all of them (see below): if any usage exists and `force` is not
    `true`, the call refuses with `HAS_REFERENCES` and `details: {asset_path, removed_value,
    `renumbering, usage_count, referencers[]}` before mutating. With `force=true`, DataTable rows
    whose reflected enum properties hold an old value are rewritten to the new value (surviving
    value -> shifted new value; removed or already out-of-range values -> the new `_MAX` value;
    array elements, nested struct fields and map values are rewritten in place). Changes inside
    hashed containers (set elements and map keys) cannot be rewritten safely: any such change is
    detected in a preflight pass and refused with `INVALID_OPERATION` naming the table/row/property
    before any mutation. Blueprint CDO/reflected properties (including inherited properties, arrays,
    maps and nested structs) are captured recursively and explicitly remapped; hashed reflected
    cells that would change are refused before mutation; warnings report any DataTable value that
    could not be written. Every changed DataTable cell is recorded in a custom `FChange` snapshot
    (before/after) so one undo restores both the enum and the row values; append also moves old
    `_MAX` row values to the new `_MAX`. DataTables emit `HandleDataTableChanged()` after final
    remaps and after undo/redo restoration so composite tables and listeners refresh. The removal
    operation carries the usage `referencers` and `renumbered` list.
    Datatable/DataAsset/Blueprint/UDS referencers are scanned via reflected properties as described
    below; `affected_assets` lists the hard referencers (direct plus one level through referencing
    user structs), including DataAsset instances of a Blueprint `UDataAsset` subclass that uses the
    type. The scan seeds from the Asset Registry plus in-memory/loaded user structs, dirty
    Blueprints that reference the target, and loaded (including unsaved) DataTables whose row struct
    references the type, so unsaved struct edits (for example `save=false`) and unsaved tables are
    not missed. Standalone UDS default instances (`UUserDefinedStruct::GetDefaultInstance`) are
    scanned for enum values and their defaults are snapshotted/remapped/restored alongside
    reflected UObjects. Removing every value in one call refuses with `INVALID_OPERATION`.
- `affected_assets` starts from `FCortexDataTypeReplacementOps::FindAffectedAssets` and follows
  hard referencers through assets whose kind is `struct` or `enum` (deduplicated by `asset_path`,
  sorted, visited set). Value usage (`referencers[]`) scans:
  - Compiled Blueprint defaults: every reflected property of the GeneratedClass/Skeleton CDO
    (including inherited properties and nested struct members) is walked recursively (direct enum
    byte, array/set elements, map keys/values) and compared by integer value, so an enum default
    hidden inside a struct variable is still found. Uncompiled Blueprints use non-empty
    `FBPVariableDescription::DefaultValue` token strings resolved with
    `UEnum::GetIndexByNameString` (tokens/full names only) and compared by `GetValueByIndex`.
  - Blueprint graph pins whose pin type references the enum and whose `DefaultValue` token resolves
    (via `GetIndexByNameString`) to a matching value, plus `UK2Node_SwitchEnum` nodes for the enum
    whose output pin name matches a value token.
  - DataTables, DataAssets and user-defined structs in the affected set: reflected enum/byte-enum
    properties scanned recursively through struct members, arrays, sets and maps (and DataTable row
    map memory / UDS default instance), compared by integer value (usage `value` reports the
    index/value found). DataAssets use inherited properties too, so a child Blueprint instance
    overriding a parent-declared enum field is still reported and remapped.
  - DataAsset instances of a Blueprint `UDataAsset` subclass that uses the type are discovered
    through the Blueprint class (their package dependency points at the Blueprint class package)
    and added to `affected_assets`.

### Type grammar

`type` strings accepted by `create_user_struct`, `update_user_struct.add` and `change_type`:

- Scalars: `bool` (`Boolean`), `int`/`int32` (`Integer`), `int64` (`Integer64`), `float`
  (`Float`: `PC_Real` + `PC_Float`), `double` (`Double`), `string`/`FString`, `text`/`FText`,
  `name`/`FName`.
- Structs: any `UScriptStruct` resolved by `CortexDataStructResolver::ResolveStructByName`
  (`FVector`, `Vector`, native `/Script/...` paths, user struct short name or asset path);
  Blueprint allowance checked with `UEdGraphSchema_K2::IsAllowableBlueprintVariableType`.
- Enums: any `UEnum` by native short name / `/Script/...` path or user enum asset path / loaded
  short name; Blueprint allowance checked.
- Object reference: `<Class>*` where `<Class>` is a native class name (`AActor*`, `Actor*`),
  `/Script/Module.Class`, or a loaded/asset Blueprint class path; `PC_Object` with
  `PinSubCategoryObject = Class`.
- Class reference: `TSubclassOf<<Class>>` (also `class<<Class>>`); `PC_Class` with
  `PinSubCategoryObject = Class` (the allowed base class, matching the engine's K2 conversion of
  `FClassProperty::MetaClass`).
- Arrays: `TArray<T>`; nested containers (`TArray<TArray<T>>`, sets, maps, unknown container syntax)
  are refused with `INVALID_FIELD` naming the unsupported type.

Canonical `type` strings emitted by `get_user_struct`: scalars as above, native struct/enum names,
full object paths for user structs/enums/classes, `ClassPath*` for object references and
`TSubclassOf<ClassPath>` for class references, wrapped in `TArray<...>` for arrays.
Parsed types are pre-validated with `FStructureEditorUtils::CanHaveAMemberVariableOfType`
(recursion/unsupported category, without the engine's warning-logging write path) before any
mutation. Defaults are validated on a throwaway probe struct using the same engine validation as
`ChangeVariableDefaultValue`; passing the current default (including empty) is a valid no-op.

### Row struct compatibility

`FCortexDataTableOps::ResolveRowStruct` accepts `UUserDefinedStruct` (as well as existing
`FTableRowBase` children, including `FTableRowBase` itself used by existing callers) and rejects
structs living in the transient package; mounted paths are resolved through
`CortexDataStructResolver` when the loaded-object lookup fails. Non-row structs still return
`INVALID_STRUCT_TYPE`. `UDataTable` row JSON uses raw property names; `get_user_struct` exposes
 `property_name` for callers. `create_datatable`, `create_data_asset` and user-type saves
 synchronously refresh the saved package in the Asset Registry, so a user-type update issued
 immediately after a create sees the new DataTable/DataAsset referencers.

## Non-goals

- No type deletion/rename of the user-type asset itself, no struct-level metadata editing beyond
  field tooltips/defaults.
- No Blueprint/DataAsset asset creation in this change; existing commands consume the new types.
- No CoreRedirects and no enumerator token rename (display-name rename only, matching the engine
  editor; changing a Blueprint default token would require redirects/migration), no explicit
  reorder/renumber operation beyond the documented removal renumbering, no map/set/soft-reference
  syntax.
- No new module dependency: `CortexData` keeps CortexCore + existing engine modules; no direct
  use of `KismetCompiler`-private compiler utilities.
- No change to `get_struct_schema`, DataTable row JSON property naming, or `plan_type_replacement`
  / `verify_type_replacement` behavior.

## Compatibility and risks

- Additive commands and response fields; existing commands keep their shapes except
  `create_datatable` now accepts a UDS row struct (which the engine's table editor allows).
- Nested `FScopedTransaction` calls from `FStructureEditorUtils`/`FEnumEditorUtils` merge into the
  outer operation transaction (`UTransBuffer` active-count nesting), giving one undo step per
  update call; asset creation on disk is not undoable as deletion. Because `UEnum::Serialize`
  asserts (`check(NumValues == 0)`) when a standard transaction record reloads a non-empty enum,
  enum updates suppress `RF_Transactional` only for the mutation scope (restoring the prior flag on
  every exit, including create) and store a custom `FChange` state snapshot (full names, values,
  display-name map, and path-keyed reflected UObject enum values that survive Blueprint
  reinstancing) so undo/redo restores enum, DataTable cells and reflected values. Creation also
  suppresses enum transaction capture so no standard `UEnum` record is left behind. DataTable
  remaps use a custom per-table cell snapshot for the same single-step undo.
- Validation includes the generated `_MAX` display name so a rename can never fail late on the
  sentinel; planned sentinel display names after add/remove are checked against final value
  displays in preflight (including `dry_run`), so appending a value whose token changes the enum
  prefix cannot pass preview and fail after native append. If an unexpected late setter failure
  occurs, the pre-mutation enum and reflected snapshots are restored before discarding the
  transaction (canceling alone does not revert).
- Probe structs/enums used by `dry_run` and default validation suppress editor transaction
  recording while they are mutated and clear transactional flags, so a preview or rejected request
  never clears the redo stack or adds undo entries. `dry_run` runs the same hashed-container row
  preflight as apply.
- Loaded-reference traversal in `CollectAffectedAssets` walks in-memory struct/blueprint edges at
  every hop as well as Asset Registry edges, covering unsaved multi-struct chains.
- Engine `CompileStruct`/`BroadcastChanges` mutate global state (reinstancing, Blueprint dirty
  flags). Tests follow the issue-122 fixture pattern (reset undo history before GC, unload/reload
  saved assets, delete files, `ScanFilesSynchronous`) and clean `/Game/Temp/Issue444_*` packages.
- Enum removal renumbers following values because UDE persistence forces sequential values from
  zero; `renumbered` reports old/new values, dry_run previews them, in-use values of both the
  removed entry and renumbered survivors refuse unless forced, and forced removal remaps reflected
  DataTable row values and reflected UObject cells (removed/out-of-range -> new `_MAX`, renumbered
  -> shifted value; hashed DataTable and reflected set elements/map keys that would change are
  refused before mutation) and reports DataTable write failures in `warnings`. Reflected UObject
  snapshots recursively cover enums inside structs, arrays, sets and maps for affected Blueprint
  CDOs and DataAsset instances (including loaded unsaved instances of dirty Blueprint classes), and
  are explicitly remapped and restored on undo/redo rather than relying on engine
  `BroadcastChanges`, which only discovers direct enum properties. Appending maps existing `_MAX`
  values (rows and reflected cells) to the new `_MAX`.
- Declared string/boolean parameters and nested descriptors require exact JSON types (`EJson::String`
  / `EJson::Boolean`; numbers are not coerced). Case-only struct renames are refused in preflight
  because the engine's uniqueness check would abort after partial operations; failed update
  transactions are canceled.
- Rename changes display names only; callers wanting token changes must create a new value and
  migrate.
- Dependent Blueprint compile failures are reported in `dependents`/`stale_dependents` and do not
  fail the mutation; the edited package is saved only after user-type operations succeed.
  Compiler logs are silenced via `FCompilerResultsLog::bSilentMode`.
