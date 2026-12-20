# Issue 443: GameplayTag authoring — implementation plan

- **Design:** `Plugins/UnrealCortex/docs/plans/2026-12-20-issue443-gameplay-tag-authoring-design.md`
- **Issue:** https://github.com/etelyatn/UnrealCortex/issues/443
- **Branch:** `Plugins/UnrealCortex`, `feat/issue443-gameplay-tag-authoring`; parent `CortexSandbox` docs
  branch and toolkit branch created during publication.
- **Owner files:**
  - `Source/CortexCore/Public/CortexTypes.h` (5 new error codes)
  - `Source/CortexData/Private/Operations/CortexGameplayTagOps.h` / `.cpp` (six operations + helpers)
  - `Source/CortexData/Private/Operations/CortexDataTableOps.cpp` (`ResolveTags` dictionary-aware matching)
  - `Source/CortexData/Private/CortexDataCommandHandler.cpp` (dispatch + command contract table)
  - `Source/CortexData/Private/Tests/CortexGameplayTagAuthoringTest.cpp` + `...TestTypes.h` (new automation suite; round-trip test covers dictionary-aware `resolve_tags`)
  - `Plugins/UnrealCortex/docs/plans/2026-12-20-issue443-*.md`, `Plugins/UnrealCortex/docs/verification/2026-12-20-issue443.md`
  - `MCP/src/cortex_mcp/response.py` (bounded outcome formatter), MCP fixtures/fallback and new MCP contract test
  - `cortex-toolkit` skill/resources/fixture; parent `docs/systems/cortex-data.md`.

## Steps (TDD: test first, watch red, implement minimal, green, refactor)

1. **Error codes + param/name validation helpers**
   - Add `TagExists`, `TagNotFound`, `TagSourceNotFound`, `TagSourceReadOnly`, `AmbiguousTagSource` to
     `CortexErrorCodes`.
   - Local helpers in `CortexGameplayTagOps.cpp`: strict optional string/bool readers (present field with
     wrong JSON type → `INVALID_FIELD`), `ValidateTagString` (length < `NAME_SIZE`, standalone/segment `None`
     refused, non-empty segments, no leading/trailing dot/space, no control chars, engine
     `IsValidGameplayTagString` for invalid chars; internal spaces allowed), source-name pre-validation.
   - Exact tree snapshot (`BuildTreeSnapshot`) by traversing `GetFilteredGameplayRootTags("")` children:
     exact tag map with parent/children/explicit/restricted/allow/comment/source names; helpers for exact
     dictionary checks and explicit descendant collection.
2. **Source model + active paths + exact ownership + listing/get**
   - `ResolveSources()`: mark `DefaultTagList` read-only (merged config layers); enumerate `Native, TagList, RestrictedTagList, DataTable` with
     `FindTagSourcesWithType`; active path via settings CDO `ConfigFileName` (DefaultTagList), search-path
     scan for `TagList`, `GetRestrictedTagConfigFiles` for `RestrictedTagList`, `GameplayTagTableList` match
     for `DataTable`; writable + reason (`IsReadOnly`, mount guard, dirty package, composite/row-struct
     checks); `tag_count` from exact rows (ini/table) and tree attribution with `exact_count:false` (native);
     exclude stale ini/native entries with no tree attribution; sort deterministically.
   - `CollectDefiningSourcesExact(TagName)` from active source rows + native attribution (exact flag).
   - `list_gameplay_tag_sources`, `get_gameplay_tag` (redirect handling via exact snapshot +
     `RequestGameplayTag`), child cap 200 with `child_tags_truncated`.
3. **Redirect map + reference scan**
   - `CollectActiveRedirects()` from settings CDO + active `TagList` source arrays with owners/paths; chain
     flattening for alias closure; preflight helpers for owner writability/conflicts (no calls to
     non-exported `FGameplayTagRedirectors`).
   - `CollectTagReferences(Names)`: transitive alias closure + Asset Registry `GetReferencers` for
     `FAssetIdentifier(FGameplayTag::StaticStruct(), Name)` with `SearchableName`; dedupe/sort/cap 100;
     `EDITOR_NOT_READY` gate when `IsGathering()` for non-forced reference-gated operations;
     `references_complete: !IsGathering()` for forced reports.
   - Disappearing-name simulation from full node sets (explicit tags expanded with all dot-prefix ancestors)
     before/after; separate reporting referencers from refusal-gating referencers (disappearing names only).
