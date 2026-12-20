# Issue 448: performance captures (frame timing, GPU passes, CSV profiler, memory, trace) — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/448
Owner: UnrealCortex — `CortexEditor` (`editor.*` commands). No new domain/module or MCP router is added.

Related docs: `docs/systems/cortex-editor.md`, `cortex-toolkit/resources/mcp-tool-reference.md`,
`cortex-toolkit/skills/cortex-editor/SKILL.md`

## Accepted scope

Extend the existing `editor` domain (allowed by the issue: "Extend the `editor` (or a new `perf`) domain")
with six bounded commands next to `editor.capture_stats`:

| Command | Mode | Purpose |
|---|---|---|
| `editor.get_frame_timing` | deferred (frames or timeout) | Per-frame wall time distribution + game/render/GPU thread split |
| `editor.capture_gpu` | deferred (frames or timeout) | Per-GPU-queue pass timings emitted by the engine's RHI GPU stats |
| `editor.csv_profile` | deferred (seconds or timeout) | CSV profiler capture to a file + inline per-column summary |
| `editor.memory` | synchronous snapshot | Process memory totals + top-N assets/classes by exclusive resource size + JSON report |
| `editor.trace_start` | synchronous | Start Unreal Insights trace (`cpu`/`gpu`/`frame`/`bookmark` channels) to a `.utrace` file |
| `editor.trace_stop` | deferred (flush or timeout) | Stop the Cortex-owned trace and report path, size and duration |

`editor.capture_stats` stays unchanged as the CPU call-tree (per-function stat scope) tool; the new
docs and command declarations state the distinction.

Non-goals from the issue: parsing trace files for analysis ("optional follow-up"), engine source/plugin
changes, new MCP domain tools. The commands are reached through the existing `editor_cmd` router.

## Current source evidence (UE 5.8.3)

- Frame/thread timers: `Runtime/RenderCore/Public/RenderTimer.h:5-27` exports
  `GGameThreadTime`, `GRenderThreadTime`, `GRHIThreadTime` (cycle counts of the last frame, written by
  the viewport/Slate render path). GPU frame cycles: `RHIGetGPUFrameCycles(0)`
  (`Runtime/RHI/Public/DynamicRHI.h:1250`, returns `GGPUFrameTime`). `FStatUnitData`
  (`Runtime/Engine/Public/UnrealClient.h:299`) also exists on the editor viewport client, but its
  fields are updated inside `DrawStat` only while the `stat unit` overlay draws; we sample the engine
  globals directly on the core ticker and measure wall delta between ticker calls, so frame timing does
  not depend on the stat overlay. The thread/GPU globals are process-wide latest-available readings;
  `gpu_ms` is omitted when every sample is zero.
- GPU pass stats (new GPU profiler): `FDynamicStat` creation in
  `Runtime/RHI/Private/GPUProfiler.cpp:855-884` registers per-queue stats with short name
  `STAT_GPU<g>_<Queue><i>_<DisplayName>` and FName number `EType` (0 Busy, 1 Wait, 2 Idle; the number
  is appended as `_N` for non-zero values), group `STATGROUP_GPU<g>_<Queue><i>`, category
  `STATCAT_GPU`, type `ST_double`, values in ms, emitted every frame with `EStatOperation::Set`
  (`GPUProfiler.cpp:1026-1040`). In the stats thread state they are non-stack Set stats; passing
  `OutNonStackStats` to `FStatsThreadState::UncondenseStackStats` returns them per frame
  (`StatsData.cpp:1551-1614`). `FStatNameAndInfo::GetFlag(EStatMetaFlags::IsGPU)` marks them.
  The pass name is the stat description; the queue is the group name without `STATGROUP_`.
  `EType` must be read from `NameAndInfo.GetShortName().GetNumber()` (as the engine renderer itself
  does at `StatsRender2.cpp:1026-1048`), then cleared for naming; the long-name FName number is
  metadata, not the type. The `Queue Total` record (`StatName` `Unaccounted`, description `Queue Total`)
  is emitted even when no individual passes are emitted; it is kept out of the pass list, and
  total-only frames return `NOT_AVAILABLE` rather than summing nested pass times.
