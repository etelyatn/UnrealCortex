# Issue 443: GameplayTag authoring — sources, add, rename, remove, comment, get — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/443 (enhancement, priority: medium)
Owner: UnrealCortex — `CortexData` (`data.*` commands). No new module and no new engine module dependency
(`CortexData.Build.cs` already depends on `GameplayTags`).
Related docs: `docs/systems/cortex-data.md` (parent workspace), `cortex-toolkit` data skill/resources.

## Accepted scope

Add six source-aware GameplayTag authoring commands on the existing `data` domain, and make the existing
`data.resolve_tags` read dictionary-aware so it reflects add/rename/delete live.

| Command | Params (all `.StrictParams()`) | Purpose |
|---|---|---|
| `data.list_gameplay_tag_sources` | none | List active ini, data_table and native tag sources with kind, path, writability, reason, restriction flag and explicit tag count |
| `data.get_gameplay_tag` | `tag` (required) | Read a tag node: comment, explicit/restricted flags, allow-non-restricted-children, parents, direct children, source details |
| `data.add_gameplay_tag` | `tag` (required); `comment?`, `source?`, `restricted?`, `dry_run?` | Add a tag to a writable source (superset of `register_gameplay_tag` with source awareness, validation, duplicates, restricted support and dry run) |
| `data.rename_gameplay_tag` | `from`, `to` (required); `source?`, `dry_run?`, `force?` | Rename a tag in its writable source, report referencing assets, add redirects where the source supports them; `force=true` renames explicit children or proceeds without a redirect |
| `data.remove_gameplay_tag` | `tag` (required); `source?`, `dry_run?`, `force?` | Remove a tag definition; refuse while assets reference it (or a tag/ancestor that disappears with it) unless `force=true`; clean redirects that point to disappearing names |
| `data.set_gameplay_tag_comment` | `tag`, `comment` (required); `source?` | Set the developer comment on an explicit tag definition |

Existing `register_gameplay_tag` / `register_gameplay_tags` stay unchanged (their batch semantics are
covered by `Cortex.Data.RegisterGameplayTagsBatch.SingleIniWrite` and toolkit docs); the new commands are the
source-aware authoring surface. No existing command shape changes except `resolve_tags` matching (below).

Accepted issue criteria:

1. `list_gameplay_tag_sources` shows ini, data_table and native sources with writability and counts.
2. Add → rename → delete round-trip on a project-owned tag: the tag tree and `resolve_tags` over the same
   loaded DataTable reflect every step without an editor restart; rename reports affected assets; delete
   refuses while referenced unless forced.
3. Editing/creating a tag in a read-only (native) source is refused with a clear reason.
4. Duplicate add returns `TAG_EXISTS` naming the source; invalid tag strings are rejected before any write.

Excluded / stated limits:

- References are **not rewritten**. `rename_gameplay_tag` adds engine `FGameplayTagRedirect` entries for ini
  sources that own a redirect-capable list (`SourceTagList`: DefaultTagList and TagList). Responses always
  carry `references_rewritten: false` plus the affected asset list; docs state callers fix references or rely
  on redirects.
