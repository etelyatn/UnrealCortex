# Issue 448: performance captures — implementation plan

- **Design:** `Plugins/UnrealCortex/docs/plans/2026-12-18-issue448-perf-captures-design.md`
- **Issue:** https://github.com/etelyatn/UnrealCortex/issues/448
- **Branch:** `Plugins/UnrealCortex`, `feat/issue448-perf-captures`
- **Endpoint:** full delivery (implementation, verification, PR, merge, reconciliation, cleanup)
- **Plan review:** independent reviewer (`ShaggyMongoose`) found 8 blockers + 2 minor corrections;
  all verified against UE 5.8 source and folded into the design before implementation:
  1. four deferred callbacks + native `DeferredTimeoutSeconds` (not just Python timeout);
  2. frame sampling is engine frames (ticker) with PIE world identity check, and thread/GPU globals are
     latest-available process-wide readings (provenance corrected; `FStatUnitData` exists on editor
     viewports only under `stat unit` draws);
  3. GPU type decode uses `GetShortName().GetNumber()`, description `Queue Total` excluded from passes
     (total-only -> `NOT_AVAILABLE`), no synthetic total from nested passes;
  4. GPU success/timeout waits for stats-pipe unsubscribe acknowledgement + shutdown FIFO drain;
  5. CSV start/pending/capturing/stopping state machine, ownership via `GetOutputFilename()`/`IsCapturing()`,
     forced `.csv.gz` refused before start, latency of `csv.BlockOnCaptureEnd` noted;
  6. CSV footer header is authoritative, short rows handled, inline columns/summary capped to 64 with
     `column_count`/`truncated`;
  7. trace ownership checks destination before stop, retries `Stop()` while a start is pending, no
     truncate latch, unique destination, bounded lifetime/channel restore;
  8. trace effective path read from `GetTraceDestinationString()` (including timestamp suffix).
  Minor: latent automation tests use callback polling, GPU decoder pure helper tested with synthetic
  Busy/Wait/Idle + Queue Total records, CSV parser pure helper tested with late-column footer.

- **Candidate review:** independent reviewer (`PuzzledSkunk`) found 2 blockers (CSV queued-Start
  timeout/failure/shutdown; duplicate `trace_stop` during an active stop clearing ownership) + 4 minors
  (stats-disabled GPU guard, empty `categories`, GPU fallback name prefix, trace test parent dir and
  missing forced-gzip/duplicate-stop/empty-category cases). Both blockers and all minors were fixed; test
  and clang verification repeated on the corrected head.

## Changes

