# Issue 446: automation test discovery and async runs (`automation` domain) — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/446
Owner: UnrealCortex — new `CortexAutomation` editor module (`automation.*`), Python MCP `automation_cmd`
router, Cortex Toolkit domain, system docs.

Related docs: `docs/systems/cortex-automation.md`, `docs/systems/INDEX.md`,
`cortex-toolkit/skills/cortex-automation/SKILL.md`,
`cortex-toolkit/resources/automation-development.md`

**Plan review:** revised after independent engine and contract reviews (see implementation guide).
The simulation hit and fixes: controller/PIE ownership, stopping phase before freezing results,
bounded diagnostics + separate dirty-package paging, one-shot MCP dispatch, all-command native
router boundary, engine group `Exclude` and safe refusal of tag-filtered groups, module loading
before `NO_MATCHES`, local worker identity verification, and fixture pair for paging + partial
cancellation.
The implemented filter contract refuses configured groups that carry tag filters (the engine's
`FAutomatedTestTagFilter` exposes no expression text, so evaluating it would risk widening a run);
group `Exclude` filters are honored.

## Accepted scope

Add a `CortexAutomation` editor domain (module `CortexAutomation`, namespace `automation`) that answers
"do the project's automation tests pass?" through five commands:

| Command | Mode | Purpose |
|---|---|---|
| `automation.list_tests` | sync read | Filter and page the editor's discoverable automation tests |
| `automation.run_tests` | async start | Validate filters, start the engine automation controller, return a job id immediately |
| `automation.get_run` | sync poll | Compact status/counts + paged test results or dirty packages |
| `automation.cancel_run` | deferred stop | Stop the active run, wait for worker teardown, report partial counts |
| `automation.list_reports` | sync read | List retained run summaries in this editor session (newest first) |

Acceptance (from the issue):

1. `list_tests` filtered by a project prefix returns matching tests and is paginated.
2. `run_tests` with a fast-test filter returns a job id immediately; `get_run` transitions
   `running -> succeeded` with per-test duration and no errors.
3. A deliberately failing test reports `failed` with its error message(s) in `tests[].errors`.
4. A run exceeding `timeout_seconds` is `timed_out`; `cancel_run` stops a running job and reports
   partial results.
5. `get_run` on an unknown job returns `JOB_NOT_FOUND`.

Non-goals / excluded slices:

- **`include_disabled` listing**: UE 5.8 `FAutomationTestFramework::GetValidTestNames` is the only
  public enumerator and drops `EAutomationTestFlags::Disabled` (`Runtime/Core/Private/Misc/AutomationTest.cpp:800-890`).
  The parameter is not exposed rather than accepted and ignored.
- **Unbounded runs**: `run_tests` requires a non-empty `filters` array; no default "run everything".
- **Persisted run reports / engine report export**: the engine only writes report files when
  `-ReportExportPath=` is set (`AutomationControllerManager.cpp:725-800,1147-1160`). Cortex writes
  no content or report files; `list_reports` returns retained in-memory job summaries.
- **Parallel runs**: at most one Cortex run is active; any already-running automation session is
  refused. `run_tests` cannot forcibly interrupt a synchronous test blocking the game thread;
  deadline/cancel are cooperative (an idle-ticking editor stops latent tests within a frame).
- **Remote/multi-device sessions / foreign PIE preservation by custom handling**: only the local
  editor worker (verified by `FApp::GetInstanceId()`) is accepted; active PIE refuses admission.
  Cortex leaves the controller's `KeepPIEOpen` setting unchanged, so the engine's normal
  completion/`StopTests()` cleanup still applies to PIE started by tests.
- **New composite MCP tool**: operations go through the existing `automation_cmd` router.

## Current source evidence (UE 5.8.3)

