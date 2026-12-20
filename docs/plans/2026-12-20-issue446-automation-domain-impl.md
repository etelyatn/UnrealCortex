# Issue 446: automation domain — implementation plan

- **Design:** `Plugins/UnrealCortex/docs/plans/2026-12-20-issue446-automation-domain-design.md`
- **Issue:** https://github.com/etelyatn/UnrealCortex/issues/446
- **Branch:** `Plugins/UnrealCortex`, `feat/issue446-automation-domain`; toolkit branch
  `feat/issue446-automation-domain`; parent docs branch `docs/issue446-automation-domain`
- **Endpoint:** full delivery (implementation, verification, PRs, merge, issue reconciliation, cleanup)
- **Planning depth:** large (new module, new MCP router/domain, cross-repo toolkit + parent docs)
- **Plan review:** two independent reviewers (engine/UE and contract/MCP) reviewed the first plan
  against UE 5.8 and repo source. All supported findings are folded into the design:
  1. worker teardown before terminal freeze (Stopping phase; `OnTestsComplete` for normal
     completion; `GetState()==Running` check; worker-loss distinction);
  2. bounded `get_run`: separate `field: "tests" | "dirty_packages"` paging, 10×512-char diagnostics
     caps with totals/truncated flags, compact `cancel_run` summary, compact `list_reports`;
  3. PIE safety: refuse active PIE and leave controller `KeepPIEOpen` untouched so engine cleanup
     of test-started PIE still runs;
  4. ownership: snapshot/restore enabled selection, verify single local worker instance id, drain
     abandoned discovery, no `RequestEndPlayMap`;
  5. honest cooperative deadlines and OnTestsRefreshed deadline check; cold-enumeration timing measured;
  6. engine-compatible group predicates (`Exclude`/`Tags`), anchor/empty-token refusals, no global tag CVar;
  7. `LoadTestModules()`/tag mappings with full mask before selection;
  8. export `FCortexDirtyPackageOps` (`CORTEXCORE_API`) and public header include path;
  9. one-shot `run_tests` (native `IsInBatch` + MCP `send_command_once` with `UNKNOWN_OUTCOME`),
     `job_id` duplicate checked before busy;
  10. all automation commands dispatched before generic cursor interception; native cursor set uses
      `format_native_page`;
  11. fixture pair `AlphaFast`/`BravoDelay` for pagination + partial cancellation + timeout proof;
  12. release/test fixes: tool-surface counts 36/40, LF test copy inside `cortex-toolkit/tests/`,
      toolkit base 0.12.73 -> 0.12.74, surface drift test run with final plugin SHA,
      python-mcp/setup/README wiring.

## Acceptance ledger