- Reference discovery uses Asset Registry searchable-name dependencies (the mechanism the engine's own tag
  delete and unused-tag scan use) plus redirect alias names from every retained `TagList` source (the engine's
  `RefreshTagRedirects` reads retained sources even after a search path was removed). Assets that were never
  saved/scanned into the Asset Registry are not reported (same limit as the engine's `DeleteTagFromINI`).
  Destructive reference checks refuse with `EDITOR_NOT_READY` while `IAssetRegistry::IsLoadingAssets()` is true.
- Config/ini text references to a tag are not reported; only assets.
- UE does not expose exact native tag ownership publicly: `FNativeGameplayTag::GetRegisteredNativeTags`,
  `LegacyNativeTags` and native source lists are private or retain stale rows after unload, and node
  `SourceNames` includes implicit-parent contributors. Native `tag_count` is a tree-attribution count marked
  `exact_count: false`; native sources are never writable; unsafe mutations that would need exact native
  ownership (rename of a tag whose node source list includes a native source) are refused as ambiguous.
- No batch command for the new mutations (issue proposes single commands; `batch_query` composes them; the MCP
  batch boundary bounds oversized tag-authoring step results too).
- Tags cannot be moved between sources (not requested).
- `DefaultTagList` (`DefaultGameplayTags.ini`) is loaded through merged config layers and reported
  read-only for these source-aware commands with a clear reason. Use a `Config/Tags/*.ini`
  source (the default target for new tags without a prefix mapping) or legacy `register_gameplay_tag`
  for default-file registration instead of editing the merged default source directly.
- DataTable tag edits run in a DataTable transaction and undo/redo refreshes the tag tree; a DataTable
  rename/remove that would also edit redirects in ini sources refuses before mutation because those ini
  writes are not part of the DataTable transaction.

## Current source evidence

- `Source/CortexData/Private/Operations/CortexGameplayTagOps.h:5-23` — `FCortexDataGameplayTagOps` has only
  `ListGameplayTags`, `ValidateGameplayTag`, `RegisterGameplayTag`, `RegisterGameplayTags` plus static ini
  helpers (`ResolveIniFile`, `AppendTagToIniFile`, `RegisterSingleTag`).
- `CortexGameplayTagOps.cpp:13-38` `IsValidTagFormat` rejects empty/leading/trailing dot and characters other
  than alnum/`.`/`_`, but accepts empty segments such as `A..B`. `RegisterSingleTag` (`:557-619`) writes raw
  text, cannot set restricted flags, cannot select a named source, and reports an already-existing tag as
  `already_existed: true` instead of a duplicate error.
- `CortexDataCommandHandler.cpp:87-102` dispatches the four tag commands; `DataCommandInfos`
  (`:326-337`) declares their contracts without `StrictParams`.
- `Source/CortexCore/Public/CortexTypes.h:9-70` has `InvalidTag`, `InvalidOperation`, `HasReferences`,
  `SaveFailed`, `InvalidField`, `SerializationError`, `EditorNotReady`; there is no `TAG_EXISTS`,
  `TAG_NOT_FOUND`, `TAG_SOURCE_NOT_FOUND`, `TAG_SOURCE_READ_ONLY` or `AMBIGUOUS_TAG_SOURCE` constant yet.
- `CortexDataTableOps.cpp:1635-1850` `ResolveTags` matches stored tag strings against requested strings by
  raw `ToString()` equality and never consults `UGameplayTagsManager`; loaded rows keep their stale `FName`
  after rename/removal, so `resolve_tags` does not reflect tag authoring today. `FGameplayTag` JSON
  deserialization goes through `Core/Private/CortexSerializer.cpp:2531-2556`
  (`FGameplayTag::RequestGameplayTag(..., false)`; unresolved names are `INVALID_GAMEPLAY_TAG`) — the live
  registration proof for the round trip.
- `CortexData/Private/Tests/CortexDataTagBatchTest.cpp` and `CortexResolveTagsTest.cpp` cover existing tag
  commands.

## Engine evidence (UE 5.8, `D:/UnrealEngine/UE_5.8`)

### Sources, tree and inspection (exported APIs only)

- `Engine/Source/Runtime/GameplayTags/Classes/GameplayTagsManager.h`:
  - `FGameplayTagSource` (`:107-146`): `SourceName`, `SourceType` (`Native`, `DefaultTagList`, `TagList`,
    `RestrictedTagList`, `DataTable`), `SourceTagList`, `SourceRestrictedTagList`, `GetConfigFileName()`,
    `GetNativeName()` (`Native`), `GetDefaultName()` (`DefaultGameplayTags.ini`).
  - Exported discovery/read APIs: `FindTagSource` (`:558-561`), `FindTagSourcesWithType` (`:564`),
    `GetTagEditorData` (`:729-732`), `IsValidGameplayTagString` (`:384-386`), `RequestAllGameplayTags`
    (`:552`), `RequestGameplayTag` (`:375`), `GetFilteredGameplayRootTags` (`:696`),
    `GetTagSourceSearchPaths` (`:537`), `GetRestrictedTagConfigFiles` (`:637`),
    `GetRestrictedTagSources` (`:640`), `EditorRefreshGameplayTagTree` (`:741`).
  - `FGameplayTagNode` (`:195-330`): `GetCompleteTagName`, `GetChildTagNodes`, `GetParentTagNode`,
    `IsExplicitTag`, `IsRestrictedGameplayTag`, `GetAllowNonRestrictedChildren`, `GetAllSourceNames`,
    `GetDevComment`.
  - `FGameplayTagRedirectors` (`Public/GameplayTagRedirectors.h:45-68`) and its methods are **not**
    `GAMEPLAYTAGS_API`; CortexData must not link them. Redirects are read/written as the public reflected
    `GameplayTagRedirects` arrays on `UGameplayTagsSettings` and `UGameplayTagsList`.
- `Private/GameplayTagsManager.cpp`:
  - `EditorRefreshGameplayTagTree` (`:1957-1979`) resets every `RegisteredSearchPaths` `bWasSearched`,
    calls `DestroyGameplayTagTree`, `LoadGameplayTagTables(false)`, `ConstructGameplayTagTree` and broadcasts
    `OnEditorRefreshGameplayTagTree` (which refreshes redirect maps).
  - `LoadGameplayTagTables` (`:361-413`) loads every `UGameplayTagsSettings::GameplayTagTableList` soft path
    with `LoadObject<UDataTable>`; an already loaded (edited) table object is reused.
  - `ConstructGameplayTagTree` (`:606-760`) registers native tags, `PopulateTreeFromDataTable`
    (`:1217-1236`, source name = DataTable package FName), default `UGameplayTagsSettings` list
    (`Default->GameplayTagList`, in-memory CDO), then rescans `Config/Tags/*.ini` and other search paths via
    `AddTagIniSearchPath`/`AddTagsFromAdditionalLooseIniFiles` (`:442-602`), which re-load each source's
    `UGameplayTagsList` from disk (`LoadConfig`).
  - `DestroyGameplayTagTree` (`:1465-1483`) rebuilds the node map and path flags but **does not clear
    `TagSources`**; stale source entries remain. `UObject::LoadConfig` array loading
    (`CoreUObject/Private/UObject/Obj.cpp:3080-3115`) replaces an array only when the config key/section is
    present; a missing section/key leaves old rows in a reused source object.
  - `AddRestrictedGameplayTagSource` (`:522-550`) loads a restricted file from its argument path but does not
    assign `ConfigFileName`; the field keeps the default `Config/Tags/<basename>` even for custom search
    paths. Active restricted paths must come from `GetRestrictedTagConfigFiles`.
  - `AddTagsFromAdditionalLooseIniFiles` (`:574-599`) sets `SourceTagList->ConfigFileName` to the loaded file
    (last file wins when two search roots contain the same basename, while both files' rows are merged into
    the tree). One `TagSources` entry is not a uniqueness proof.
  - `InsertTagIntoNodeArray` (`:1520-1585`) adds `SourceName` to `NodeArray[FoundNodeIdx]->SourceNames` for
    every inserted node, including implicit parents and nodes created by another source. Node `SourceNames`
    is membership, not exact ownership.
  - `IsValidGameplayTagString` (`:2433-2556`) rejects empty/leading/trailing period/space and
    `InvalidTagCharacters` (`"',`) through `FName::IsValidXName`, trims leading/trailing spaces, allows
    internal spaces unless project settings disallow them, and does not reject `A..B` (the double-delimiter
    fixer is commented out). `FName::IsValidXName` does **not** enforce `NAME_SIZE` (1024) length;
    `FName` creation checkf's on overlong names (`Core/Private/UObject/UnrealNames.cpp:3271-3285`).
  - `RequestGameplayTag` (`:2383-2408`) gives redirects priority over an exact node (even a stale redirect
    whose target is missing); `FindTagNode` is redirect-aware in editor builds (`GameplayTagsManager.h:485-508`).
    Exact dictionary checks must use a traversal of the node tree (`GetFilteredGameplayRootTags` + children),
    not `FindTagNode`/`IsDictionaryTag`.
- `Private/GameplayTagsSettings.cpp:60-74`: `UGameplayTagsSettings` defaults (`ImportTagsFromConfig=true`,
  `AllowEditorTagUnloading=true`, `ConfigFileName=GetDefaultConfigFilename()`).
- `Classes/GameplayTagsSettings.h`: `UGameplayTagsList` (`ConfigFileName`, `GameplayTagRedirects`,
  `GameplayTagList`; config `GameplayTagsList`), `URestrictedGameplayTagsList` (`ConfigFileName`,
  `RestrictedGameplayTagList`; `config=GameplayTags`, rows `FRestrictedGameplayTagTableRow` with
  `bAllowNonRestrictedChildren`), `UGameplayTagsSettings` (`config=GameplayTags`, adds `GameplayTagTableList`,
  `RestrictedConfigFiles`).
- Config file sections (confirmed against engine writer): `/Script/GameplayTags.GameplayTagsSettings` for the
  default settings CDO, `/Script/GameplayTags.GameplayTagsList` for loose normal tag rows and redirects, and
  `/Script/GameplayTags.RestrictedGameplayTagsList` for restricted rows. The writer exports reflected struct
  entries through `FConfigFile`, preserving unrelated section contents (not exact formatting).

### Engine editor module (not called)

`Engine/Plugins/Editor/GameplayTagsEditor/.../GameplayTagsEditorModule.cpp`: `AddNewGameplayTagToINI`
(`:400-567`), `DeleteTagFromINI` (`:570-616`), `RenameTagInINI` (`:851-938`), `UpdateTagInINI` (`:784-849`)
edit the same list objects, but they call `ShowNotification` (Slate toast) and `WarnAboutRestart()`
(`SettingsEditorModule->OnApplicationRestartRequired`), return only bool, have no dry-run, and delete blocks
on Asset Registry referencers without returning the list. We perform the same list edits directly so commands
are structured, dry-runnable, headless-safe and do not trigger restart UI. The engine's restricted/rename
validation loops (`:442-490`, `:650-700`) are mirrored (first qualifier stops the ancestor scan) where safe;
stricter safe refusals are documented in each command.

### Persistence and verification of ini sources

- `UObject::TryUpdateDefaultConfigFile(SpecificFileLocation)` (`Obj.cpp:4037-4053`) calls
  `UpdateSingleSectionOfConfigFile` (`:4000-4035`), which saves the object's class config sections through a
  temporary `FConfigCacheIni` and `FConfigFile::UpdateSections` (`ConfigCacheIni.cpp:7016-7130`). It returns
  `true` for a missing/non-read-only file even if the underlying void `WriteInternal` failed
  (`ConfigCacheIni.cpp:2608-2616,7127-7129` discards the write result). Therefore `true` is **not** proof of
  persistence.
- Engine code mutates the in-memory source list object, calls `TryUpdateDefaultConfigFile(ConfigFileName)`,
  `GConfig->LoadFile(ConfigFileName)` and `Manager.EditorRefreshGameplayTagTree()`. For DefaultTagList the
  in-memory settings CDO is authoritative across refresh; for TagList/restricted sources refresh reloads rows
  from disk (a present key replaces the array; missing key/section leaves the already-mutated array).
- A second refresh is not restart-equivalent for the CDO or a reused list object. Success must be verified
  from an independent disk read and the rebuilt tree. `FConfigFile::Read` disables INI symbol-command
  handling (`ConfigCacheIni.cpp:2216-2219`), so a bare `Read` + `GetArray` misses persisted
  `+GameplayTagList`/`+GameplayTagRedirects` entries. Verification reloads the file operator-aware through
  `GConfig->LoadFile(NormalizedPath)` and reads the expected section/key through
  `GConfig->GetArray(Section, Key, Out, NormalizedPath)` (or an isolated `FConfigCacheIni` loaded from the
  file) for `GameplayTagList`/`RestrictedGameplayTagList`/`GameplayTagRedirects`, then compares parsed
  entries with the expected rows/redirects.

### Redirects (public data only)

- `FGameplayTagRedirect` (`GameplayTagRedirectors.h:19-42`) is `{OldTagName, NewTagName}`. Active redirect
  input is: `GetDefault<UGameplayTagsSettings>()->GameplayTagRedirects` plus every `TagList` source's
  `SourceTagList->GameplayTagRedirects` (restricted lists and DataTables have no redirect array).
- Engine builds the redirect map at `OnEditorRefreshGameplayTagTree`: settings first, then TagList sources;
  it flattens hops within each added array and asserts on conflicting destinations. It does not enforce
  global consistency across arrays/order and redirects always win over an exact node in `RequestGameplayTag`.
  Our commands therefore preflight every active owner: affected alias entries must be updated/removed in all
  owners (all owners must be writable), conflicting old names are refused, and success is verified through
  the exported `UGameplayTagsManager::RequestGameplayTag` (alias resolves to the expected tag) plus the exact
  tree snapshot (old names absent, new names explicit).

### References

- `FGameplayTag`/`FGameplayTagContainer` serialization calls
  `FArchive::MarkSearchableName(FGameplayTag::StaticStruct(), TagName)` (`GameplayTagContainer.cpp:957,1647`);
  package save harvests names (`SavePackage/PackageHarvester.cpp:1319`) and `FPackageDependencyData` turns
  them into `FSearchableNamesDependency` entries (`AssetRegistry/Private/PackageDependencyData.cpp:143-188`).
- `IAssetRegistry::GetReferencers(FAssetIdentifier(FGameplayTag::StaticStruct(), FName(Tag)), Out,
  UE::AssetRegistry::EDependencyCategory::SearchableName)` is what the engine's `DeleteTagFromINI`
  (`GameplayTagsEditorModule.cpp:725-742`) and `GetUnusedGameplayTags` (`:1201-1246`) use. Referencer
  `FAssetIdentifier::ToString()` is `PackageName` or `PackageName.ObjectName` (`AssetIdentifier.h:71-95`);
  referencers are package-level identifiers (not guaranteed object paths).
- `GetReferencers` only reads the current dependency map (`AssetRegistryState.cpp:2252-2280`); tests must
  `ScanFilesSynchronous({Filename}, true)` after saving a referencing asset, and commands refuse non-forced
  reference-gated operations while `IAssetRegistry::IsLoadingAssets()` is true (`EDITOR_NOT_READY`).
- Removing/renaming a tag can also make implicit ancestors disappear (e.g. removing `Root.Leaf` removes
  implicit `Root`). The engine's delete checks those disappearing ancestors
  (`GameplayTagsEditorModule.cpp:658-689`). Reference scans cover every name that stops resolving, plus
  transitive redirect aliases pointing at those names.

### DataTable tag sources

- `PopulateTreeFromDataTable` reads `FGameplayTagTableRow` rows (`Tag`, `DevComment`) and uses
  `GetOutermost()->GetFName()` as source name (`GameplayTagsManager.cpp:1217-1236`); population never marks
  rows restricted, even for derived row structs.
- `UDataTable` (`Runtime/Engine/Classes/Engine/DataTable.h:85-115,240-260,312-316`): `GetRowMap()` is const;
  `UDataTable::RemoveRow` uses the change scope and safely null-checks rows in 5.8
  (`Engine/Private/DataTable.cpp:228-264,498-515`) — use it, not the older direct row-map workaround.
  `AddRow(RowName, RowMemory, RowStruct)` copies the passed row struct.
- Cortex write guards: `FCortexEditorUtils::IsWritableMountedContentPath` (`CortexEditorUtils.cpp:319-352`);
  save with `FSavePackageArgs{TopLevelFlags=RF_Public|RF_Standalone, SaveFlags=SAVE_NoError}` (a refused save
  without `SAVE_NoError` asserts in headless automation); `FCortexEditorUtils::NotifyAssetModified` before
  save so callbacks/composites see the state being persisted.
- Configures a tag table only when it is a unique entry in `UGameplayTagsSettings::GameplayTagTableList`;
  writable only when the table resolves to a non-composite `UDataTable` with a row struct deriving from
  `FGameplayTagTableRow`, its package path is a writable mounted content path (`IsWritableMountedContentPath`),
  the package file exists, and the package is **not** dirty before the command (saving would otherwise
  persist unrelated pending edits).

## Command contract

Common rules:

- All six declarations use `.StrictParams()`; declared string/boolean params must be exact JSON types
  (present with another type → `INVALID_FIELD`; required presence is also enforced by the router). Notes:
  an empty `comment` is valid for `set_gameplay_tag_comment` and `add_gameplay_tag`; required tag/from/to/
  source values cannot be wrong type.
- Tag string validation (`ValidateTagString`):
  1. length < `NAME_SIZE` (1024) and not the `None` sentinel; every dot-separated segment non-empty and not the
     `None` sentinel;
  2. no leading/trailing period or space, no empty segment (`A..B`, `.A`, `A.` refused), no ASCII control
     characters;
  3. no invalid characters per `UGameplayTagsManager::IsValidGameplayTagString(Tag, &ErrorText, nullptr)`
     (engine `InvalidTagCharacters`), and `FName` construction length is pre-validated (avoids editor
     checkf). Internal spaces are allowed unless the project's `InvalidTagCharacters` forbids them (matches
     engine; existing engine-valid names remain addressable).
  Invalid input fails with `INVALID_TAG` before any source lookup or write.