- **Listing**: `FAutomationTestFramework::GetValidTestNames` (`Runtime/Core/Public/Misc/AutomationTest.h:1170`,
  `Private/Misc/AutomationTest.cpp:800-890`) filters by `RequestedTestFilter`, application context,
  feature support and `Disabled`, then calls `GenerateTestNames`. `FAutomationTestInfo`
  (`AutomationTest.h:299-512`) exposes `FullTestPath`, `DisplayName`, `TestName`, `TestFlags`,
  `SourceFile`, `SourceFileLine`, `TestParameter`, `TestAssetPath`, `TestTags`.
  `SetRequestedTestFilter` is public (`:1216`); the framework starts with `RequestedTestFilter =
  SmokeFilter` (`AutomationTest.cpp:1512`), so the full filter mask must be set before enumeration.
  Configured test modules load through `LoadTestModules()` only when the mask is not smoke-only
  (`AutomationTest.cpp:751-797`); tag mappings load through `LoadTestTagMappings()`. `GetTagsForAutomationTestAsArray`
  returns tags. `GenerateTestNames` may be slow for complex tests; `GetValidTestNames` is synchronous
  and called on the game thread.
- **Engine controller**: `IAutomationControllerModule` (`Developer/AutomationController/Public/IAutomationControllerModule.h`)
  exposes `GetAutomationController()`, `Init()`, `Tick()`. `IAutomationControllerManager`
  (`Public/IAutomationControllerManager.h`) is a virtual interface; the DLL exports only settings
  reflection and `FAutomationResultEmitter`, and engine callers (e.g.
  `Engine/Plugins/Experimental/Toolsets/AutomationTestToolset/Source/AutomationTestToolset/Private/AutomationTestToolsetSubsystem.cpp`)
  call it through the interfaces. `AutomationController` and `AutomationWorker` are loaded and ticked
  once per editor frame (`Runtime/Launch/Private/LaunchEngineLoop.cpp:4910-4920,6025-6045`).
- **Discovery/run flow** (reference: `AutomationTestToolsetSubsystem.cpp`):
  1. `RequestAvailableWorkers(FApp::GetSessionId())` publishes `FAutomationWorkerFindWorkers`; the
     local worker matches `FApp::GetSessionId()` (`Runtime/AutomationWorker/Private/AutomationWorkerModule.cpp:276-300`).
  2. `FindWorkersResponse` adds the device, calls `RequestTests()`, broadcasts `OnTestsAvailable(Ready)`
     (`AutomationControllerManager.cpp:1413-1431`); the test list reply builds reports and broadcasts
     `OnTestsRefreshed` (`:1034-1070,1611-1628`). `FAutomationWorkerMessageBase::InstanceId` is
     `FApp::GetInstanceId()` (`AutomationWorkerModule.cpp:258-268`); the controller exposes
     `GetNumDeviceClusters`, `GetNumDevicesInCluster`, `GetGameInstanceId` (`IAutomationControllerManager.h:257-281`).
  3. The worker's `HandleRequestTestsMessage` calls `LoadTestModules()`, applies the controller's
     `RequestedTestFlags` to the framework, enumerates and replies (`AutomationWorkerModule.cpp:381-392`).
  4. Cortex widens the report tree (`SetFilter(empty)` + `SetVisibleTestsEnabled(true)`), enables the
     selected full paths with `SetEnabledTests`, verifies the actual enabled leaf set by
     `GetEnabledTestNames` by full path, then `SetNumPasses(1)` and `RunTests(true)`. Leaf
     `GetDisplayName()` path equals `GetFullTestPath()` (`AutomationTest.cpp:2000-2040`,
     `AutomationReport.cpp:190-230,580-670`). `SetRequestedTestFlags` immediately calls
     `RequestTests()` (`AutomationControllerManager.h:337-341`); it is called after
     `RequestAvailableWorkers` while the device cluster is empty, so the scheduled request is the
     worker-response one with the new mask (`AutomationControllerManager.cpp:275-329`).
  5. `RunTests(true)` enters `Running` via `ClusterDistributionMask` and broadcasts
     `OnTestsComplete` after `ProcessResults()` sets state `Ready`
     (`AutomationControllerManager.cpp:332-438,508-648,1075-1220`). Use the owned
     `OnTestsComplete` event rather than "state left Running"; verify `GetTestState()==Running`
     immediately after `RunTests(true)`.
  6. Results live on enabled leaf reports: `GetEnabledReports()`, `GetState(cluster, 0)`,
     `GetResults(cluster, 0)` -> `State`, `Duration`, `GetEntries()`, `GetErrorTotal()`,
     `GetWarningTotal()` (`Public/IAutomationReport.h`, `Private/AutomationReport.cpp:442-470,520-560`).
  7. `StopTests()` clears the cluster mask, resets `InProcess` results to `NotRun`, sends worker
     `StopTests`, sets state `Ready`, and (when `bKeepPIEOpen == false`) calls `RequestEndPlayMap()`
     (`AutomationControllerManager.cpp:441-487`; `AutomationReport.cpp:859-879`). Normal completion
     likewise calls `RequestEndPlayMap()` unless `KeepPIEOpen()` (`:622-640`). The worker handles
     `StopTests` asynchronously in its next inbox pass, dequeues latent commands, calls
     `StopTest`, which clears `GIsAutomationTesting` (`AutomationWorkerModule.cpp:68-99,776-785`,
     `AutomationTest.cpp:616-639,666-680,1200-1226`). `KeepPIEOpen`/`SetKeepPIEOpen` are public
     (`IAutomationControllerManager.h:232-237`).
  8. Worker ping timeout checks are disabled for local sessions (`AutomationControllerManager.cpp:646-649,1257-1339`);
     the in-editor timeout is therefore cooperative. A synchronous test that blocks the game thread
     blocks both the controller tick and Cortex's ticker.