- CSV profiler: `Runtime/Core/Public/ProfilingDebugging/CsvProfiler.h:519-529` exposes
  `FCsvProfiler::BeginCapture(frames, folder, filename, flags)` and `EndCapture()` returning
  `TSharedFuture<FString>` resolved with the written filename. `FCsvProfiler` exists only under
  `#if CSV_PROFILER` (enabled by default in non-shipping editor). `BeginCapture` is queued and starts at
  the next `BeginFrame`; `EndCapture` is queued, delayed one frame, and writes the file via
  `FinalizeCsvFile` (processing thread by default; `csv.BlockOnCaptureEnd` defaults to 1 so the game
  thread blocks on `FileWriteBlockingEvent` during finalization; the future resolves the frame after)
  (`CsvProfiler.cpp:4140-4630`). `csv.CompressionMode=1` + non-zero `csv.WriteBufferSize` (default 128 KB)
  forces `.csv.gz`. File layout (`CsvProfiler.cpp:1828-1960,3000-3160`): first header line
  `EVENTS,<series...>` written at the first flush, data rows, a final authoritative
  `EVENTS,<series...>` header at `Finalize`, then `[Key],Value` metadata lines. Early rows/header can
  have fewer columns if series are registered later, so the footer header is authoritative.
  Categories: `GetCategoryIndex`, `EnableCategoryByIndex`, `IsCategoryEnabled`; state APIs:
  `IsCapturing()`, `IsWritingFile()`, `IsEndCapturePending()`, `GetOutputFilename()`, `GetCsvID()`.
- Trace: `FTraceAuxiliary::Start(File, Target, Channels, Options)` (`TraceAuxiliary.h:152`), `Stop()`
  (`:230`), `IsConnected()` (checks `UE::Trace::IsTracing()`), `GetTraceSystemStatus()`,
  `GetTraceDestinationString()`. `Writer_Stop` (`Writer.cpp:1662`) returns false while a start is still
  pending (`GPendingDataHandle != 0`) and asks the writer worker to close otherwise; `Writer_IsTracing`
  stays true until the worker has flushed and closed, so polling `!IsConnected()` proves the file is
  complete. Absolute paths are used as given; a `.utrace` extension is forced
  (`TraceAuxiliary.cpp:1010-1075`); an existing file is refused unless `FOptions::bTruncateFile`
  (which latches globally into `GTraceAuxiliary.bTruncateFile`, so Cortex leaves it false and uses
  unique destinations). `-tracefiletimestamps` can add a timestamp suffix; the effective path is read
  back from `GetTraceDestinationString()` after `Start`. `Start` changes the active channel selection
  before connecting, and `Stop` does not restore it.
- Memory: `FPlatformMemory::GetStats()` (`Runtime/Core/Public/HAL/PlatformMemory.h`) provides
  `UsedPhysical`, `TotalPhysical`, `AvailablePhysical`, `PeakUsedPhysical`, `UsedVirtual`.
  `UObject::GetResourceSizeBytes(EResourceSizeMode::Exclusive)` gives each object's exclusive resource
  size without walking subobjects (`UObject::GetResourceSizeEx` EstimatedTotal recursively counts
  subobjects, so iterating every object with EstimatedTotal double counts). Asset grouping uses the
  outermost package name; class grouping uses the UClass name.
- Output path contract: `FCortexSafeFileContract` (`CortexSafeFileContract.h/.cpp`) resolves write paths
  relative to the project directory and requires them under `Saved/`, `Content/`, or `Config/`, then
  `PrepareWritePath` creates parents and `WriteJsonReportAtomic`/`WriteTextReportAtomic` write atomically.
  This is the same contract used by data/Blueprint report exports. All new file-producing commands use it.