- Source parameter identity: exact `name` returned by `list_gameplay_tag_sources` (validate length/non-empty
  before `FName` lookup). Same string is used as `source`.
- Source model (`FResolvedTagSource`):
  - kind: `ini` (`DefaultTagList`, `TagList`, `RestrictedTagList`), `data_table` (`DataTable`), `native`
    (`Native`);
  - active backing path:
    - `DefaultTagList`: normalized `GetDefault<UGameplayTagsSettings>()->ConfigFileName` (default
      `Config/DefaultGameplayTags.ini`);
    - `TagList`: scan `Manager.GetTagSourceSearchPaths` roots for files named `SourceName`; exactly one match
      = active path, more = ambiguous (non-writable, reason), none = stale (excluded from listing, not
      writable);
    - `RestrictedTagList`: `Manager.GetRestrictedTagConfigFiles` filtered by clean filename == `SourceName`;
      unique = active path, more = ambiguous, none = stale;
    - `DataTable`: source name ⊆ `GameplayTagTableList`, resolved table object path;
    - `Native`: no path.
  - `writable`:
    - ini: active unique path, not read-only (`IPlatformFile::IsReadOnly`), non-empty path, and not DefaultTagList (merged config layers are read-only with a clear reason);
    - data_table: unique configured non-dirty package + compatible non-composite row struct + writable mounted
      content path + existing package file whose resolved package filename is not read-only
      (`IFileManager::IsReadOnly`);
    - native: always false, reason `"native (C++) tags are defined in code and cannot be edited"`.
  - `restricted`: true for `RestrictedTagList` sources.
  - `tag_count`: explicit definitions owned by the source. For ini/data_table, count matches in the source's
    active row record exact tag names (rows with FName tag). For native, count explicit tree nodes whose
    `SourceNames` contains the native source and which have no active writable owner row (tree attribution);
    `exact_count: false`.
  - listing excludes inactive stale ini entries and native sources with no tree attribution; includes active
    ini, configured data_table and attributed native sources, sorted by kind order (`ini`, `data_table`,
    `native`) then case-insensitive name.