| File | Change |
|---|---|
| `Source/CortexEditor/Private/Operations/CortexEditorPerfOps.h` | Public ops interface: `GetFrameTiming`, `CaptureGpu`, `CsvProfile`, `Memory`, `TraceStart`, `TraceStop`, `Shutdown`, active-state queries for tests/tools (`IsFrameTimingActive`, `IsGpuCaptureActive`, `IsCsvCaptureActive`, `IsTraceActive`); pure testable helpers `AggregateGpuStatRecords` (synthetic Busy/Wait/Idle + Queue Total + nested pass records) and `ParseCsvProfileText` (footer-authoritative columns, short rows, metadata skip, 64-column cap) |
| `Source/CortexEditor/Private/Operations/CortexEditorPerfOps.cpp` | All six commands per design: strict param parsing; safe output path resolution/atomic JSON report; ticker-based frame timing (PIE world identity check); stats-pipe GPU non-stack capture with short-name type decode, `Queue Total` exclusion, mailbox carrying unsubscribe acknowledgement, pending-aware timeout and shutdown drain; CSV profiler state machine (`StartQueued`/`Capturing`/`Stopping`), ownership checks, future poll, footer-authoritative parse, category restore, forced-gzip refusal; memory snapshot/report; trace unique destination (no truncate), channel snapshot/restore, destination-verified pending-aware stop and stable-size flush poll. Guards compile-gated (`#if STATS`, `#if CSV_PROFILER`, trace status) with clear `NOT_AVAILABLE`/`INVALID_OPERATION` refusals. All four deferred results set `DeferredTimeoutSeconds` (timeout + grace; CSV +10 s) |
| `Source/CortexEditor/Private/CortexEditorCommandHandler.cpp` | Include `CortexEditorPerfOps.h`; dispatch six commands (four deferred: `get_frame_timing`, `capture_gpu`, `csv_profile`, `trace_stop`, forwarding `DeferredCallback`); add `FCortexCommandInfo` declarations with every parameter and description (including `capture_stats` vs `get_frame_timing` distinction) |
| `Source/CortexEditor/Private/CortexEditorModule.cpp` | Call `FCortexEditorPerfOps::Shutdown()` in `ShutdownModule` after `FCortexEditorStatsOps::Shutdown()` |
| `Source/CortexEditor/CortexEditor.Build.cs` | Add `RHI` to private dependencies for `RHIGetGPUFrameCycles` |
| `Source/CortexEditor/Private/Tests/CortexEditorPerfCaptureTest.cpp` | New automation tests under `Cortex.Editor.Perf.*`, using bounded latent callback-polling stages: declarations/invalid params/missing-deferred-callback refusals; pure decoder tests (GPU Busy/Wait/Idle + Queue Total -> passes only, total-only -> NOT_AVAILABLE; CSV footer with late series, short rows, metadata, numeric summary, 64-column cap); `FrameTiming` (shape/percentiles/source=pie refusal/concurrency/timeout cleanup + active false); `Gpu` (param refusals, capture shape or clear `NOT_AVAILABLE`, active release); `CsvProfile` (file + summary + `output_path`, invalid category, concurrency, timeout stops/restores + active false); `Memory` (classes/assets/summary, top-N sorted, report JSON parse, invalid path/detail); `Trace` (immediate stop, start/stop file size+duration, wrong id, concurrency, existing destination refusal, channel restore), clean file cleanup |
| `MCP/src/cortex_mcp/tools/routers.py` | `_dispatch_timeout`: deferred receive window for `editor.get_frame_timing`, `editor.capture_gpu`, `editor.csv_profile` (default 30 s) and `editor.trace_stop` (default 15 s), plus `_DEFERRED_TIMEOUT_MARGIN` |
| `MCP/tests/test_routers.py` | Parametrized timeout tests for the four new deferred commands (default, requested, malformed values) |
| `MCP/tests/fixtures/capabilities_cache_full.json` | Six editor command entries with params/types/required/descriptions; `plugin_version` bumped by release commit |
| `MCP/src/cortex_mcp/_fallback_generated.py` | Regenerated via `uv run python scripts/sync_fallback.py --from-fixture` |
| `MCP/tests/test_capabilities.py` | Update pinned plugin version assertion in release commit |
| `MCP/tests/test_perf_capture_contract.py` (new) | Fixture entries/param parity for all six commands, deferred commands present, docs notes not stale |
| `cortex-toolkit/resources/mcp-tool-reference.md` | Editor section: document six perf commands, params, response shapes, `capture_stats` vs `get_frame_timing`, safe output path, deferred timeouts, limitations |
| `cortex-toolkit/skills/cortex-editor/SKILL.md` | Add a short performance-triage usage block with the six commands and `capture_stats` distinction |
| `cortex-toolkit/tests/fixtures/cortex-mcp-surface.json` | Re-pinned with `scripts/sync-cortex-mcp-surface.py` from the committed plugin ref |
| `docs/systems/cortex-editor.md`, `docs/systems/INDEX.md` (parent repo) | Document the new `editor.*` commands and behavior; update CortexEditor row description |
| `Plugins/UnrealCortex/docs/verification/2026-12-18-issue448.md` | Verification report with acceptance ledger, commands/results, limits, reviewer findings |
| `UnrealCortex.uplugin`, `Plugins/UnrealCortex/README.md`, `MCP/pyproject.toml`, `MCP/uv.lock` | Patch bump plugin (Version +1 / VersionName) and MCP version in separate release commit after verification |
| `cortex-toolkit/package.json`, `.claude-plugin/plugin.json`, `.claude-plugin/marketplace.json`, `.codex-plugin/plugin.json`, `.cursor-plugin/plugin.json` | Patch bump toolkit in separate release commit |

## Ordered steps (TDD)