-- Deferred native/MCP timeout: native deferred results set `FCortexCommandResult::DeferredTimeoutSeconds`
  to the command deadline plus cleanup grace (the TCP server drops late completions after its own
  deadline; see `CortexTcpServer.cpp:675,1049-1112` and `capture_stats`). `MCP/src/cortex_mcp/tools/routers.py:89-151`
  computes the socket receive window from `timeout_seconds` for deferred editor commands
  (`editor.capture_stats`, `anim.sample_runtime_pose`, `editor.wait_ready`, ...). New deferred commands
  get both treatments so the client waits past the native deadline.

## Command contracts

All declared params are the complete parameter set (unknown params are refused by the router).
Validation failures return `INVALID_FIELD`; a missing deferred callback on a deferred command returns
`INVALID_OPERATION` before any side effect; concurrent captures that would conflict return
`INVALID_OPERATION`; unmet deadlines return `TIMEOUT` with the capture released.

### `editor.get_frame_timing`

Params:
- `frames` number, integer 1..600, default 60.
- `source` string, `auto` (default), `pie`, or `editor`. `pie` requires an active PIE world
  (`PIE_NOT_ACTIVE` otherwise; also `PIE_NOT_ACTIVE` if `auto` selects `pie` and PIE is not active).
  `auto` selects `pie` while PIE runs, else `editor`. The resolved source is echoed; if PIE ends during
  a PIE-sourced capture the deferred reply is `PIE_TERMINATED`.
- `timeout_seconds` number 1..300, default 30. Overall deadline from command start.

Deferred reply `{source, frame_count, frame_time_ms: {avg, min, p50, p95, p99, max}, fps: {avg, min},
game_thread_ms: {avg, max}, render_thread_ms: {avg, max}, gpu_ms?: {avg, max}, worst_frames:
[{frame_index, ms}], elapsed_seconds}`.

- Sampling: core ticker once per engine frame. The first tick anchors the clock; each later tick yields
  one sample of the displayed engine frame: wall delta since the previous tick (ms), then the engine's
  latest `GGameThreadTime`, `GRenderThreadTime`, and `RHIGetGPUFrameCycles(0)` converted with
  `FPlatformTime::ToMilliseconds`. Frames are engine frames (not PIE world ticks); a fixed-step PIE
  session that ticks its world more than once per engine frame still contributes one rendered frame.
  When the resolved source is `pie`, the capture records the selected PIE world and replies
  `PIE_TERMINATED` if it changes or disappears before completion.
  `gpu_ms` is omitted when every GPU sample is zero (no GPU timing on the platform/RHI).
- Statistics: sorted ascending nearest-rank percentiles (`ceil(p*N)-1`, p in {0.5,0.95,0.99}),
  `fps.avg = 1000/frame_time_ms.avg`, `fps.min = 1000/frame_time_ms.max` (0 guarded).
  `worst_frames` is the top 5 samples by ms, descending. Values rounded to 4 decimals.
- One frame-timing capture at a time. On the deadline, release the ticker and reply `TIMEOUT`
  (context `frames_captured`, `frames_requested`). No PIE required for `editor`/`auto`(editor).
- Reply budget: fixed small object (~1 KB) independent of `frames` (max 600 samples are aggregated
  before replying).

### `editor.capture_gpu`

Params:
- `frames` number, integer 1..600, default 30.
- `passes` string, `top` (default) or `all`.
- `top_n` number, integer 1..200, default 20 (used with `passes=top`).
- `output_path` string, optional JSON report path.
- `timeout_seconds` number 1..300, default 30.

Deferred reply `{frame_count, queue_count, passes: [{name, queue, duration_ms, max_ms}],
truncated, output_path?}`.