4. **Ini transaction + add/comment**
   - `PersistIniChanges(Changes)` multi-file protocol: preflight writable; snapshot arrays + file existence +
     exact bytes; mutate arrays; `TryUpdateDefaultConfigFile` + `GConfig->LoadFile`; independent operator-aware
     disk verification (`GConfig->LoadFile` + `GConfig->GetArray` for `GameplayTagList` /
     `RestrictedGameplayTagList` / `GameplayTagRedirects` in the object's class section; bare
     `FConfigFile::Read` does not process `+` array entries); refresh; exact tree + `RequestGameplayTag`
     verification; rollback restores bytes/arrays + reloads + refresh + re-reads; `rollback_incomplete` +
     warning if restore fails.
   - New ini file under `Config/Tags`: transient `UGameplayTagsList` write path; cleanup on failure.
   - `add_gameplay_tag`: duplicate `TAG_EXISTS` (exact snapshot, owner names), source resolution (explicit /
     prefix-map / default settings / new file / restricted), restricted hierarchy engine loops, active alias
     removal preflight, dry_run, apply.
   - `set_gameplay_tag_comment`.
5. **Rename + remove**
   - Descendant mappings + `force` required when children exist; generated-name validation; overlap reject;
     target conflict `TAG_EXISTS`; final restricted hierarchy validation; native/other-source conflict refusal.
   - Redirect-capability split (`SourceTagList` non-null): redirect preflight across all owners (update/remove
     aliases old/new and retarget chains), no-redirect sources require force when references exist.
   - `remove_gameplay_tag`: exact owner resolution, disappearing names (tag + implicit ancestors + no other
     exact source), reference refusal `HAS_REFERENCES` (dry_run too), alias closure cleanup across owners,
     still_defined_by/native_ownership_uncertain, implicit_after_removal, dry_run/apply + verification.
6. **DataTable tag source mutation**
   - Resolve configured table via `GameplayTagTableList`; writable checks (non-dirty package, existing file,
     writable mount, non-composite, `FGameplayTagTableRow` child).
   - Row helpers: find rows by `Tag` field; add via `AddRow(RowName, RowMemory, RowStruct)` (UE 5.6 compat
     branch), remove via `DataTable->RemoveRow` (safe in 5.8), edit `Tag`/`DevComment` in place via
     `FGameplayTagTableRow*` view; row-name generation (`Tag`, `Tag_2`, ...).
    - Snapshot rows as deep copies (row name + `InitializeStruct`/`CopyScriptStruct` owned memory, so
      `FString` fields do not alias) + original dirty state; transaction/Modify; `NotifyAssetModified`
      BEFORE `UPackage::SavePackage(SAVE_NoError)`; restore on save/verify failure; `ScanFilesSynchronous` +
      `EditorRefreshGameplayTagTree`; verify; writable check includes package file not read-only.
7. **Command contract + dispatch + resolve_tags**
   - Register six handlers in `FCortexDataCommandHandler::Execute`.
   - Add six `FCortexCommandInfo` entries with `.StrictParams()` and exact param descriptions; keep existing
     tag declarations untouched.
   - Change `FCortexDataTableOps::ResolveTags` to canonicalize stored and requested tags through
     `UGameplayTagsManager::RequestGameplayTag` (redirect-aware), invalid tags never match, `matched_tags`
     canonical, `unresolved_tags` original strings.