- **Ownership hazards**: `GIsAutomationTesting` is only true while an individual test executes
  (`AutomationTest.cpp:1200-1226`), not while the commandline runner is initializing/awaiting
  discovery (`AutomationCommandline.cpp:62-83,446-464`). Discovery resets the device cluster
  (`AutomationControllerManager.cpp:275-303`) and `SetRequestedTestFlags` clears the report tree;
  `SetVisibleTestsEnabled(true)` enables every test. Cortex therefore snapshots the controller's
  current enabled test names before discovery and restores that selection (not "all") after
  terminal, and refuses while `GIsAutomationTesting` or `Running`. Before enabling/running, it
  requires exactly one device matching `FApp::GetInstanceId()`. Active PIE (`GEditor->PlayWorld`)
  refuses admission. Cortex does not override `KeepPIEOpen`: the controller's configured value
  governs its normal completion/`StopTests()` cleanup of PIE started by tests (default false).
- **Filters**: engine commandline syntax (`AutomationCommandline.cpp:136-234`) and
  `AutomationTestToolset.cpp:RunTestsByFilter` flatten `+`-separated alternatives. Semantics come
  from `FAutomatedTestFilterBase::PassesFilter` / `FAutomatedTestFilter::PassesFilter`
  (`AutomationControllerSettings.h:25-181`): `StartsWith:name` appends `.` and matches from start;
  `^name` start; `name$` end; bare `name` substring; `Group:name` appends the configured group's
  full filter objects, whose per-entry `Exclude` and `Tags` predicates apply. FString match defaults
  are case-insensitive (`UnrealString.h.inl:1177-1573`). Cortex implements the name predicates over
  `FAutomationTestInfo::FullTestPath`, honors group `Exclude` entries, and refuses a configured
  group that carries a tag filter (`INVALID_FIELD`) because `FAutomatedTestTagFilter` exposes no
  expression text; the global `Automation.TestTagGlobalFilter` CVar is never applied.
- **Listing snapshot**: `ListTests()` reads the controller's populated report tree when
  `GIsAutomationTesting` is true (the outer commandline runner already enumerated tests), otherwise
  enumerates the framework once with the full filter mask after `LoadTestTagMappings()` and
  `LoadTestModules()` and reuses that per-backend in-memory snapshot for later `list_tests` and
  selection calls until a module load/unload event invalidates it. This avoids repeated engine
  test-module tag re-registration warnings (MetaSound logs thousands on a second enumeration).
  If a newly registered test is still missing, reloading/restarting the editor recovers the listing.
- **Availability/busy**: availability requires editor context, not a commandlet, `WITH_AUTOMATION_TESTS`,
  and loaded `AutomationController`/`AutomationWorker` modules for run; listing requires the same
  availability. `GIsAutomationTesting`, controller `Running`, active Cortex job, or backend cleanup
  (stopped-worker drain, abandoned-discovery drain) -> `AUTOMATION_BUSY`.