- Stats-pipe capture (same thread-ownership/dispatch pattern as `capture_stats`): subscribe on
  `GStatsPipe` to `FStatsThreadState::NewFrameDelegate`; for each frame call `UncondenseStackStats`
  with `OutNonStackStats`, keep messages with `EStatMetaFlags::IsGPU` and `EStatOperation::Set`.
  Decode the stat type from `NameAndInfo.GetShortName().GetNumber()` (0 Busy, 1 Wait, 2 Idle), clear it
  for the base short name, take the pass name from `NameAndInfo.GetDescription()` (fallback: short base
  name with the `STAT_GPU*_` prefix removed), and the queue from `GetGroupName()` without
  `STATGROUP_`. Exclude the `Queue Total` description from passes. Only `EType::Busy` entries are
  reported; `duration_ms` = average per captured frame of the per-frame Busy value, `max_ms` = maximum.
  All passes are collected to build the report; the inline `passes` array is `top_n` entries (`top`)
  or all entries (`all`, capped at 500 with `truncated`), sorted by `duration_ms` desc then name.
- `queue_count` counts distinct queues seen in GPU records (including `Queue Total`). `truncated`
  true when the inline list is capped. If only `Queue Total` records are observed (no individual pass
  records), treat the capture as unavailable; do not synthesize a total or sum the nested inclusive
  pass times.
- If `STATS` is compiled out, the stats pipe is unavailable, or no GPU pass stats are observed during
  the frames (active RHI/platform does not emit GPU pass stats), reply `NOT_AVAILABLE` with a clear
  message. If `output_path` was provided, no report is written in that case.
- `output_path` JSON report: `{frame_count, generated_at, queue_count, passes: <all passes sorted>}`
  written with `WriteJsonReportAtomic` after preparing the path. A write failure replies
  `INVALID_FILE_PATH`/`SAVE_FAILED` instead of a success without the requested file.
- One GPU capture at a time. Success completes only after the stats pipe acknowledges the unsubscribe
  (the plain result carries it through the mailbox); timeout similarly queues the unsubscribe and
  completes `TIMEOUT` only once the pipe acknowledges it (context `frames_captured`,
  `frames_requested`). Shutdown aborts and drains the pipe with the FIFO barrier, as `capture_stats`.

### `editor.csv_profile`

Params:
- `seconds` number 0.5..120, default 2.
- `categories` array of strings, optional (1..64 non-empty names). Each must name an existing CSV
  category (`GetCategoryIndex >= 0`, else `INVALID_FIELD`). Listed categories are enabled for the
  duration of the capture; their previous enabled state is restored when the capture ends, times out,
  or the module shuts down.
- `output_path` string, optional; forced to `.csv` (same extension engine uses).
- `timeout_seconds` number 1..300, default 30.

Deferred reply `{output_path, row_count, column_count, columns: [names...], summary: {column:
{avg, max, p95}}, truncated, duration_seconds}`.

- Refuses `INVALID_OPERATION` when `FCsvProfiler::IsCapturing()`, `IsWritingFile()`,
  `IsEndCapturePending()` or another Cortex CSV capture is active. If `CSV_PROFILER` is compiled out
  replies `NOT_AVAILABLE` before starting. If `csv.CompressionMode` is 1 and `csv.WriteBufferSize` is
  non-zero (the forced `.csv.gz` configuration) replies `INVALID_OPERATION` with the exact reason;
  Cortex captures are kept uncompressed and parseable.
- Resolve/prepare the output path via the safe file contract, default
  `Saved/CortexPerf/csv_<timestamp>.csv`; call `BeginCapture(-1, folder, filename, None)`.
- State machine on the core ticker (game thread):
  `StartQueued` (waiting for the queued `BeginCapture` to apply) -> `Capturing` (verify
  `IsCapturing()` and `GetOutputFilename()` equals the resolved path; record `GetCsvID()`) ->
  `Stopping` (`EndCapture()` called once, `TSharedFuture<FString>` retained) -> complete when the
  future is ready and `!IsCapturing()`/`!IsWritingFile()`.
  If `GetOutputFilename()` becomes a different path or `IsCapturing()` turns false without Cortex
  requesting stop, fail with `INVALID_OPERATION`/`SAVE_FAILED` without a fabricated summary.
  If the start never applies after a few frames, or `EndCapture()` returns an invalid future,
  fail with `SAVE_FAILED`.