| Request/criterion | Source/runtime evidence | Route and owner | Check and admission basis | Exit condition |
|---|---|---|---|---|
| `list_tests` prefix filter + pagination | UE `GetValidTestNames` + two fixture tests | Implement: `CortexAutomation` list ops + native cursor | `Cortex.Automation.List.*`: real framework lists `Cortex.Automation.Fixture.*`, prefix/contains AND, `limit:1` pages two distinct rows, invalid cursor/limit, deterministic sort; Python router forwards cursor unchanged | All green, zero warnings |
| `run_tests` returns job id immediately; `get_run` `running -> succeeded` with duration/errors | Fake backend state machine + live editor MCP | Implement: job manager + engine backend | Fake tests: phases, counts, duration, errors/warnings, field paging; live smoke: run fixtures (Bravo delay 3 s), observe `running` then `succeeded`; record cold `run_tests` selection time | Unit + live observed |
| Failing test reported `failed` with errors | `AlphaFast` + CVar `ShouldFail`, fake + real outcome mapping | Implement: `GetEntries` classification | Fake test: failed outcome/error strings/status; live smoke: set CVar, run AlphaFast, `tests[].errors` contains injected message | Unit + live observed |
| Timeout -> `timed_out`; `cancel_run` partial results | Deadline/Stopping phase + `StopTests` + worker teardown observation; `BravoDelay` CVar | Implement: ticker/command timeout + deferred cancel | Fake tests (injected clock): timed_out freezes after stop, cancel deferred returns after stop confirmation, completed test survives, in-process becomes `not_run`, cancel on terminal idempotent, duplicate cancel refuses, stop grace fallback; live smoke: timeout 1 s, cancel after Alpha passed/Bravo running (observed in `get_run`) | Unit + live observed |
| Unknown job -> `JOB_NOT_FOUND` | Registry lookup shared by get_run/cancel_run | Implement | Native test via router get_run/cancel_run unknown id asserts `JOB_NOT_FOUND` | Green |
| Safe unbounded/stress refusal | Issue design requirement | Implement: require non-empty `filters`; reject empty tokens/anchors | Native tests: missing/empty filters/no tokens -> `INVALID_FIELD`; no match/exclude-all -> `NO_MATCHES`; group missing/empty never widens; group `Exclude` honored, tag-filtered group refused | Green |
| Read-only content + dirty packages report | Core `FCortexDirtyPackageOps`; baseline snapshot | Implement: export helper; baseline/post snapshot `preexisting`; field page | Native fake tests: baseline/new dirty -> `preexisting` flags, `dirty_packages` field paging/cursor, count; live smoke: dirty fixture package pre/post (if feasible via core dirty packages) shape verified; no save calls in code | Unit + live |
| Busy/unavailable/commandlet -> clear errors | Backend availability/busy/PIE contracts | Implement | Fake tests: unavailable -> `NOT_AVAILABLE`, busy/PIE -> `AUTOMATION_BUSY`; real engine test under active automation proves `run_tests` refuses `AUTOMATION_BUSY`; `IsInBatch` refusal | Green |
| Worker identity, selection restore, PIE cleanup, discovery drain | Engine source evidence in design | Implement | Fake backend tests prove drain-busy admission lock, stop confirmation and backend Reset invocation after terminal; live smoke checks active PIE refusal and a post-run non-busy state; selection snapshot/restore and engine drain internals are source-only evidence | Unit/source + live |
| MCP exposure + one-shot/batch | `CORE_DOMAINS`, fixture, automation boundary, guide | Implement | `test_automation_domain.py` (cursor forwarding, native failures, oversized page no advancing cursor, `run_tests` no replay/`UNKNOWN_OUTCOME`, batch refusal, command contract), budget counts 36/40, focused pytest, fallback check | Green |
| Toolkit + system docs + version bumps | new-domain/sync-toolkit/release rules | Implement | Toolkit pytest/taxonomy/parity, drift test with `CORTEX_PLUGIN_REF=<final plugin sha>`, parent docs PR | Green, merged |

## File map

Plugin (`Plugins/UnrealCortex/`):