- **Dirty packages**: `FCortexDirtyPackageOps::CollectDirtyPackages()` is promoted (header moved to
  `Source/CortexCore/Public/Operations/CortexDirtyPackageOps.h`, class exported with
  `CORTEXCORE_API`) and reused for before/after snapshots.

## Command contracts

All commands use `StrictParams()`; unknown parameters are refused with `INVALID_FIELD`. Error codes:
`INVALID_FIELD`, `INVALID_VALUE`, `JOB_NOT_FOUND`, `NO_MATCHES`, `NOT_AVAILABLE`, new
`AUTOMATION_BUSY`, `JOB_ALREADY_EXISTS`, `INVALID_CURSOR`.

Input bounds: filter/exclude arrays 1..32 entries (exclude may be empty/absent), each string trimmed
length 1..256; job ids 1..128 chars `[A-Za-z0-9._-]`.

### `automation.list_tests`

Params:

- `prefix` (string, optional): case-insensitive `full_name` prefix match (empty = no filter).
- `contains` (string, optional): case-insensitive `full_name` substring match (empty = no filter).
- `limit` (number, optional): integer 1..200, default 50.
- `cursor` (string, optional): decimal offset token returned as `next_cursor`; malformed/out of
  range -> `INVALID_CURSOR`.

Filters compose (prefix AND contains). Results are sorted by `full_name` (case-insensitive, then
case-sensitive tie-break). Response:

```json
{
  "total": 2,
  "returned_count": 1,
  "has_more": true,
  "next_cursor": "1",
  "tests": [
    {
      "full_name": "Cortex.Automation.Fixture.AlphaFast",
      "display_name": "Cortex.Automation.Fixture.AlphaFast",
      "test_name": "Cortex.Automation.Fixture.AlphaFast",
      "flags": ["EditorContext", "EngineFilter"],
      "enabled": true,
      "tags": [],
      "source_file": "...",
      "source_line": 42
    }
  ]
}
```

`flags` is a canonical list of active `EAutomationTestFlags`: application context, features,
priority, filter tier, `SupportsAutoRTFM` and `Disabled` (never present because enumeration drops
disabled tests). `enabled` is always `true` for listed tests. Source fields may be empty.
`next_cursor` is `null` when `has_more` is false.

### `automation.run_tests`

Params:

- `filters` (array of string, required): 1..32 engine filter expressions (`+` OR alternatives;
  tokens: `StartsWith:name`, `^name`, `name$`, `Group:name`, bare substring). Empty expressions or
  anchors with an empty body -> `INVALID_FIELD`; unknown `Group:` -> `INVALID_FIELD`.
- `exclude` (array of string, optional): same syntax; any matching test is removed.
- `timeout_seconds` (number, optional): finite > 0 and <= 3600, default 300. Covers the whole job
  from admission (including synchronous selection; cooperative stop as documented).
- `job_id` (string, optional): caller-chosen id `[A-Za-z0-9._-]{1,128}`; duplicate active or
  retained id -> `JOB_ALREADY_EXISTS` (checked before busy); generated UUID when absent. It is a
  session-scoped recovery handle, not an idempotency key.

Response:

```json
{"job_id": "...", "status": "running", "test_count": 2}
```

Order of checks: params -> job_id duplicate -> availability (`NOT_AVAILABLE`) -> busy
(`AUTOMATION_BUSY`) -> active PIE (`AUTOMATION_BUSY`) -> filter/match selection (`NO_MATCHES`) ->
create job. `run_tests` is one-shot: native `IsInBatch()` refuses (`INVALID_OPERATION`), and the MCP
router dispatches it with `send_command_once` (no replay after dispatch; lost reply ->
  `UNKNOWN_OUTCOME` telling the caller to recover with `get_run` using its chosen `job_id` or
  `list_reports`). `test_count` is the synchronously selected count; cold enumeration may take some
  time on first call and is measured in live smoke. The timeout clock starts before synchronous
  selection, and discovery is additionally capped at 30 seconds.

### `automation.get_run`

