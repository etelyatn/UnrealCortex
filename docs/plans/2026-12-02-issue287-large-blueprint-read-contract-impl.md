# Issue 287 implementation plan

**Goal:** implement the large-Blueprint read contract from
`2026-12-02-issue287-large-blueprint-read-contract-design.md` (the spec; read it first).

**Architecture:** three native owners expose optional file output with a compact summary and keep the shared
40000-character inline rule in the MCP response guard. `umg.get_tree` gains `out_path`; the migration export
returns its two documents inline when no path is given; the rename plan filters its checklist view without
changing the dependent scan or safety checks.

**Tech stack:** UE 5.8 C++ (CortexUMG, CortexBlueprint), Python MCP server (`MCP/src/cortex_mcp`), Unreal
automation tests and pytest.

**Spec:** `Plugins/UnrealCortex/docs/plans/2026-12-02-issue287-large-blueprint-read-contract-design.md`

## Global constraints

- Branch `fix/287-large-read-contract` in `Plugins/UnrealCortex`, based on `origin/main` `c7c00a2d` (0.4.47).
  No worktrees; all shell commands through `rtk` where the repo requires it.
- TDD: write the test, run it RED for the expected reason, implement the minimum, run it GREEN, then run the
  module suite. Do not edit production code before its failing test exists.
- Every new command parameter is declared in the owning `FCortexCommandInfo` table; the router refuses
  undeclared top-level params.
- File output goes through `FCortexSafeFileContract`; a bad path is refused before any asset load or mutation.
- `compile_all` keeps `out_path` required. Do not change `FCortexBPDependentScan`'s children-always contract.
- Point 2 of the issue (`graph.get_subgraph` refusal naming `out_path`) is already satisfied on this base. Do
  not change it; record the existing tests as evidence.
- `cli/Testing/RunTests.ps1` does not build. Every RED and GREEN run is preceded by an editor-target build;
  otherwise a new test is "0 tests found" and production edits run against stale binaries.
- Toolkit propagation follows `cortex-sync-toolkit`: the toolkit submodule is a separate repository and only
  commits locally unless publication is authorized.

## File map

| Area | Files |
|---|---|
| UMG | `Source/CortexUMG/Private/Operations/CortexUMGWidgetTreeOps.cpp`, `Source/CortexUMG/Private/CortexUMGCommandHandler.cpp`, new `Source/CortexUMG/Private/Tests/CortexUMGGetTreeFileOutputTest.cpp` |
| Export | `Source/CortexBlueprint/Private/Operations/CortexBPAssetEnumeration.{h,cpp}`, `Source/CortexBlueprint/Private/Operations/CortexBPMigrationExportOps.{h,cpp}`, `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp`, `Source/CortexBlueprint/Private/Tests/CortexBPMigrationExportTest.cpp` |
| Rename | `Source/CortexBlueprint/Private/Operations/CortexBPRenameMemberOps.cpp`, `Source/CortexBlueprint/Private/Tests/CortexBPRenameMemberTest.cpp`, `Source/CortexBlueprint/Private/Tests/CortexBPRenameMemberTestSupport.h` |
| MCP | `MCP/src/cortex_mcp/response.py`, `MCP/tests/test_pagination_contract.py`, `MCP/tests/fixtures/capabilities_cache_full.json`, `MCP/src/cortex_mcp/_fallback_generated.py` |
| Docs | `Plugins/UnrealCortex/docs/plans/2026-12-02-issue287-*.md`, `Plugins/UnrealCortex/docs/verification/2026-12-02-issue287.md`, parent `docs/systems/cortex-umg.md`, `docs/systems/cortex-blueprint.md` |

## Task 1: `umg.get_tree` optional `out_path`

**Files:**
- Modify: `Source/CortexUMG/Private/Operations/CortexUMGWidgetTreeOps.cpp`
- Modify: `Source/CortexUMG/Private/CortexUMGCommandHandler.cpp`
- Test: `Source/CortexUMG/Private/Tests/CortexUMGGetTreeFileOutputTest.cpp`
- Test: `Source/CortexUMG/Private/Tests/CortexUMGTreeBoundsTest.cpp` (native binding envelope hint)