| File | Change |
|---|---|
| `Source/CortexCore/Public/Operations/CortexDirtyPackageOps.h` (moved from `Private/Operations/`) + `Private/Operations/CortexDirtyPackageOps.cpp` | Promote helper; export `CORTEXCORE_API` class; same include string for existing consumers |
| `Source/CortexAutomation/CortexAutomation.Build.cs` | New module: `Core`, `CortexCore`, `CoreUObject`, `Engine`, `Json`, `UnrealEd`, `AutomationController`, `AutomationTest` |
| `Source/CortexAutomation/Public/CortexAutomationModule.h`, `Private/CortexAutomationModule.cpp` | Register `automation` / "Cortex Automation" / `1.0.0`; `LogCortexAutomation` |
| `Source/CortexAutomation/Private/CortexAutomationCommandHandler.{h,cpp}` | Dispatch, strict parsing, `GetSupportedCommands()`, injectable backend + clock constructor for tests |
| `Source/CortexAutomation/Private/CortexAutomationErrorCodes.h` | `AutomationBusy`, `JobAlreadyExists`, `InvalidCursor` |
| `Source/CortexAutomation/Private/Operations/CortexAutomationTypes.h` | Listing/outcome/dirty/filter/job structs, backend states |
| `Source/CortexAutomation/Private/Operations/CortexAutomationFilter.{h,cpp}` | Engine-parity token/group parser & matcher (`StartsWith:`, `^`, `$`, `+`, `Group:` with `Exclude`; tag-filtered groups refused), explicit invalid-token refusals, canonical flag names |
| `Source/CortexAutomation/Private/Operations/CortexAutomationBackend.{h,cpp}` | `ICortexAutomationBackend`; `FCortexAutomationEngineBackend` per design (cached per-backend interactive listing invalidated on module changes + controller report-tree listing under `GIsAutomationTesting`, module loading, worker identity, selection snapshot/restore, OnTestsRefreshed/OnTestsComplete, stop/drain confirmation) |
| `Source/CortexAutomation/Private/Operations/CortexAutomationJobManager.{h,cpp}` | Job registry, selection, paging/cursors (`tests:<n>` / `dirty_packages:<n>`), ticker, timeout/stopping, deferred cancel, diagnostics caps, dirty baseline, JSON builders, list_reports |
| `Source/CortexAutomation/Private/Tests/CortexAutomationFixtures.cpp` | `Cortex.Automation.Fixture.AlphaFast` (optional `ShouldFail` error) + `Cortex.Automation.Fixture.BravoDelay` (optional latent `DelaySeconds` wait); both EditorContext\|EngineFilter, pass fast by default |
| `Source/CortexAutomation/Private/Tests/CortexAutomationRegistrationTest.cpp` | Registration, exact command/param contract, unknown command |
| `Source/CortexAutomation/Private/Tests/CortexAutomationListTest.cpp` | Real-framework prefix/contains, two-page pagination, invalid cursor/limit, sort |
| `Source/CortexAutomation/Private/Tests/CortexAutomationJobTest.cpp` | Fake backend lifecycle/validation/filters/groups/exclude/no-match/running->succeeded/failed/timeout/cancel+deferred/stop grace/paging+field/diagnostics caps/dirty preexisting/list_reports/unknown job/busy/not-available/PIE/job_id duplicate/is-in-batch/reset-and-drain hooks; real backend busy refusal |
| `UnrealCortex.uplugin` | Add `CortexAutomation` module; release bump later |
| `README.md` | Update all module-count references (badge, status line, module table/count text) |
| `MCP/src/cortex_mcp/capabilities.py` | `CORE_DOMAINS += automation`; fixed router summary |
| `MCP/src/cortex_mcp/tool_guides.py` | `automation_cmd` guide |
| `MCP/src/cortex_mcp/tools/routers.py` | Automation boundary (native cursor/one-shot/batch refusal/failure propagation), `_batch_contains_automation_run` |
| `MCP/tests/fixtures/capabilities_cache_full.json` | Add `automation` domain entries from implemented declarations |
| `MCP/src/cortex_mcp/_fallback_generated.py` | Regenerate via `sync_fallback.py --from-fixture` |
| `MCP/tests/test_automation_domain.py` (new) | Domain/fallback contract, router boundary, one-shot/batch, paging/format, summary/guide |
| `MCP/tests/test_tool_surface_budget.py` | Expected tool counts 36 / 40; keep 27k budget + 280 cap green |
| `MCP/tests/test_capabilities.py` | Update pinned `plugin_version` in release commit |
| `MCP/pyproject.toml`, `MCP/uv.lock` | MCP patch bump + lock refresh in release commit |

Toolkit (`cortex-toolkit/`):

| File | Change |
|---|---|
| `skills/cortex-automation/SKILL.md` | New domain skill (list/run/poll/cancel, filters, safety, limits) |
| `resources/automation-development.md` | Filter syntax, job states, field paging, diagnostics caps, dirty packages, limitations |
| `resources/mcp-tool-reference.md`, `resources/mcp-architecture.md` | `automation_cmd` + five commands + boundary rules |
| `templates/domains/automation.md`, `templates/context-block.md`, `skills/cortex-setup/SKILL.md` | Template, context row, module mapping/created-files/catalog/next-action wiring |
| `README.md`, `.codex-plugin/plugin.json`, `tests/test-skill-taxonomy.sh` | Domain section/skill row, template tree, long description, expected skill |
| `tests/fixtures/cortex-mcp-surface.json` | Re-pin with `scripts/sync-cortex-mcp-surface.py --plugin ../Plugins/UnrealCortex --ref <final plugin commit>` |
| toolkit manifests (`package.json`, `.claude-plugin/plugin.json`, `.claude-plugin/marketplace.json` metadata+plugin, `.codex-plugin/plugin.json`, `.cursor-plugin/plugin.json`) | Patch bump `0.12.73 -> 0.12.74` in release commit |