- Exact tree snapshot (`BuildTreeSnapshot`): traverse `GetFilteredGameplayRootTags("")` + children, recording
  exact tag name, parent/children, explicit flag, restricted flag, allow-non-restricted-children, comment,
  source names. Exact membership/explicitness/children are read from this snapshot, never redirect-aware
  `FindTagNode`/`IsDictionaryTag`.
- Exact ownership (`CollectDefiningSourcesExact(TagName)`): matching row `Tag == FName(TagName)` in each
  active ini source's row array and each data_table source's rows, plus native attribution when the snapshot
  node is explicit, its source list contains a native source, and no writable source has an exact row
  (`ownership_exact=false` for native). Node membership alone is not ownership.
- Writable source selection for existing tags (`rename`, `remove`, `set_comment`):
  - explicit `source`: must exist actively (`TAG_SOURCE_NOT_FOUND` for unknown/inactive), be writable
    (`TAG_SOURCE_READ_ONLY` with reason), and have an exact row for the tag (`TAG_NOT_FOUND` naming the
    defining sources);
  - without `source`: exactly one writable owner is used; none → `TAG_SOURCE_READ_ONLY` when native sources
    are attributed to the explicit node, else `TAG_NOT_FOUND`; more than one → `AMBIGUOUS_TAG_SOURCE` with
    details listing writable sources.