**Interfaces:**
- Produces: `umg.get_tree` accepts `out_path` (string, optional). With it the response is
  `{asset_path, out_path, total_widgets, returned_widgets, tree_complete, bytes}` and the file is the complete
  previous inline document. Without it the response is unchanged.

- [ ] **Step 1: Write the failing test**

New `Cortex.UMG.GetTree.FileOutput` test, router-driven. Build the fixture tree in
`CortexUMGGetTreeSlotTest.cpp` style (`CanvasPanel` root, `TextBlock` Title, `VerticalBox` List, `Image` Icon).

Assertions:
- Inline `get_tree {asset_path}` succeeds; keep `FCortexSafeFileContract::SerializeCanonicalJson` of `Data`.
- `get_tree {asset_path, out_path}` succeeds; summary has `asset_path`, `out_path` equal to the requested
  absolute path, `total_widgets == 4`, `returned_widgets == 4`, `tree_complete == true`, `bytes > 0`, and no
  `root`.
- Parse the written file and compare canonical JSON to the inline document; it carries `root`, `fingerprint`,
  `total_widgets`.
- `out_path` under `Source/` is refused with `INVALID_FILE_PATH` and writes nothing.
- A nonexistent asset path (e.g. `/Game/Temp/WBP_NoSuch`) plus a bad `out_path` is refused with
  `INVALID_FILE_PATH`, proving path resolution precedes the asset load. Do not omit `asset_path`: `get_tree` is
  not `StrictParams`, and a missing field reaches `FJsonObject::GetStringField` and logs a warning.
- Cleanup: delete the file, `MarkAsGarbage()` the Widget Blueprint package.

Extend `Cortex.UMG.TreeBounds.OversizedCombinedReadRefused` to assert the native envelope carries
`hint` containing `out_path`. The existing test already builds a 120-node tree with a seeded oversized binding
inventory, so it reaches the native refusal without a new heavy fixture.

- [ ] **Step 2: Build and run the test, verify RED**

Build the editor target with the AGENTS.md UBT one-liner (see Task 5 for the exact command; run it in the tool
shell, not `rtk bash -lc`). Then from `D:/UnrealProjects/CortexSandbox`:

`rtk proxy powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.UMG.GetTree.FileOutput' -Timeout 600 }"`

Expected: fail because `out_path` is undeclared/ignored and no file is written; the binding-envelope hint
assertion fails because the envelope has no `hint`.

- [ ] **Step 3: Implement the file route**

In `FCortexUMGWidgetTreeOps::GetTree`:
- Read optional `out_path` after `asset_path`; if present, resolve with
  `FCortexSafeFileContract::ResolveWritePath` before `LoadWidgetBlueprint`.
- Build the tree and fingerprint as today.
- If file output: `WriteJsonReportAtomic(ResolvedOutPath, Data)`; on failure return the write error; otherwise
  return the summary above with `bytes` from `WriteResult.BytesWritten`.
- If inline: keep the existing binding-inventory size check and `Success(Data)`. Add to the bounded envelope
  `hint = "Pass out_path to write the complete tree, including the binding inventory, to a file."`

In `CortexUMGCommandHandler.cpp`, add
`.Optional(TEXT("out_path"), TEXT("string"), TEXT("Write the complete tree JSON to this file (under Project Saved, Content or Config) and return only asset_path, out_path, total_widgets, returned_widgets, tree_complete and bytes; the inline response is refused at 40000 characters when it is not given"))`
to the `get_tree` command info.

- [ ] **Step 4: Build and run the tests, verify GREEN**

Rebuild, then run `Cortex.UMG.GetTree.FileOutput` and `Cortex.UMG.TreeBounds.OversizedCombinedReadRefused`;
expected PASS with no warnings.

- [ ] **Step 5: Commit**