Params: `job_id` (string, required); `field` (string, optional, `"tests"` default or
`"dirty_packages"`); `limit` (number, optional, 1..200, default 50); `cursor` (string, optional,
opaque `<field>:<offset>` token from `next_cursor`; mismatched field/malformed/out-of-range ->
`INVALID_CURSOR`). Unknown/evicted job -> `JOB_NOT_FOUND`.

Response (compact summary + one page of the selected field):

```json
{
  "job_id": "...",
  "status": "failed",
  "started_at": "2026-12-20T10:00:00.000Z",
  "elapsed_seconds": 1.25,
  "test_count": 2,
  "counts": {"total": 2, "passed": 1, "failed": 1, "skipped": 0, "running": 0, "not_run": 0},
  "dirty_package_count": 1,
  "field": "tests",
  "tests": [
    {"full_name": "Cortex.Automation.Fixture.AlphaFast", "state": "failed",
     "duration_seconds": 0.012, "errors": ["Injected failure..."], "warnings": [],
     "errors_total": 1, "warnings_total": 0, "errors_truncated": false, "warnings_truncated": false}
  ],
  "returned_count": 1,
  "has_more": true,
  "next_cursor": "tests:1",
  "message": "optional terminal explanation"
}
```

- Summary: `status` `running | succeeded | failed | cancelled | timed_out`; `succeeded` iff the
  run completed normally and `counts.failed == 0`; `failed` for failed tests or infrastructure
  failure; `counts.total == test_count`; test `state` `passed | failed | skipped | running | not_run`.
  `message` appears for infrastructure failure/timeout/cancel explanation. While a job is in the
  stopping/drain phase, `status` stays `running` with `cancel_requested: true` if cancellation was
  requested; terminal state follows once worker teardown is observed.
- `field: "tests"` rows come from `GetEnabledReports()`/report state and
  `FAutomationTestResults::GetEntries()`. To guarantee a page can be retrieved at any limit, each
  test carries at most 10 errors and 10 warnings, each message truncated to 512 characters with
  `errors_total`/`warnings_total` and `*_truncated` flags naming what was bounded. Running jobs
  read live states on demand; terminal results are frozen.
- `field: "dirty_packages"` returns `dirty_packages: [{"package", "file", "preexisting"}]`, paged
  independently with its own cursor; available on terminal jobs (empty while running). It is the
  post-teardown snapshot, each entry flagged `preexisting` if dirty at admission. Cortex never
  saves packages during discovery/run.
- `started_at` is UTC ISO-8601; `elapsed_seconds` is monotonic since admission, frozen at terminal.
- The MCP router uses `format_native_page` for this command: an oversized native page refuses
  complete-or-refuse with no advancing cursor; callers lower `limit` (a single test row is bounded
  by the diagnostics policy above, so `limit: 1` always fits).

### `automation.cancel_run`

Params: `job_id` (string, required). Unknown -> `JOB_NOT_FOUND`. Already-terminal job: returns its
compact summary unchanged (idempotent). Active running job: requests `StopTests()`, enters the
stopping phase, and answers through the native deferred callback once worker teardown is observed
(controller not `Running`, `!GIsAutomationTesting`, at least one tick after the stop request; fallback
grace 10 s marks cancelled with a message and keeps admission locked until teardown drains). Response
is the compact run summary only (`job_id`, `status: "cancelled"`, `started_at`, `elapsed_seconds`,
`test_count`, `counts`, `dirty_package_count`, `message?`) — no test rows, so the mutation result is
bounded and never truncated; fetch per-test detail with `get_run`. Active discovery-phase job: no
worker test exists; marks cancelled immediately with all tests `not_run`, records dirty packages,
and keeps abandoned-discovery drain locking admission. Duplicate cancel while a cancel is already
pending -> `INVALID_OPERATION`.

### `automation.list_reports`

Params: none. Returns `{"count": N, "reports": [...]}` newest first; each entry is compact:
`job_id`, `status`, `started_at`, `elapsed_seconds`, `test_count`, `counts`, `timeout_seconds`,
`dirty_package_count`. No filter echoes. Read-only; at most active job + 32 retained terminal jobs.

## Job lifecycle and backend boundary