- Reference scan (`CollectTagReferences(Names)`): for each name plus transitive active redirect aliases
  resolving to any name, call Asset Registry `GetReferencers(FAssetIdentifier(FGameplayTag::StaticStruct(),
  FName(Name)), Out, EDependencyCategory::SearchableName)`. Convert to `{"asset": ToString(), "package":
  PackageName.ToString()}`; sort by `asset`, dedupe; embed at most 100 entries with a truncated flag and full
  count. If `IAssetRegistry::IsGathering()` is true (`IsLoadingAssets()` only covers the initial search and
  misses later mount scans), non-forced reference-gated operations refuse with `EDITOR_NOT_READY`
  (refresh/retry instruction); forced operations proceed and report `references_complete: false` (true when
  not gathering).
- Active redirect map (`CollectActiveRedirects()`): settings CDO redirects first, then each active TagList
  source's `SourceTagList->GameplayTagRedirects`; each entry keeps its owner list object + file path. Flatten
  chains for reference-alias closure. Preflight refuses conflicting redirect targets for the same old name
  across owners (`INVALID_OPERATION` naming owners) and refuses modifying an alias whose owner list is not
  writable (`TAG_SOURCE_READ_ONLY`/`INVALID_OPERATION`).
- Ini mutation protocol (single multi-file transaction, preflight all files first):
  1. snapshot each affected list object's row/redirect arrays, target file existence and exact bytes;
  2. mutate in-memory arrays; for each target file call `TryUpdateDefaultConfigFile(Path)` (failure/read-only
     → restore), `GConfig->LoadFile(Path)`;
  3. verify every target file from an independent operator-aware read (`GConfig->LoadFile(Path)` +
     `GConfig->GetArray(Section, Key, ...)`; section/key per class) matches expected rows/redirects; failure →
     restore;
  4. call `Manager.EditorRefreshGameplayTagTree()`;
  5. verify the rebuilt exact tree (expected explicit names present/absent, comments, children) and
     `Manager.RequestGameplayTag` alias resolution; failure → restore;
  Restore writes back the original bytes/arrays, reloads GConfig, refreshes, re-reads to verify restoration;
  if restoration itself fails, include `rollback_incomplete: true` and a warning instead of claiming rollback.
  New ini source files under `<ProjectConfigDir>/Tags/`: build a transient `UGameplayTagsList`, set
  `ConfigFileName`, add row, write/verify/refresh; delete the file and refresh on failure.
- DataTable mutation protocol: refuse if package dirty before command; snapshot rows as deep copies (row name
  + `UScriptStruct::InitializeStruct` memory copied with `CopyScriptStruct`, so owned fields such as
  `FGameplayTagTableRow::DevComment` `FString` are independent; destroy/free both snapshot sets) and original
  dirty state; `FScopedTransaction`, `Modify`, mutate rows (`AddRow`/`RemoveRow`/in-place fields),
  `NotifyAssetModified` **before** `UPackage::SavePackage(SAVE_NoError)`; on failure restore deep-copied rows
  and dirty state, notify again, return `SAVE_FAILED` (or `rollback_incomplete` note); on success
  `ScanFilesSynchronous({Filename}, true)`, `EditorRefreshGameplayTagTree()`, verify tree state; on
  verification failure restore/rewrite (re-save restored state) and return `SERIALIZATION_ERROR`.
  Row names are not changed by rename/comment; tags live in the `Tag` column.

### `list_gameplay_tag_sources`

No params. Returns `{ "sources": [source objects], "count": N }`, source object:
`{name, kind, path, writable, reason?, restricted, tag_count, exact_count}` (`exact_count` false for native
tree attribution; `reason` omitted when writable).

### `get_gameplay_tag`

Params: `tag` (required string).
- Invalid format → `INVALID_TAG`.
- Exact snapshot lookup for `tag`; if absent:
  - if `Manager.RequestGameplayTag(FName(*Tag), false)` is valid with a different name (active redirect) →
    return the resolved node's details with `redirected: true`, `requested_tag`, canonical `tag`;
  - else `TAG_NOT_FOUND` (mention stale redirect when the public request is invalid but an alias exists).
- Success data:
  ```
  { "tag": "<canonical node tag>",
    "requested_tag": "<input>",
    "redirected": <bool>,
    "comment": "<node DevComment>",
    "explicit": <bool>,
    "restricted": <bool>,
    "allow_non_restricted_children": <bool>,
    "parent_tags": ["<all ancestor tag strings>"],
    "child_tags": ["<direct child node tag strings, capped 200 with child_tags_truncated>"],
    "child_count": <N>,
    "sources": [ { "name", "kind", "path", "writable", "reason?",
                   "defines_explicitly": <bool>, "ownership_exact": <bool> } ... ],
    "source": "<first source that explicitly defines the tag, else first source name, else ''>" }
  ```

### `add_gameplay_tag`

Params: `tag` required; `comment` optional string default `""`; `source` optional string; `restricted`
optional bool default false; `dry_run` optional bool default false.
- Validate tag format → `INVALID_TAG` (length/None/segments before any `FName`).
- Duplicate: if the exact snapshot has an explicit node for `tag` → `TAG_EXISTS`, message names the exact
  defining sources (`CollectDefiningSourcesExact`, falling back to source names on the node when native
  ambiguous), details `{tag, sources}`. Implicit-only parent nodes are allowed. Checked before writability and
  before alias cleanup.