Parent (`CortexSandbox`):

| File | Change |
|---|---|
| `docs/systems/cortex-automation.md` (new) | Architecture, commands, job lifecycle, limits, tests |
| `docs/systems/INDEX.md` | Row + dependency map note |
| `docs/systems/python-mcp.md` | Router/domain count update |
| `CLAUDE.md`, `TESTING.md` | Architecture bullet, test namespace `Cortex.Automation+` |
| `docs/verification/2026-12-20-issue446.md` | Acceptance ledger, commands/results, live MCP evidence, limits |
| submodule gitlinks | Bump plugin/toolkit pointers in the docs PR |

## Ordered steps (TDD)

1. **Red native:** add fixture + registration/list/job tests for the new module; build/run focused
   filter to confirm missing module/commands failures, then keep tests red after skeleton.
2. **Core helper promotion:** move `CortexDirtyPackageOps.h` to `Public/Operations`, add
   `CORTEXCORE_API`, build to prove no behavior change (existing dirty-package tests still green).
3. **Module skeleton + declarations:** Build.cs, module files, handler dispatch/GetSupportedCommands,
   error codes; `Cortex.Automation.Registration+` green.
4. **Filters + list:** engine-parity parser/matcher (group Exclude; tag-filtered groups refused), flag names, module/
   tag loading, real backend enumeration, native cursor paging; `Cortex.Automation.List+` green.
5. **Job manager + fakes:** validation/order, selection, phases/Stopping, deferred cancel, timeout,
   stop grace, paging fields, diagnostics caps, dirty snapshots/preexisting, list_reports, errors,
   batch refusal, reset/drain-admission hooks; `Cortex.Automation.Job+` green.
6. **Engine backend:** implement controller integration per design (identity, enable
   verification, OnTestsComplete, stop/drain confirmation, selection restore; leave KeepPIEOpen
   unchanged). Real test
   under the active runner proves `AUTOMATION_BUSY` refusal; build zero warnings.
7. **MCP:** add domain/summary/guide, automation boundary in routers.py, batch refusal guard, fixture
   entries, fallback regen, `test_automation_domain.py`, budget test count update; run focused pytest
   + `sync_fallback.py --from-fixture --check`.
8. **Live MCP acceptance (interactive editor; no other editor):** confirm `get_status` project path
   and bind MCP to this task's editor PID/port; `CORTEX_TOOLSET=all`. Use `editor_cmd` CVar route
   (`set_cvar`/get_cvar) with string values.
   - `list_tests {"prefix":"Cortex.Automation.Fixture","limit":1}` -> matching total 2, page 1 row,
     `next_cursor`; page 2 returns the other distinct row, no more.
   - Run both fixtures with Bravo delay ~3 s: `run_tests` returns job id + test_count immediately
     (record admission time); `get_run` shows `running` (Alpha passed/Bravo running via
     `field:tests`), then `succeeded`, counts 2/2, durations, no errors, dirty package fields.
   - Failure: set `ShouldFail=1`, run `AlphaFast` -> `failed`, `errors` contains injected message,
     reset CVar.
   - Timeout: set `DelaySeconds=30`, run `BravoDelay`, `timeout_seconds:1` -> poll -> `timed_out`,
     partial counts; reset after.
   - Cancel: `DelaySeconds=30`, run fixture prefix, poll until Bravo is `running`, `cancel_run` ->
     deferred reply `cancelled` with partial counts (Alpha passed); `get_run field=tests` shows
     passed + not_run; reset CVar.
   - `get_run` unknown id -> `JOB_NOT_FOUND`; `field=dirty_packages` pages; list_reports compact.
   - PIE refusal: start PIE via `editor_cmd`, confirm `run_tests` refuses `AUTOMATION_BUSY`, then
     stop PIE. Record exact outputs and confirm no stuck busy state after a normal run.