```
run_tests
  validate -> duplicate id -> availability -> busy/PIE -> parse filters -> enumerate selected
  snapshot enabled names + dirty baseline
  create job (Discovering) -> backend.StartRun
  return {job_id, running, test_count}
       |
       v  OnTestsRefreshed (deadline checked before dispatch)
  verify single local worker instance + enabled leaf set == selected
  - backend: RunTests(true); verify controller Running (KeepPIEOpen left unchanged)
       |
       v  OnTestsComplete (owned delegate)
  phase Completed
       |
       v  freeze outcomes + dirty snapshot -> restore controller -> terminal succeeded/failed
       +-- deadline -> StopTests -> Stopping(timed_out) -> wait worker teardown -> freeze timed_out
       +-- cancel_run -> StopTests -> Stopping(cancelled) -> wait teardown -> freeze cancelled (deferred reply)
       +-- controller disabled/worker lost -> terminal failed (message)
       +-- discovery > 30 s or overall deadline -> terminal failed/timed_out; drain late reply
```

- `ICortexAutomationBackend` (private) with engine implementation `FCortexAutomationEngineBackend`
  and a deterministic test fake constructed directly by native tests (no global test hook):
  - `IsAvailable`, `IsBusy`, `IsRunCapable`, `ListTests`, `CollectDirtyPackages`
  - `GetPieActive`, `StartRun(JobId, SelectedPaths)`, `PollState` (`Idle | Discovering | Running |
    Completed | Failed | Stopping`, failure reason), `IsStopConfirmed`, `CollectOutcomes`,
    `RequestStop`, `RequestCancelDiscovery`, `Reset`, `IsDraining`, `TickDrain`
- `FCortexAutomationJobManager` owns jobs, filter selection, paging/cursors, clocks
  (`TFunction<double()>` injectable), deferred cancel callbacks, timeout/stop enforcement, result
  snapshotting, dirty baseline/preexisting and 32-terminal retention. It registers a core ticker
  whenever a job is active or backend cleanup is draining; every command also advances `Refresh`.