- Target source:
  - explicit `source`: active + writable + kind/restricted match (`restricted=true` requires
    restrictive `RestrictedTagList`; `restricted=false` rejects a restricted source; DataTable rejects
    restricted=true) → else `TAG_SOURCE_NOT_FOUND` / `TAG_SOURCE_READ_ONLY` / `INVALID_OPERATION`.
  - omitted: resolved ini file `ResolveIniFile(Tag, "")` (existing `UCortexSettings::TagPrefixToIniFile`
    prefix map, default `Config/Tags/GameplayTags.ini`) normalized; pick the active unique ini source with
    that path; if none and path equals the default settings file → `DefaultTagList`; if none and path is under
    `<ProjectConfigDir>/Tags/` → new source file (file name not already an active source elsewhere); with
    `restricted=true` require a registered restricted source matching the path (else `INVALID_OPERATION`
    naming `RestrictedConfigFiles`); otherwise `TAG_SOURCE_NOT_FOUND` asking for explicit `source`.
- Restricted hierarchy rules (engine loops `GameplayTagsEditorModule.cpp:442-490`):
  - restricted=true: walk explicit ancestors from nearest to farthest; if one is restricted → allowed
    (stop); if one is non-restricted → `INVALID_OPERATION`;
  - restricted=false: walk explicit ancestors; if restricted and does not allow non-restricted children →
    `INVALID_OPERATION`; if restricted and allows → allowed (stop).
- Active alias cleanup: if an active redirect has `OldTagName == tag`, remove it from every owner (all owners
  must be writable; conflicting targets refused). Done as part of the same ini transaction; DataTable
  targets cannot remove redirects → refuse `INVALID_OPERATION` naming the alias owner.
- `dry_run=true`: validation + planned source/alias removals computed; return
  `{tag, source, kind, path, comment, restricted, dry_run: true, created: false, would_create: true,
    redirects_removed: [...]}`; no write.
- Apply: add row (normal `UGameplayTagsList::GameplayTagList += FGameplayTagTableRow(Tag, Comment)`;
  restricted `FRestrictedGameplayTagTableRow(Tag, Comment, bAllowNonRestrictedChildren=false)`; DataTable
  row with unique row name starting at `Tag` and `Tag`/`DevComment` fields), persist/save per protocol,
  refresh, verify exact explicit node exists and `RequestGameplayTag(tag)` returns `tag` itself.
  Success adds `dry_run: false, created: true`.

### `set_gameplay_tag_comment`

Params: `tag`, `comment` required strings; `source?` optional string.
- Validate tag format → `INVALID_TAG`.
- Resolve writable source defining `tag` (exact rows). Not explicit anywhere → `TAG_NOT_FOUND`; read-only
  native only → `TAG_SOURCE_READ_ONLY`.
- Set `DevComment` on matching row(s) in selected source; persist/save + refresh; verify row/comment on disk
  (ini) or row state (table) and node comment where unambiguous.
- Success: `{tag, source, kind, path, comment, effective_comment}` (`effective_comment` = node comment after
  refresh; may come from a higher-priority defining source).

### `rename_gameplay_tag`

Params: `from`, `to` required strings; `source?`, `dry_run?`, `force?` optional (force default false).
- Validate both formats → `INVALID_TAG`; `from == to` (canonical FName) → `INVALID_OPERATION`; `to` starts
  with `from + "."` → `INVALID_OPERATION`.
- Resolve writable source defining `from` (exact rows). If native sources are attributed to the explicit
  node (`CollectDefiningSourcesExact` native attribution or node SourceNames includes a native source) →
  `INVALID_OPERATION` naming the native source(s): exact native ownership is not publicly resolvable, so a
  redirect could hijack a native/ambiguous definition (unsafe rename refused). Any other active source
  (writable or read-only ini/data_table) also defining `from` → `INVALID_OPERATION` listing them.
- Explicit descendants of `from` (snapshot explicit nodes with prefix `from.`):
  - any descendant defined by a different source → `INVALID_OPERATION` listing tags/sources;
  - if any exist and `force=false` → `INVALID_OPERATION` listing direct explicit children and asking for
    `force=true`;
  - with `force=true` map each explicit descendant `from.<suffix>` → `to.<suffix>`.
  - Validate every generated new name (length/None/segments) before `FName`.
- Mapping validation: reject any old/new canonical `FName` overlap (e.g. `Foo.Bar -> Foo` with child
  `Foo.Bar.Bar -> Foo.Bar`) with `INVALID_OPERATION` before preview; reject targets explicitly defined by
  any source outside the old set with `TAG_EXISTS` naming the owner; validate the final restricted
  hierarchy of every moved definition using the engine loops against the simulated final definition set
  (old removed, new added).
- Disappearing names: full current and final node sets (every explicit tag plus all dot-prefix ancestors);
  final explicit set = current explicit set − old explicit names + new explicit names (other exact owners
  kept); `disappearing_tags = current_nodes - final_nodes`. References = scan(disappearing tags +
  transitive alias closure) with `references`/`reference_count`/`references_truncated`/`references_complete`.
- Alias masking: for every new name, any active alias with `OldTagName == new` masks the new definition and
  must be removed from every owner that has it; if any owner cannot be written → `INVALID_OPERATION` /
  `TAG_SOURCE_READ_ONLY` naming the owner. This applies to every source capability (DataTable, restricted,
  ini).
- Redirect capability: `redirect_owner = selected source's SourceTagList` when non-null (DefaultTagList /
  TagList). RestrictedTagList and DataTable have no redirect list:
  - no-redirect source + references non-empty + `force=false` → `HAS_REFERENCES` (message: source cannot
    leave a redirect; fix references or pass force=true);
  - no-redirect + `force=true` → proceed, `redirect_added: false`.
  - Alias plan across all active redirect owners (every affected owner must be writable; same-Old entries
    with conflicting targets across owners are refused naming owners unless this plan rewrites them):
    - `Old in newNames` → remove entry from every owner;
    - `Old in oldNames` → redirect-capable: upsert `Old -> mapping[Old]` in `redirect_owner` and remove
      same-Old entries from other owners; no-redirect: retarget the existing entry to `mapping[Old]`
      (flatten) instead of leaving a dangling alias;
    - `New in oldNames` → retarget entry to `mapping[New]` (flatten chains).
    Planned edits are part of the same multi-file transaction; verify after refresh that
    `RequestGameplayTag(new)` returns `new` itself for every new name, every redirect-capable old name
    resolves to its mapped new tag, no old name exists in the exact tree, and every remaining alias resolves
    to its planned final target.