1. **Red (native):** add `CortexEditorPerfCaptureTest.cpp` with commands/helpers not yet registered; build editor target; run `Cortex.Editor.Perf+` and confirm failures are missing `UNKNOWN_COMMAND`/declarations or helper symbols, not compile errors.
2. **Red (Python):** add `MCP/tests/test_perf_capture_contract.py` and router timeout cases; run focused pytest (with the venv locked workaround if needed: `.venv/Scripts/python.exe -m pytest` or `uv run --no-sync`) and confirm failures (fixture lacks commands; timeouts return `None`).
3. **Green (C++):** implement `CortexEditorPerfOps`, wire handler dispatch/declarations/module shutdown, add `RHI` dependency. Build `CortexSandboxEditor Win64 Development` with UBT. Run `Cortex.Editor.Perf+` under `RunTests.ps1 -Timeout 1800`; iterate to zero warnings/failures. Also run focused existing `Cortex.Editor.Stats+` to prove `capture_stats` unchanged. Verify native `DeferredTimeoutSeconds` values and forced-gzip/existing-trace refusals in tests.
4. **Green (MCP fixture/tests):** add six command entries to `capabilities_cache_full.json` from the implemented declarations (targeted edit; do not copy the live optional-domain cache), regenerate fallback, run focused pytest (`test_perf_capture_contract.py`, `test_routers.py`, `test_capabilities.py`, `test_capabilities_contract.py`, `test_tool_listing_contract.py`, `test_tool_surface_budget.py`, `test_capability_index.py`) and `sync_fallback.py --from-fixture --check`.
5. **Live acceptance proof (UE + MCP):** start the CortexSandbox editor (no other editor running was observed; confirm port file project/pid), connect via MCP/stdio or raw TCP after `get_status` project check. Run:
   - `editor.get_frame_timing {frames:120, source:auto}` during editor and in PIE (acceptance explicitly says 120 PIE frames: start PIE via `editor.start_pie` and capture 120 PIE frames; also capture editor source).
   - `editor.capture_gpu {frames:10}`; confirm pass names/timings (or documented `NOT_AVAILABLE` only if platform lacks GPU stats, with evidence). Check no log parsing is involved and queue totals are not listed as passes.
   - `editor.csv_profile {seconds:2}`; confirm `output_path`, file exists, footer-authoritative summary numeric and within budget.
   - `editor.memory {detail:classes, top_n:10}` and `{detail:assets, top_n:5}`; confirm report path and entries.
   - `editor.trace_start {}` then wait a second, `editor.trace_stop {trace_id}`; confirm `.utrace` size/duration non-zero and `trace_start` again succeeds; also test immediate stop right after start (pending-stop retry).
   - Exercise timeout cleanup: e.g. `editor.get_frame_timing {frames:600, timeout_seconds:1}` returns `TIMEOUT` and a subsequent capture succeeds; `capture_stats`/other captures work; stop PIE.
   - Record exact responses/sizes/paths in verification report; remove the probe output files created for acceptance unless under `Saved/CortexPerf` (report files are evidence; remove temp ones).
6. **Docs + toolkit:** update parent `docs/systems/cortex-editor.md`/`INDEX.md`; update toolkit `mcp-tool-reference.md` and `cortex-editor` skill; commit plugin; re-pin toolkit surface fixture using `scripts/sync-cortex-mcp-surface.py --plugin <Plugin> --ref HEAD`; run toolkit `test_cortex_tool_names.py`, `test_skill_taxonomy.sh`, version-parity checks.
7. **Version bumps:** separate commits after verification: plugin patch bump (`0.4.109 -> 0.4.110`, Version 130 -> 131, README status, MCP `0.2.102 -> 0.2.103`, `uv lock`, fixture `plugin_version`, `test_capabilities.py`), toolkit patch bump (`0.12.70 -> 0.12.71` all manifests).
8. **Independent candidate review:** review the full diff against source/design; verify findings against source before acting; run affected verification after fixes. Then clang syntax gate on changed C++ units (`python cli/clang/clang-syntax-check.py`; known ~50 min if many units — run targeted/changed files via its path arguments if supported, otherwise full gate while no edits occur).
9. **Publish/merge/reconcile/cleanup:** push branches, open PRs in UnrealCortex, cortex-toolkit, and parent docs (gitlinks + docs; separate scope), confirm checks/head/base, merge, verify merged SHAs, close issue 448 with completion comment, remove `status: in progress`, delete task branches, fast-forward default branches, confirm no leftovers.

## Verification admission (finite exit)

| Proof | Trigger/owner | Exit condition |
|---|---|---|
| Native build | C++ edits | Zero-error editor build |
| `Cortex.Editor.Perf+` (+ `Cortex.Editor.Stats+`) | New/changed commands | All tests pass, zero warnings, expected diagnostics only |
| Focused pytest + fallback check | MCP timeout/fixture edits | Green; fallback generated matches fixture |
| Live MCP acceptance runs | Public route behavior per issue criteria | Each criterion has observed response + file/shape evidence or exact platform gate |
| Clang syntax gate | Required before PR for plugin C++ | Changed units compile (report full-gate timing limit if unavoidable) |
| Candidate review | Full diff | Supported findings fixed and re-verified; retractions checked against source |

## Known verification constraints

- `RunTests.ps1 -Timeout` is a whole-run budget: pass `-Timeout 1800` for `Cortex.Editor+`/`Cortex.Editor.Perf+`.
- `pytest` temp fixture permissions: use `--basetemp=D:/UnrealProjects/CortexSandbox/Saved/task/pytmp`; if `cortex-mcp.exe` locks `.venv`, use `uv run --no-sync` or `.venv/Scripts/python.exe`.
- GPU pass stats are emitted by the new GPU profiler only on supported RHI/platforms; the automation test accepts a documented `NOT_AVAILABLE` only after asserting the decoder unit tests pass, and live acceptance records the observed platform result.
- CSV finalization blocks the game thread by default (`csv.BlockOnCaptureEnd=1`); latent tests poll the deferred callback and allow the full deadline + transport grace.
- Live MCP connections must confirm `get_status` `project_name == "CortexSandbox"` before commands; only this task's editor may be used.