9. **Toolkit + docs:** create toolkit domain files/wiring; update parent system docs/CLAUDE/TESTING/
   python-mcp; commit plugin; re-pin surface fixture with final plugin SHA; run toolkit tests
   (`test_cortex_tool_names.py` with `CORTEX_PLUGIN_REF=<sha>`, taxonomy LF copy inside
   `cortex-toolkit/tests/` with non-`.sh` suffix, manifest parity).
10. **Candidate review:** independent review of full diff; verify findings against source; fix and
    repeat affected tests/live proof. Clang syntax gate on changed C++ units (not during UBT builds;
    targeted paths).
11. **Version bumps:** separate commits after verification.
    - UnrealCortex `0.4.112 -> 0.4.113` (Version 133 -> 134), README status/module counts, MCP
      `0.2.105 -> 0.2.106`, `uv lock`, fixture `plugin_version`, `test_capabilities.py`.
    - cortex-toolkit `0.12.73 -> 0.12.74` all manifests + marketplace fields; version-parity tests.
    - Re-pin toolkit MCP surface fixture to the final plugin commit SHA; run drift test with that SHA.
12. **Publish/merge/reconcile/cleanup:** PRs in UnrealCortex, cortex-toolkit, CortexSandbox
    (docs + gitlinks); verify remote head/base/checks, merge with expected-head protection; confirm
    merged SHAs; close issue 446 with comment, remove `status: in progress`/`status: blocked`; delete
    task branches where safe; fast-forward default branches; compute next candidate.

## Verification admission (finite exit)

| Proof | Trigger/owner | Exit condition |
|---|---|---|
| Editor build | C++ changes | `CortexSandboxEditor Win64 Development` zero errors |
| `Cortex.Automation+` | New module/tests | Pass, zero warnings; fixtures pass by default |
| Existing dirty-package tests | Core helper promotion | `Cortex.Core.DirtyPackages+` green |
| Live MCP acceptance | Public route per issue acceptance | Observed list/run running->succeeded/failed/timeout/cancel/unknown-job/dirty/PIE outputs; CVars reset |
| Focused pytest + fallback check | MCP boundary/surface | Green; generated fallback matches fixture; surface counts/budget green |
| Toolkit tests + surface repin | Toolkit domain changes | `test_cortex_tool_names.py` (explicit `CORTEX_PLUGIN_REF`), taxonomy, manifest parity green |
| Clang syntax gate | Required C++ CI gate | Changed units syntax-clean |
| Candidate review | Full diff | Supported findings fixed/retested; retractions verified |
| Docs/version/parent PR | Delivery gate | Merged docs PR with gitlinks, version commits, clean branches |

## Verification constraints

- `RunTests.ps1` runs automation via the commandline controller; Cortex's own `run_tests` must
  refuse (`AUTOMATION_BUSY`) in that context. Real execution proof happens in an interactive editor
  launched by this task with MCP/TCP bound to its PID/port and only this task's editor used.
- Live fixture CVars: `Cortex.Automation.Fixture.ShouldFail`,
  `Cortex.Automation.Fixture.DelaySeconds`; reset to 0 after smoke and record proof.
- Run any test editor only after `RunTests.ps1` editor exits; do not run UBT while clang syntax gate
  runs; temp files under `Saved/`.
- `test_capabilities.py` pins the fixture `plugin_version`; update only in the release commit.
- Toolkit shell tests need an LF copy inside `cortex-toolkit/tests/` with a non-`.sh` suffix (script
  derives repo root from its own parent); remove the copy afterward.
- `test_tool_surface_budget.py` pins exact tool counts (36/40) and 27,000-char surface budget.