- `dry_run=true`: return preview
  ```
  { from, to, source, kind, path, dry_run: true, renamed: false, would_rename: true,
    renamed_tags: [{from, to}, ...] (capped 100 + renamed_tags_truncated),
    references: [...], reference_count, references_truncated,
    references_rewritten: false,
    redirect_added: <bool>, redirects: [{old, new}, ...] (planned added/updated),
    redirects_removed: [{old, new}, ...] }
  ```
- Apply: rename matching rows in selected source (Tag field keeps comment and restricted flag; DataTable row
  names unchanged), apply planned redirect edits, persist all modified files/save table in one protocol,
  refresh, verify exact tree (all new names explicit, all old names absent), public `RequestGameplayTag`
  resolution for each old alias → mapped new tag, and disk verification for every modified ini.
  Success adds `dry_run: false, renamed: true`.

### `remove_gameplay_tag`

Params: `tag` required; `source?`, `dry_run?`, `force?` optional (force default false).
- Validate format → `INVALID_TAG`.
- Resolve writable source defining `tag` (exact rows). Native-only/unspecified not-explicit → `TAG_NOT_FOUND`
  / `TAG_SOURCE_READ_ONLY` (mention redirect target if alias).
- Other exact defining sources → `still_defined_by` (exact names); native-attributed sources also reported
  with `ownership_exact: false` in `still_defined_by_detail`? Keep `still_defined_by` list of source names
  that actually (or may, for native ambiguous) remain; add `native_ownership_uncertain: true` when a native
  source is attributed to the node. Dry run reports what is known; apply reports post-refresh actual
  remaining explicit sources (excluding selected source).
- Disappearing names: full current and final node sets (every explicit tag plus all dot-prefix ancestors);
  final explicit set = current explicit set − tag (kept if another exact owner/native remains). A parent
  kept implicit by a surviving child does not disappear; a tag still defined elsewhere does not disappear.
  `disappearing_tags = current_nodes - final_nodes`.
- Referencers: `referencers` collected for reporting over `tag` + disappearing names + transitive active
  alias closure; the refusal gate uses only disappearing names + alias closure (a surviving implicit parent
  is not a disappearing tag). If gate referencers are non-empty and `force=false` → `HAS_REFERENCES` with
  details `{tag, disappearing_tags, referencers, reference_count, referencers_truncated}` (dry_run also
  refuses). Also refuse `EDITOR_NOT_READY` while `IAssetRegistry::IsGathering()` when the gate applies
  (`!force`); forced operations set `references_complete: !IsGathering()`.
- Redirect cleanup (only for disappearing names): compute transitive alias closure (old names whose redirect
  target chain reaches a disappearing name). Remove all active redirect entries with `OldTagName` or
  `NewTagName` in that closure from every owner; all affected owner lists must be writable (else
  `TAG_SOURCE_READ_ONLY`/`INVALID_OPERATION` naming owners). Preflight all files before mutation.
- `dry_run=true`: success preview `{tag, source, kind, path, dry_run: true, removed: false,
  would_remove: true, referencers, reference_count, referencers_truncated, disappearing_tags,
  still_defined_by, native_ownership_uncertain, child_tags, implicit_after_removal,
  redirects_removed: [{old,new}, ...]}`.
- Apply: remove rows with `Tag == FName(tag)` from selected source (ini array or DataTable rows), remove
  planned redirects, persist/save + refresh in one protocol, verify selected source no longer defines the tag,
  disappearing names absent from exact tree, redirect aliases absent, remaining names still explicit, disk
  state for modified inis; restore on failure (with `rollback_incomplete` note when restoration fails).
  Success adds `dry_run: false, removed: true`, plus post-refresh `still_defined_by`.

## `resolve_tags` dictionary-aware matching

`FCortexDataTableOps::ResolveTags` (`CortexDataTableOps.cpp:1635-1850`) changes from raw string equality to
dictionary resolution so the same loaded table reflects live tag authoring without restart:
- For each requested tag string, bound the string first (length < `NAME_SIZE`, not `None`, no control
  characters) before any `FName` construction; invalid/overlong requests are unresolved without reaching
  the editor `checkf`. Then resolve `Requested = Manager.RequestGameplayTag(FName(*String), false)`
  (redirect-aware). Invalid requests match nothing and are listed in `unresolved_tags`.
- For each row tag value (`FGameplayTag` or each tag of `FGameplayTagContainer`), resolve
  `Stored = Manager.RequestGameplayTag(Value.GetTagName(), false)`; invalid stored tags match nothing.
- A row matches when any resolved stored tag equals a resolved requested tag (canonical
  `ToString()` comparison). `matched_tags` reports canonical resolved strings; `resolved_tags` bookkeeping
  keys are canonical, and `unresolved_tags` still reports the caller's original strings whose canonical
  request did not match.
- Effect: after add, a stored tag resolves to itself and matches; after rename (redirect old→new), both the
  stored old name and a requested old/new name resolve to the new tag and match the same loaded row; after
  removal (with redirects cleaned), the stored tag and requested new name resolve invalid, so the row no
  longer matches. Existing behavior for registered tags is preserved; unregistered raw strings no longer
  match (documented).

## Error codes

Add to `CortexErrorCodes` (`CortexTypes.h`): `TagExists = "TAG_EXISTS"`, `TagNotFound = "TAG_NOT_FOUND"`,
`TagSourceNotFound = "TAG_SOURCE_NOT_FOUND"`, `TagSourceReadOnly = "TAG_SOURCE_READ_ONLY"`,
`AmbiguousTagSource = "AMBIGUOUS_TAG_SOURCE"`. Reuse `INVALID_TAG` (format), `INVALID_FIELD`
(missing/mistyped params), `HAS_REFERENCES` (in-use refusal), `INVALID_OPERATION` (conflicts, restricted
rules, force required, same name, alias/ownership ambiguity), `SAVE_FAILED`, `SERIALIZATION_ERROR`
(post-refresh verification failure), `EDITOR_NOT_READY` (registry still gathering).