- At `seconds` (only while `Capturing`) call `EndCapture()` once. When the future resolves, read the
  actual filename from the future and parse the file: the **final** `EVENTS,<columns...>` footer line
  is the authoritative column list (late series can exist only there); data rows are the non-metadata
  lines before it with fewer fields than the footer treated as missing trailing values; metadata lines
  start with `[`. Exclude the leading `EVENTS` column. `row_count` is data rows; `column_count` is the
  full footer series count; `columns` and `summary` contain at most the first 64 series columns
  (`truncated` true when more exist; keeps the reply inside the MCP response budget). Per-column
  `summary` `{avg, max, p95}` uses parsed finite numeric values (nearest-rank p95; columns with no
  numeric values are omitted from `summary`), rounded to 4 decimals. `duration_seconds` is elapsed
  capture time.
- `CVarCsvBlockOnCaptureEnd` defaults to 1: `EndCapture`'s finalization frame blocks the game thread
  while the processing thread writes the file, so the ticker deadline can be observed after that
  block; the ticker still re-checks the deadline on the next tick. On `timeout_seconds` before
  `seconds` or before the future resolves: request `EndCapture()` once (if `Capturing`), wait for the
  future up to a 5 s hard-stop grace so the capture is stopped before replying, restore categories,
  release the capture, and reply `TIMEOUT` with `output_path` context. If a Start is still queued at
  timeout, wait for it to apply and immediately stop it; never return leaving a queued Start that
  would begin an uncancelled capture. If the future remains pending after the hard grace, complete
  `TIMEOUT` with a clear message; the engine write is independent of module code.
- Categories: store the previous enabled state only for categories Cortex turns on
  (`EnableCategoryByIndex(index, true)` when previously false) and restore exactly those on every
  completion/timeout/shutdown path.

### `editor.memory`

Params:
- `detail` string, `classes` (default), `assets`, or `summary`.
- `top_n` number, integer 1..100, default 20 (ignored for `summary`).
- `output_path` string optional; forced to `.json`.

Synchronous reply `{detail, total_used_mb, total_physical_mb, available_physical_mb, peak_used_mb,
top_n, top_entries: [{name, mb, count}], total_entries, report_path, truncated}`.

- Totals from `FPlatformMemory::GetStats()` in MiB (rounded 4). `top_entries` empty for `summary`.
- For `classes`/`assets`: iterate `TObjectIterator<UObject>`, skip invalid objects and objects whose
  outermost package is not a real package (`/Script/`, `/Temp/`, `/Memory/`, `/Engine/Transient`,
  `PKG_CompiledIn`, or `RF_Transient`). Sum `GetResourceSizeBytes(EResourceSizeMode::Exclusive)` and
  count objects. `classes` keys by `Obj->GetClass()->GetName()`; `assets` keys by outermost package
  name. Sort by MiB desc then count desc then name; return `top_n`; report all groups (up to a 5000
  group cap, `truncated` when exceeded). Entries with zero bytes are kept only if no positive entries
  exist.
- Always writes a JSON report via `WriteJsonReportAtomic` (default
  `Saved/CortexPerf/memory_<timestamp>.json`): `{generated_at, detail, total_used_mb,
  total_physical_mb, available_physical_mb, peak_used_mb, entries: [...], total_entries, truncated}`.
  Invalid output path -> `INVALID_FILE_PATH` per the safe contract; write failure -> `SAVE_FAILED`.

### `editor.trace_start`

Params:
- `channels` array of strings optional (1..32 non-empty tokens of `[A-Za-z0-9_]`, max 64 chars each);
  omitted means the engine's `default` preset. Joined with commas for `FTraceAuxiliary::Start`.
- `output_path` string optional; forced to `.utrace`; default
  `Saved/CortexPerf/trace_<timestamp>_<ms>.utrace`.