- Engine backend details:
  - `StartRun`: refuse unavailable/busy/PIE; snapshot controller enabled names (before any reset);
    call `RequestAvailableWorkers(FApp::GetSessionId())`, then `SetRequestedTestFlags(FilterMask)`
    (empty cluster -> sends nothing), subscribe `OnTestsRefreshed` and `OnTestsComplete`; phase
    Discovering with a 30 s discovery cap and the overall deadline.
  - `OnTestsRefreshed` handler: only for an active Discovering job and before deadline; require
    exactly one cluster/device whose `GetGameInstanceId(0,0) == FApp::GetInstanceId()`; set filter
    empty + visible true, `SetEnabledTests(selected)`, read `GetEnabledTestNames` and require the
    enabled set equals selected and is non-empty; `SetNumPasses(1)`; `RunTests(true)`; require
    `GetTestState()==Running` else fail. Any mismatch fails the job before any test runs.
  - `OnTestsComplete`: only from phase Running -> Completed. Ticker also watches for controller
    `Disabled`/worker loss -> Failed (reason) instead of treating it as completion.
  - Outcomes: walk `GetEnabledReports()` leaves, map selected full paths to state/duration/entry
    strings; missing -> `not_run`. Completed/failed/skipped states survive `StopTests()`; the
    in-process test resets to `not_run`. Freeze only after teardown confirmation.
  - Stop confirmation: after `StopTests()`, require controller state != Running and
    `!GIsAutomationTesting`, on a later tick (worker processes `StopTests` in its inbox pass after
    latent commands; `StopTest` clears `GIsAutomationTesting`). Keep admission locked until true.
  - Discovery abort/drain: on cancel/timeout/failure during discovery, keep the refresh
    subscription until the late test-list reply arrives or 30 s drain timeout; `IsBusy`/admission
    stays locked while draining so a stale reply cannot trigger a later job.
  - `Reset` (after terminal freeze and outcome collection): remove delegates; restore controller
    filter to empty, disable visible tests, and re-enable the pre-run enabled name snapshot;
    clear pending state (the controller's `KeepPIEOpen` setting was never changed).
- Native tests call `list_tests` against the real framework (safe under the commandline runner:
  `RequestedTestFilter` is set to the full mask; configured modules are loaded once when not
  inside a running test) and exercise async lifecycle/state/deferred cancel/paging/timeout with the
  fake backend and injected clock. Real engine runs are proven by live MCP smoke in an interactive
  editor using two fixture tests controlled by CVars:
  `Cortex.Automation.Fixture.AlphaFast` (`ShouldFail`) and
  `Cortex.Automation.Fixture.BravoDelay` (`DelaySeconds` latent wait).

## Read-only and safety guarantees

- No content save, transaction, or asset mutation by the domain. Only the engine automation
  controller is driven; tests themselves may touch assets, reported in `dirty_packages` with
  `preexisting` provenance, captured after worker teardown.
- Refuse `GIsAutomationTesting`, controller `Running`, active Cortex job/cleanup, and active PIE.
  Leave the controller's `KeepPIEOpen` setting untouched so the engine's normal completion and
  `StopTests()` cleanup applies to PIE started by tests.
- Verify the local worker instance id before enabling/running; drain abandoned discovery before
  admitting another run; restore the pre-run enabled selection after terminal.
- Bounded: list page max 200, details max 200, diagnostics caps, 32 terminal jobs, input string/
  array bounds, complete-or-refuse native page formatting.
- No game headers/types; module depends only on Core/CortexCore/engine editor modules.

## MCP exposure

- Add `automation` to `CORE_DOMAINS` and a fixed router summary + `automation_cmd` tool guide.
- Add an early `automation` dispatch boundary in `MCP/src/cortex_mcp/tools/routers.py`:
  - `list_tests`/`get_run`: native `limit`/`cursor` owned; `cursor` passed unchanged (never the
    Python cache decoder); native failures formatted with their code; successful response through
    `format_native_page`.
  - `run_tests`: `send_command_once`; batch refusal `_batch_contains_automation_run` (plus native
    `IsInBatch()`), not-dispatched -> `CONNECTION_ERROR` safe-retry hint, dispatched-without-reply
    -> `UNKNOWN_OUTCOME` with `get_run(job_id)`/`list_reports` recovery hint.
  - `cancel_run`/`list_reports`: native dispatch (cancel may be deferred through the standard
    transport); stray pagination fields are rejected natively, never interpreted by the cache.
- Update `MCP/tests/fixtures/capabilities_cache_full.json` from the implemented declarations,
  regenerate `_fallback_generated.py`, add `test_automation_domain.py`, update
  `test_tool_surface_budget.py` tool counts (36 without cache / 40 with all optional domains), and
  keep the 27,000-char surface budget and 280-char router-description caps green.
- Re-pin `cortex-toolkit/tests/fixtures/cortex-mcp-surface.json` after the plugin commit; add the
  toolkit domain skill, resource guide, project template, README/context/setup/catalog/taxonomy
  wiring, and update `docs/systems/python-mcp.md` MCP architecture counts.

## Risks and limits

- **Shared controller singleton**: discovery resets controller reports and selection; Cortex
  refuses while tests run, snapshot-restores the enabled selection, and verifies the local worker.
  Another actor starting a Session Frontend run concurrently is outside Cortex's control.
- **Cooperative timeout/cancel**: cannot interrupt a test that blocks the game thread; `run_tests`
  selection enumeration is synchronous. Both are documented and measured in live smoke.
- **Worker discovery latency/failure**: bounded 30 s discovery timeout and drain; asset registry
  loading is awaited by the engine worker.
- **Skipped/excluded tests**: engine exclude list/environment checks may mark selected tests
  `skipped`; skipped doesn't fail the run.
- **Framework enumeration side effects**: `RequestedTestFilter` is set to the full mask for
  enumeration (as the engine worker does); tag mappings and configured modules load once, and the
  listing snapshot is cached per backend until a module load/unload event. Engine test modules that
  register tags unconditionally can still warn if something outside Cortex enumerates tests again.
- **Test coverage split**: real controller orchestration only runs outside an active automation
  session (by design); native tests prove listing/refusal/fake lifecycle, live MCP smoke proves
  real success/failure/timeout/cancel plus dirty packages.