## MCP response boundary

The generic formatter can replace oversized responses with `RESPONSE_TOO_LARGE` after native execution. Native
responses cap list fields (references/referencers 100, renamed_tags 100, redirects 100, child_tags 200) with
truncation flags. `MCP/src/cortex_mcp/response.py` adds a dedicated bounded formatter for the four mutating commands (`add`, `rename`, `remove`, `set_comment`)
(like the user-type update formatter): if a success exceeds the 40k budget, preserve the applied outcome
fields (command/tag/from/to/source/kind/path, `dry_run`, `created`/`renamed`/`removed`, counts,
`references_rewritten`, `redirect_added`, truncation flags) and trim optional arrays/long comment echoes
(marking truncation) instead of losing the outcome. MCP contract tests cover success, oversized applied
outcome and `HAS_REFERENCES` refusal delivery through `data_cmd`; oversized `comment`/`effective_comment`
strings are omitted with an explicit success indicator, failed step details are bounded while retaining
`error_code`/`error_message`, and oversized tag step results or aggregate batch payloads inside
`core.batch_query`/`core.batch` use execute-once cursor paging instead of generic truncation.

## Verification plan

Native automation (`Cortex.Data+`, new `Cortex.Data.GameplayTagAuthoring.*` tests) using unique temporary
source dirs registered with `Manager.AddTagIniSearchPath` (cleaned with file deletion +
`Manager.RemoveTagIniSearchPath` asserted + refresh), temporary search-path settings restored, temporary
DataTable assets saved under a writable test root and deleted/marked garbage in cleanup, and a scoped local
`FNativeGameplayTag` (module `CortexTagAuthoringTest`) whose destructor unregisters the native tag; tracked
`Config/Tags/GameplayTags.ini` is never modified:

1. `SourcesAndGet`: temp ini + configured DataTable appear in `list_gameplay_tag_sources` with
   kind/path/writable/exact/tag_count; scoped native source appears with `writable=false`, reason,
   `exact_count=false`; get details/children/redirect resolution; invalid/`None`/overlong/`A..B` → `INVALID_TAG`;
   missing → `TAG_NOT_FOUND`.
2. `AddRenameRemoveRoundTrip`: dry-run no write; apply registers live (serializer accepts tag in
   `add_datatable_row`); duplicate `TAG_EXISTS` naming source; invalid strings rejected before write; comment
   update; same loaded DataTable row: `resolve_tags` matches after add, after rename (stored old name matches
   requested new; requested old resolves to new), and stops matching after remove; saved referencing asset
   scanned into Asset Registry; rename reports references and adds redirect, old alias resolves to new,
   `list_gameplay_tags` shows new not old; remove refuses `HAS_REFERENCES` (dry-run too), force removes and
   cleans redirects; native/scoped tag read-only refusals; read-only ini file → `SAVE_FAILED` without changing
   state; new-file source creation under `Config/Tags` via temporary prefix mapping; persisted ini verified by
   fresh `FConfigFile` read.
3. `TableAndRestrictedSources`: DataTable-backed add/comment/rename/remove round-trip with package save +
   refresh + exact row verification, dirty package refusal; restricted source setup in a temp search path
   (settings section `RestrictedConfigFiles` discovered by search path) add/comment/remove, restricted
   parent/child rules, restricted mismatch refusals; `force` subtree rename with children, overlap/conflict
   refusals.
4. `CommandContract`: all six commands declared with strict params; router refuses unknown/mistyped params;
   dry-run leaves files/table untouched; `resolve_tags` tests added for dictionary-aware behavior and
   `Cortex.Data+` existing suite remains green.

MCP/toolkit/parent sync: regenerate capability fixture + `_fallback_generated.py` (filter optional `anim`
domain), update MCP fixture tests, add MCP tag-authoring response-boundary tests, regenerate toolkit
`cortex-mcp-surface.json` from plugin commit, update toolkit data skill/resources and parent
`docs/systems/cortex-data.md`, bump patch versions (plugin 0.4.114 / MCP 0.2.107 after main's 0.4.113 automation release, toolkit 0.12.74), run
Clang gate, `Cortex.Data+`, MCP non-live pytest, toolkit pytest + surface check.

## Review findings folded (2026-12-20 plan review)

- Removed non-exported `FGameplayTagRedirectors` calls; redirect data is read from public list arrays and
  effective resolution verified through `RequestGameplayTag`.
- Made `resolve_tags` dictionary-aware and tested on the same loaded table across add/rename/remove.
- Added independent disk verification + byte/state snapshots + multi-file preflight + rollback verification.
- Separated tree membership from exact ownership; native ownership ambiguity surfaced (`exact_count:false`,
  unsafe rename refusal, post-refresh remove reporting).
- Active backing paths resolved from live search paths / `GetRestrictedTagConfigFiles`; stale/ambiguous
  sources excluded or non-writable.
- Reference scan covers disappearing tags and transitive alias closure; registry-loading gate added.
- Redirect updates preflight all owners/chains; rename overlap rejected; final restricted hierarchy
  validated.
- Name validation includes length/`None`/control chars and allows engine-valid internal spaces.
- DataTable writability now checks mount/package file/dirty state, uses `RemoveRow`, notifies before save,
  and rollback restores rows.
- MCP bounded formatter preserves tag-authoring outcomes and refuses/errors tested through `data_cmd`.
- Test fixtures use scoped native tag, fresh-file source creation, read-only write failure and verified
  cleanup/restore.
- Second review: operator-aware fresh disk verification (`GConfig->LoadFile` + `GetArray`), deep-copied
  DataTable row rollback + package file writability check, full node-set disappearance simulation with
  separate reporting vs refusal referencers, rename preflights all name owners and alias masking for every
  source capability, `IsGathering()` gate and `references_complete`, `resolve_tags` input length guard,
  native fixture attributed to the real `CortexSandbox` runtime module, and a post-preflight write-failure
  fixture (open reader handle blocking writes while allowing verification reads) proving rollback.