`rtk git add Source/CortexUMG/Private/Operations/CortexUMGWidgetTreeOps.cpp Source/CortexUMG/Private/CortexUMGCommandHandler.cpp Source/CortexUMG/Private/Tests/CortexUMGGetTreeFileOutputTest.cpp && rtk git commit -m "feat(umg): write complete widget trees to out_path"`

## Task 2: `blueprint.export_migration_analysis` optional `out_path`

**Files:**
- Modify: `Source/CortexBlueprint/Private/Operations/CortexBPAssetEnumeration.{h,cpp}`
- Modify: `Source/CortexBlueprint/Private/Operations/CortexBPMigrationExportOps.{h,cpp}`
- Modify: `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp`
- Test: `Source/CortexBlueprint/Private/Tests/CortexBPMigrationExportTest.cpp`

**Interfaces:**
- Produces: `ParseRequest(..., bool bRequireOutPath = true)`; `compile_all` unchanged.
- Produces: `export_migration_analysis` without `out_path` returns
  `{assets:[row...], index:{...}, totals:{...}, by_type:{...}, first_failures:[...]}`; with `out_path` returns
  today's `{out_path, index_path, totals, by_type, first_failures}`.
- Produces: oversize inline returns `{_error:"RESPONSE_TOO_LARGE", reader_complete:false, totals, by_type,
  max_response_chars:40000, hint:"Pass out_path ..."}` as a successful command result.

- [ ] **Step 1: Write the failing tests**

In `CortexBPMigrationExportTest.cpp`:
- In `Cortex.Blueprint.MigrationExport.Refusals`, delete the `missing out_path` case only. That test never calls
  `Fixture.Create`, so its folder is empty; an inline-success assertion belongs in a created fixture.
- Add `Cortex.Blueprint.MigrationExport.Inline`:
  - `Fixture.Create(*this, /*bWithWidget=*/true)`. Run inline on the fixture; run again with `out_path`; parse
    the JSONL file and compare each inline `assets` row canonical JSON with the file row and each
    `index.assets` row with the file index row. Assert `assets` has 3 rows, `index` has 3 rows,
    `totals.total == 3`, and no `out_path`/`index_path` in the inline response.
  - Create a wide Blueprint in the fixture root (`BP_Wide`) with 800 boolean variables, compile and save.
    Inline `paths: [wide]` returns `RESPONSE_TOO_LARGE`, `reader_complete:false`,
    `max_response_chars:40000`, `enumerated == 1`, `analyzed == 1`, `by_type` present, no `assets`, and `hint`
    naming `out_path`.
  - Create two more wide Blueprints in a dedicated subfolder (`/FastFail/BP_WideA`, `/FastFail/BP_WideB`,
    300 boolean variables each). Inline `path_prefix` on that subfolder returns the envelope with
    `enumerated == 2`, `analyzed == 1`, proving the early stop. (Each 300-variable row is already over 40000
    characters.)
  - The single-wide request with `out_path` succeeds and writes both files.
- Cleanup wide assets and report files through `FExportFixture`.

- [ ] **Step 2: Build and run the tests, verify RED**

Build the editor target, then `.\RunTests.ps1 'Cortex.Blueprint.MigrationExport+' -Timeout 1200`.

Expected: the inline case fails because `out_path` is required; the RED failure names `out_path`, not a typo.

- [ ] **Step 3: Implement**

- `ParseRequest`: add `bRequireOutPath`; absent `out_path` is accepted only when false; a present empty
  `out_path` stays `INVALID_FIELD`.