Synchronous reply `{trace_id, path, channels: [...], started_at_seconds}` (`channels` echoes resolved
list; empty/omitted means `["default"]`). `path` is the engine-published effective path read from
`GetTraceDestinationString()` after `Start` (it includes any `-tracefiletimestamps` suffix).

- Refuses `NOT_AVAILABLE` when `FTraceAuxiliary::GetTraceSystemStatus() == NotAvailable` (trace
  compiled out or disabled). Refuses `INVALID_OPERATION` when `FTraceAuxiliary::IsConnected()` (a trace
  is already active or pending, whoever started it) or when a Cortex-owned trace is already active.
- Resolves/prepares the path via the safe contract; refuses an existing destination file with
  `INVALID_OPERATION` (no truncation; never latches the engine's global truncate flag). Snapshots the
  currently active trace channels (`GetActiveChannelsString`) before `Start`. Calls
  `FTraceAuxiliary::Start(File, resolvedPath, channelsJoined, nullptr)`; if it fails, restores the
  channel snapshot and returns `NOT_AVAILABLE` when the status is unavailable, else
  `INVALID_OPERATION` naming the destination. If no effective destination was published, treat it as
  failure and restore channels.
- Records one owned trace `{trace_id (GUID string), path, start_seconds, channels,
  previous_channels, stop_requested}`; `trace_id` is returned and is the only id `trace_stop` accepts.

### `editor.trace_stop`

Params:
- `trace_id` string required.
- `timeout_seconds` number 1..120, default 15.

Deferred reply `{trace_id, path, size_bytes, duration_seconds}`.

- Validates the deferred callback first (`INVALID_OPERATION` when absent); validates `trace_id`
  string and matches the active owned trace (missing/mismatch -> `INVALID_FIELD`; no active owned
  trace -> `INVALID_OPERATION`). Wrong id never stops the active trace.
- Ownership check before stopping: `FTraceAuxiliary::IsConnected()` must be true and
  `GetTraceDestinationString()` must still equal the recorded engine path; if not, the trace ended
  externally or was replaced: clear the owned trace, restore channels, and reply `INVALID_OPERATION`
  (never stop a foreign trace).
- Stop request loop on the core ticker: call `FTraceAuxiliary::Stop()`; while it returns false because
  the start is still pending, re-check ownership/destination and retry on the next tick (bounded by
  `timeout_seconds`; the writer worker resolves pending starts on its own). Once it returns true,
  restore the channel snapshot (after the writer is closing), then wait until
  `!FTraceAuxiliary::IsConnected()` and the file exists with a stable size (> 0) for two consecutive
  ticks. Replies success with `size_bytes = IFileManager::FileSize(path)` and
  `duration_seconds = stop-time - start_seconds` (rounded 4; strictly positive fractional seconds).
  If the stop request never succeeds within `timeout_seconds`, reply `TIMEOUT` with the destination
  and stop state in context; the ticker has called `Stop()` on every attempt. If the writer has not
  finalized within `timeout_seconds` after `Stop()` succeeded, reply `TIMEOUT` with `path` context;
  the trace is already stopped (never left running). Clear the owned trace before invoking the
  callback on every exit.
- On module shutdown an owned trace is stopped (`FTraceAuxiliary::Stop()`); if pending, ownership is
  retained only for a best-effort retry until module teardown, never left intentionally running.

## Lifecycle, concurrency, and shutdown

- Each capture family has its own module-wide active guard; different families may run concurrently
  except where the engine itself forbids it (CSV capture is global; trace is global).
- All four deferred commands (`get_frame_timing`, `capture_gpu`, `csv_profile`, `trace_stop`) receive
  and forward their deferred callback, validate its presence before side effects, set
  `DeferredTimeoutSeconds = timeout_seconds + cleanup grace` (5 s; CSV uses 10 s for stop/finalize)
  and complete exactly once, clearing the active guard before invoking the callback.
- Each deferred capture releases its ticker/stat subscription on success, timeout, refusal, or module
  shutdown. GPU stats completes only after the stats-pipe unsubscribe acknowledgement.
- `FCortexEditorPerfOps::Shutdown()` runs from `FCortexEditorModule::ShutdownModule` after
  `FCortexEditorStatsOps::Shutdown()`: close admission, complete active callbacks with
  `EDITOR_NOT_AVAILABLE`, remove tickers, restore CSV categories and request stop of owned CSV
  capture/trace, restore trace channels, and drain the stats pipe (same FIFO barrier pattern as
  `capture_stats`) if the GPU capture ever used it.
- TCP disconnect keeps existing behavior (captures still complete or time out); no capture is left
  running after the call ends or after a timeout.

## Python MCP integration

- Native results set `DeferredTimeoutSeconds`; `routers.py::_dispatch_timeout` adds a deferred receive
  window `requested timeout_seconds/default + _DEFERRED_TIMEOUT_MARGIN (30)` for:
  `editor.get_frame_timing` (default 30), `editor.capture_gpu` (default 30),
  `editor.csv_profile` (default 30), `editor.trace_stop` (default 15). `memory` and `trace_start`
  are synchronous and keep the default window.
- `MCP/tests/fixtures/capabilities_cache_full.json` gets the six editor command declarations with
  their params; `MCP/src/cortex_mcp/_fallback_generated.py` is regenerated with
  `scripts/sync_fallback.py --from-fixture`; `test_routers.py` adds timeout cases; contract tests
  verify fixture/param parity and the names projection budget.
- No new MCP tool/domain: `editor_cmd` already exists and `core.capabilities` lists the commands.

## Acceptance ledger

| Criterion (issue) | Design route | Proof (native / live) | Exit condition |
|---|---|---|---|
| 120 PIE frames -> avg/p95/max + game/render/GPU split, response budget | `get_frame_timing` ticker sampling; nearest-rank percentiles | Native test `Cortex.Editor.Perf.FrameTiming` (shape + percentiles + pie requirement + timeout); live MCP call during PIE with 120 frames, inspect fields and size | All fields present, finite, ordered, GPU field on active RHI; response < budget |
| `capture_gpu` top pass names/timings or saved path; unsupported -> `NOT_AVAILABLE` | Stats-pipe `IsGPU` non-stack capture; optional JSON report | Native `Cortex.Editor.Perf.Gpu` (declarations, refusal, live capture shape or `NOT_AVAILABLE`); live MCP on D3D12 editor/PIE | Non-empty pass list with positive timings or clear `NOT_AVAILABLE`; no log parsing |
| `csv_profile` 2 s -> CSV file + inline summary; `output_path` reported | `FCsvProfiler::BeginCapture/EndCapture` + future parse | Native `Cortex.Editor.Perf.CsvProfile` (file exists, summary numeric, timeout cleanup, invalid category); live MCP 2 s capture | File written, summary present, path reported, capture released |
| `memory` -> total used + top-N assets/classes + report path | `FPlatformMemory::GetStats` + exclusive resource size scan + atomic JSON | Native `Cortex.Editor.Perf.Memory` (classes/assets/summary, report exists/parses, sort, cleanup) | totals positive, top entries sorted, report on disk |
| `trace_start`/`trace_stop` -> `.utrace` with non-zero size and duration; trace channels restored | `FTraceAuxiliary` file start (unique path, existing refused, no truncate latch) + pending-aware stop + worker-flush poll | Native `Cortex.Editor.Perf.Trace` (immediate stop, start/stop, wrong id, concurrency, destination/file size, channel restore); live MCP start/stop | `.utrace` exists, `size_bytes > 0`, `duration_seconds > 0`, prior channels restored |
| None left running after call/timeout | Per-family active guards, deferred `DeferredTimeoutSeconds`, ticker release, stats-pipe unsubscribe acknowledgement + FIFO drain, CSV start/pending/capturing/stopping state machine, trace pending-aware stop | Native tests assert active query false after success, timeout, and refusal; synthetic GPU decoder + CSV footer parser tests; shutdown code path | Active state false and no engine capture/trace remains after each path |
| All declared commands/params discoverable through `editor_cmd` / `core.capabilities` | `FCortexCommandInfo` declarations + fixture/fallback/surface sync | Native declaration test + MCP fixture/param parity + toolkit surface check | All six commands and every param present in live declarations and fixtures |

## Risks and limits

- GPU pass coverage depends on the active RHI/platform emitting the new GPU profiler pass stats;
  unsupported configurations return `NOT_AVAILABLE` rather than guessing from logs. `capture_gpu`
  requires `STATS` (development editor) like `capture_stats`. `Queue Total` is emitted even without
  passes; total-only frames also return `NOT_AVAILABLE`.
- `GGameThreadTime`/`GRenderThreadTime` are updated by the viewport/Slate render path; in a
  headless/minimized editor they can be zero or stale while frame time is still positive. The response
  reports measured values, not synthesized ones. Frame samples are engine frames (core ticker), which
  is the rendered-frame interval even if a fixed-step PIE world ticks multiple times per engine frame.
- CSV inline `columns`/`summary` are capped at 64 series columns (`column_count` + `truncated` report
  the full count) so the reply fits the MCP response budget; the CSV file holds all columns. Cortex
  refuses the forced `.csv.gz` cvar configuration instead of returning a file without a summary.
  Engine finalization can block the game thread for the write duration (`csv.BlockOnCaptureEnd=1`).
- Memory numbers are estimates: process totals come from the OS/engine memory stats and per-object
  numbers from `GetResourceSizeEx(Exclusive)` (does not include GPU-only allocation tracking or Malloc
  pool overhead beyond what each UObject reports).
- `trace_stop` requires the Cortex-owned `trace_id` and verifies the engine destination before
  stopping; a trace already running before `trace_start` is refused, never stopped by Cortex. Trace
  channels are restored to the pre-start active set on failure and after stop.
- Python MCP per-command receive windows cover the native deadlines, with the existing 30 s transport
  margin; a native crash or editor freeze still ends at the client timeout.
- Module shutdown while a CSV `BeginCapture` command is still queued (before the engine's next
  `BeginFrame` consumes it) cannot cancel that queued command through any public `FCsvProfiler` API;
  editor exit ends the process, and normal timeout/failure paths now keep ticking until the queued Start
  applies and is immediately stopped (or until the engine reports the start failed) so timeout/call end
  never leaves a queued Start behind.

## Candidate review resolution

Independent candidate review (`PuzzledSkunk`) checked the implementation against UE 5.8 source:

- **Fixed — CSV queued Start on timeout/failure:** the 3-tick early failure path was removed; while the
  engine queues the Start (or another CSV write/finalize precedes it), the capture keeps ticking with
  `bTimedOut` set so a later Start is immediately stopped and the deferred reply becomes `TIMEOUT`; only
  a processed start with no active capture (writer failure) completes without waiting.
- **Fixed — duplicate `trace_stop` race:** `TraceStop` now rejects while a stop capture is active before
  the destination/ownership check that clears `GOwnedTrace` and restores channels; all stop completion
  paths clear ownership only when the `trace_id` still matches.
- **Fixed — minors:** `capture_gpu` checks `FThreadStats::WillEverCollectData()` and returns
  `NOT_AVAILABLE` when stats collection is disabled; empty `categories: []` is `INVALID_FIELD`; the GPU
  fallback pass name strips `STAT_GPU*_<queue>_`; the trace existing-path fixture creates its parent
  directory; tests cover forced-gzip refusal, duplicate stop refusal, empty categories, fallback naming.
- **Documented limit:** module shutdown while a CSV Start is queued (engine has no cancel API); process
  exit is the only real path and timeout/call-end paths wait for the queued Start as above.