8. **Native automation tests (new suite with four tests)**
   - Test fixture: unique temp dir under `Saved/CortexGameplayTagAuthoring/<guid>/` with ini source files
     (normal + restricted config section/file when needed); `Manager.AddTagIniSearchPath(Dir)` +
     `EditorRefreshGameplayTagTree`; cleanup deletes temp files, restores settings arrays/prefix map,
     deletes temporary DataTable assets, `Manager.RemoveTagIniSearchPath(Dir)` asserted, refresh.
   - Scoped local `FNativeGameplayTag` attributed to the real project runtime module `CortexSandbox`
     (PluginName `CortexSandbox`, ModuleName `CortexSandbox`, unique tag) for native source/refusal tests;
     no permanent legacy native tag additions and no unknown/editor module ensures.
   - Write-failure fixture after preflight: hold an open reader handle without write sharing on the target
     ini so preflight passes, our verification reads still work, and persistence writer creation fails;
     assert `SAVE_FAILED`, restored rows/disk, and `rollback_incomplete` is not claimed as success.
   - Saved referencing DataTable asset (row struct with `FGameplayTag` field defined in
     `CortexGameplayTagAuthoringTest.cpp` generated header or a local test types header) + `ScanFilesSynchronous`
     to assert referencer detection; same loaded DataTable row for `resolve_tags` round trip.
   - Tests: `SourcesAndGet`, `AddRenameRemoveRoundTrip`, `TableAndRestrictedSources`, `CommandContractAndRollback`
     (strict params, dry-run no write, read-only ini `TAG_SOURCE_READ_ONLY`, post-preflight write-failure
     `SAVE_FAILED` + rollback, new-file creation under `Config/Tags` via temporary prefix mapping,
     operator-aware fresh disk verification via `GConfig->GetArray`, restored cleanup).
9. **MCP boundary + docs + sync**
   - `response.py`: bounded tag-authoring formatter for the four mutating commands preserving applied
     outcome or refusal fields; new `MCP/tests/test_tag_authoring_contract.py` (oversized applied
     rename outcome and refusal delivery via `data_cmd` router, plus fallback surface).
   - Capabilities fixture + `_fallback_generated.py` regenerated from live editor cache (filter optional
     `anim` domain) or fixture update; bump `plugin_version`; run `sync_fallback.py --fixture --check`.
   - Parent `docs/systems/cortex-data.md`: GameplayTag authoring section, tool table rows, `resolve_tags`
     behavior change. Toolkit: `skills/cortex-data/SKILL.md`, `resources/data-architecture.md`,
     `resources/data-patterns.md`, `resources/mcp-tool-reference.md`, `templates/domains/data.md` and
     `.cortex/domains/data.md`; regenerate `tests/fixtures/cortex-mcp-surface.json` with
     `sync-cortex-mcp-surface.py --plugin <Plugin> --ref <plugin commit> --frozen`.
   - Version bumps in separate commits: plugin 0.4.113 (main automation release) → 0.4.114 (`UnrealCortex.uplugin` Version 134 → 135,
     `VersionName`, `README.md` status line, `MCP/pyproject.toml` 0.2.106 → 0.2.107, `uv lock`); toolkit
     0.12.73 → 0.12.74 in `package.json`, `.claude-plugin/plugin.json`, `.claude-plugin/marketplace.json`
     (metadata + plugin entry), `.codex-plugin/plugin.json`, `.cursor-plugin/plugin.json`.
   - Verification report `Plugins/UnrealCortex/docs/verification/2026-12-20-issue443.md`.

## Verification commands (final head, after last edit)

- UBT build `CortexSandboxEditor Win64 Development` (no editor running; if hot-reload state conflict,
  clear generated state per memory).
- Native tests: `powershell -NoProfile -ExecutionPolicy Bypass -File cli/Testing/RunTests.ps1 -Test "Cortex.Data+" -Timeout 1800`
  (0 failures, 0 warnings/errors; inspect raw log for unexpected warnings).
- Clang syntax gate on changed C++: `python cli/clang/clang-syntax-check.py`
- MCP: `cd Plugins/UnrealCortex/MCP && uv run --no-sync python scripts/sync_fallback.py --from-fixture --check`
  and non-live pytest (`uv run --no-sync pytest tests/ -m "not e2e and not scenario and not stress"`).
- Toolkit: `pytest tests/ -q`, surface check via `sync-cortex-mcp-surface.py --plugin <Plugin> --ref <commit> --check`
  with plugin env; version-parity shell test.
- Optional live editor cache refresh to regenerate capabilities fixture; only after confirming project name
  on the connection, and shutdown task-owned editor processes afterwards.

## Delivery

- Plugin PR `feat/issue443-gameplay-tag-authoring` reviewed/merged to `main`; toolkit docs PR; parent
  docs/gitlink PR.
- Issue #443: claim (`status: in progress` added 2026-12-20), closure comment with evidence and label
  cleanup; next eligible issue computed by selection order.