- `FRow`: keep the serialized `Line` in file mode (today's memory profile) and the row JSON object `Payload`
  only in inline mode. `MakeErrorRow`/`ExportOne` take the mode; file mode never keeps a parallel object tree.
- `ExportMigrationAnalysis`: resolve the index path and preserve the previous JSONL only in file mode. Build
  totals/by_type/index rows once. In file mode, write the pair and return the current summary. In inline mode,
  track the serialized row length while building; stop before the row that would push the document over
  40000 characters. If stopped, `CollectGarbage` when anything loaded and return the bounded envelope with
  `enumerated` (assets + not-found paths), `analyzed` (rows built), `by_type` from the registry tags of every
  enumerated asset, `max_response_chars`, and the `out_path` hint. If complete, set `assets`, `index`,
  `totals`, `by_type`, `first_failures` (and the empty-prefix warning) and return success.
- Command table: change `out_path` to `.Optional`; the command and parameter descriptions name both modes
  and the 40000-character refusal. Keep `.StrictParams()`.
- Update the fixture's `export_migration_analysis` description and parameter description in Task 4.

- [ ] **Step 4: Build and run the tests, verify GREEN**

Rebuild, then run `Cortex.Blueprint.MigrationExport+`; expected PASS. Also run
`Cortex.Blueprint.MigrationExport.Refusals` alone to confirm `compile_all`'s required-`out_path` test still
passes.

- [ ] **Step 5: Commit**

`rtk git add Source/CortexBlueprint/Private/Operations/CortexBPAssetEnumeration.h Source/CortexBlueprint/Private/Operations/CortexBPAssetEnumeration.cpp Source/CortexBlueprint/Private/Operations/CortexBPMigrationExportOps.h Source/CortexBlueprint/Private/Operations/CortexBPMigrationExportOps.cpp Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp Source/CortexBlueprint/Private/Tests/CortexBPMigrationExportTest.cpp && rtk git commit -m "feat(blueprint): inline migration exports without out_path"`

## Task 3: `rename_member` dependents checklist filter

**Files:**
- Modify: `Source/CortexBlueprint/Private/Operations/CortexBPRenameMemberOps.cpp`
- Test: `Source/CortexBlueprint/Private/Tests/CortexBPRenameMemberTest.cpp`
- Test support: `Source/CortexBlueprint/Private/Tests/CortexBPRenameMemberTestSupport.h`

**Interfaces:**
- Produces: `dependents` contains only hits with `reference_count > 0` or `unscanned == true`. Blockers still
  name child collisions and overrides.

- [ ] **Step 1: Write the failing assertions**

The child assertion at `CortexBPRenameMemberTest.cpp:271-301` belongs to
`Cortex.Blueprint.RenameMember.SaveGame`, not `Refusals`; name both tests in the runs below.

In `Cortex.Blueprint.RenameMember.SaveGame` (unloaded child collision):
- Replace the current "child is named in the dependents" assertion with:
  `TestFalse("child without references is not a dependents entry", HasPathInDependents(...))` and
  `TestTrue("the child collision names the child", HasPathInBlockerItems(...))`.

In `Cortex.Blueprint.RenameMember.Refusals`:
- In the dry-run blocker block (target `bOther`), assert the loaded child `LoadedChild` (no member reference)
  is absent from `dependents` via `HasPathInDependents`.
- Add a second child `ReferencingChild` of `Owner` with a `Get bTarget` node in its event graph, compiled. In a
  dry run (or refusal details), assert it is present in `dependents` with `reference_count > 0`. This proves
  the filter is by references, not `Role == "child"`.
- Keep the existing referencer assertions with non-empty references unchanged.
- Add `HasPathInBlockerItems` to the test support header: iterate `blocking[].items` and match a string that
  starts with the asset path.

- [ ] **Step 2: Build and run the tests, verify RED**

Build the editor target, then `.\RunTests.ps1 'Cortex.Blueprint.RenameMember+' -Timeout 900`.

Expected: the new absence assertions fail because the children are currently listed; the presence assertion
passes today (it must keep passing after the filter).

- [ ] **Step 3: Implement**

In `FPlan::AppendTo`, skip a hit when `Hit.References.Num() == 0 && !Hit.bUnscanned`. Filter on references,
not on `Role`, so a child that does reference the member stays listed. Add a comment that the full
`Dependents` list is still used for child collisions/overrides and that blocking details carry those paths.
Do not change `FCortexBPDependentScan`.

- [ ] **Step 4: Build and run the tests, verify GREEN**

Rebuild, then run `Cortex.Blueprint.RenameMember+`; expected PASS. The suite includes SaveGame, Refusals,
Function and the embedded-template tests.

- [ ] **Step 5: Commit**

`rtk git add Source/CortexBlueprint/Private/Operations/CortexBPRenameMemberOps.cpp Source/CortexBlueprint/Private/Tests/CortexBPRenameMemberTest.cpp Source/CortexBlueprint/Private/Tests/CortexBPRenameMemberTestSupport.h && rtk git commit -m "fix(blueprint): list only member-referencing dependents"`

## Task 4: MCP response policy and capability fallback

**Files:**
- Modify: `MCP/src/cortex_mcp/response.py`
- Modify: `MCP/src/cortex_mcp/tools/routers.py`
- Modify: `MCP/tests/test_pagination_contract.py`
- Modify: `MCP/tests/test_umg_property_bindings.py`
- Modify: `MCP/tests/fixtures/capabilities_cache_full.json`
- Regenerate: `MCP/src/cortex_mcp/_fallback_generated.py`

- [ ] **Step 1: Write the failing Python tests**

- Update `test_umg_tree_oversize_read_refuses_naming_tree_selectors`: assert `"out_path"` is in the
  suggestion and keep the existing selector assertions.
- Add `test_export_migration_analysis_oversize_refusal_names_out_path`: mock a `blueprint` response with a
  large `assets` array, call `export_migration_analysis` without `out_path`, assert `RESPONSE_TOO_LARGE`,
  `reader_complete is False`, no `assets`, `"out_path"` in `_suggestion`, and the payload is under 40000 chars.
- In `test_umg_property_bindings.py`, add a router-level `get_tree {include_property_bindings:true}` case whose
  mocked response has an oversized `property_binding_state`; assert the refusal carries an `out_path`
  suggestion. This covers the branch that previously called `format_response` without the qualified command.

- [ ] **Step 2: Run the tests, verify RED**

`cd Plugins/UnrealCortex/MCP && .venv/Scripts/python.exe -m pytest tests/test_pagination_contract.py -k "umg_tree_oversize or export_migration_analysis_oversize" -q --basetemp=D:/UnrealProjects/CortexSandbox/Saved/task/pytmp`

Expected: the export case fails because the policy is absent; the UMG case fails on the missing `out_path`
suggestion.

- [ ] **Step 3: Implement**

- `_COMPLETE_OR_REFUSE_POLICIES["umg.get_tree"]`: put `out_path` first in the suggestion, then the existing
  selectors.
- Add `_COMPLETE_OR_REFUSE_POLICIES["blueprint.export_migration_analysis"]` naming `out_path` and the
  JSONL/index pair.
- In the `property_binding_state` refusal, add an `out_path` suggestion only when
  `qualified_command == "umg.get_tree"`; `get_widget` keeps its current wording.
- In `routers.py`, pass `qualified_command=qualified` (and `request_params=route_params`) to
  `format_response` in the property-binding read branch. This makes the `umg.get_tree` policy reachable for
  `include_property_bindings=true`.
- Update `MCP/tests/fixtures/capabilities_cache_full.json`: add `out_path` to `umg.get_tree`; mark
  `export_migration_analysis.out_path` optional; update both command and parameter descriptions. Preserve the
  fixture's existing JSON formatting and order.
- Regenerate the fallback: `cd MCP && .venv/Scripts/python.exe scripts/sync_fallback.py --from-fixture`.
  Confirm `scripts/sync_fallback.py --from-fixture --check` exits 0.

- [ ] **Step 4: Run the tests, verify GREEN**

Same command plus
`.venv/Scripts/python.exe -m pytest tests/test_capabilities.py -q --basetemp=D:/UnrealProjects/CortexSandbox/Saved/task/pytmp`.

- [ ] **Step 5: Commit**

`rtk git add MCP/src/cortex_mcp/response.py MCP/src/cortex_mcp/tools/routers.py MCP/tests/test_pagination_contract.py MCP/tests/test_umg_property_bindings.py MCP/tests/fixtures/capabilities_cache_full.json MCP/src/cortex_mcp/_fallback_generated.py && rtk git commit -m "fix(mcp): name out_path for oversized UMG and migration reads"`

## Task 4b: Propagate the surface into cortex-toolkit

**Files (separate submodule, clean at `26dc92f`, 0.12.19):**
- Modify: `cortex-toolkit/resources/mcp-tool-reference.md` (`umg.get_tree`, `graph.get_subgraph`,
  `blueprint.export_migration_analysis`)
- Modify: `cortex-toolkit/resources/umg-patterns.md` (large-tree guidance)
- Re-pin: `cortex-toolkit/tests/fixtures/cortex-mcp-surface.json`
- Possibly modify: `cortex-toolkit/resources/blueprint-development.md` if it repeats the export contract.

- [ ] **Step 1: Read the changed command contract and the toolkit `cortex-sync-toolkit` rules.** Create a branch
  in `cortex-toolkit` before editing.
- [ ] **Step 2: Update the three references** so they name `out_path` for `get_tree` and
  `export_migration_analysis`, and the new inline/40000 rule. `graph.get_subgraph` already has text but confirm
  it names `out_path`.
- [ ] **Step 3: Re-pin the surface fixture** with
  `uv run --frozen --project ../Plugins/UnrealCortex/MCP python scripts/sync-cortex-mcp-surface.py --plugin ../Plugins/UnrealCortex --ref fix/287-large-read-contract`
  from `cortex-toolkit/`.
- [ ] **Step 4: Run the toolkit checks:** `python -m pytest tests/test_cortex_tool_names.py` and
  `bash tests/test-skill-taxonomy.sh`.
- [ ] **Step 5: Commit** on the toolkit branch only; do not push unless publication is authorized.

## Task 5: Documentation and delivery gates

- [ ] Update the design doc if implementation differs, then add
  `Plugins/UnrealCortex/docs/verification/2026-12-02-issue287.md` with the criterion table and exact commands.
- [ ] Append a "Recent Updates (2026-12-02, issue 287)" section to parent `docs/systems/cortex-umg.md` and
  `docs/systems/cortex-blueprint.md`; do not disturb their existing uncommitted sections. Mention the item 2
  reconciliation (already resolved) in the verification report, not as new behavior.
- [ ] Build:
  `ENGINE_PATH=$(python cortex-toolkit/lib/cortex_config.py --project-dir . --get engine.path | tr -d '\r'); export DOTNET_ROOT="$ENGINE_PATH/Engine/Binaries/ThirdParty/DotNet/10.0/win-x64" ...; rtk proxy "$ENGINE_PATH/Engine/Binaries/DOTNET/UnrealBuildTool/UnrealBuildTool.exe" CortexSandboxEditor Win64 Development -Project="$(pwd)/CortexSandbox.uproject" -WaitMutex -FromMsBuild`
  (run in the tool shell, not `rtk bash -lc`).
- [ ] Run `Cortex.UMG+`, `Cortex.Blueprint.RenameMember+`, `Cortex.Blueprint.MigrationExport+`, and
  `Cortex.Blueprint+` (the latter with `-Timeout 1800`), plus the Python fast stage with `--basetemp` under
  `Saved/task/pytmp`.
- [ ] Run `rtk proxy python cli/clang/clang-syntax-check.py` on the changed C++ files.
- [ ] Request an independent code review of the branch against the spec; fix Critical/Important findings with
  RED→GREEN tests, then re-run the affected checks.
- [ ] Re-run `scripts/sync_fallback.py --from-fixture --check` and the toolkit tests after any late surface
  edit.
- [ ] Version bump to 0.4.48 (`UnrealCortex.uplugin`, `README.md`, `MCP/pyproject.toml`, `uv lock`) only when
  the user authorizes publication. The local implementation endpoint does not push, open a PR, or merge.
