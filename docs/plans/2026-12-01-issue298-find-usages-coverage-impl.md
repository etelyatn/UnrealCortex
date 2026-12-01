# Issue 298 implementation plan: find_usages coverage reporting

Design: `docs/plans/2026-12-01-issue298-find-usages-coverage-design.md`.

## Files

- Modify: `Source/CortexReflect/Private/Operations/CortexReflectOps.cpp` (`FindUsages`)
- Modify: `Source/CortexReflect/Private/CortexReflectCommandHandler.cpp` (`find_usages` parameter docs)
- Create: `Source/CortexReflect/Private/Tests/CortexReflectUsagesCoverageTest.cpp`
- Modify: `Source/CortexReflect/Private/Tests/CortexReflectInterfaceUsagesTest.cpp` (not_scanned path identity)
- Modify: `MCP/src/tools/reflect/impact.py`
- Modify: `MCP/tests/fixtures/capabilities_cache_full.json`; regenerate `MCP/src/cortex_mcp/_fallback_generated.py`
- Docs: this design/impl pair, `docs/verification/2026-12-01-issue298.md`
- Version: `UnrealCortex.uplugin` (60, 0.4.39), `README.md` status, `MCP/pyproject.toml` (0.2.33), `MCP/uv.lock`

## Task 1: coverage, cap, and ordering tests (RED)

Write `CortexReflectUsagesCoverageTest.cpp` using the #122 fixture support:

- `Cortex.Reflect.FindUsages.CoveragePartialNotScannedCap`: 21 saved empty `ACharacter` Blueprints under the fixture dir, unloaded. `scope=derived`, `class_name=ACharacter`, `symbol=JumpMaxHoldTime`, `path_filter=<fixture dir>`, `deep_scan=false`.
  Assert `coverage=partial`, `coverage_message` names `deep_scan`, `total_candidates=21`, `blueprints_scanned=0`, `not_scanned.count=21`, `not_scanned.paths` has 20 sorted object paths, `paths_truncated=true`, the 21st candidate is absent. Re-run with `not_scanned_limit=100`: 21 paths, `paths_truncated=false`.
- `Cortex.Reflect.FindUsages.CoverageComplete`: 3 saved empty `ACharacter` Blueprints, unloaded, `deep_scan=true`. Assert `coverage=complete`, no `coverage_message`, `blueprints_scanned=3`, `total_candidates=3`, `not_scanned.count=0`.
- `Cortex.Reflect.FindUsages.DependencyPriority`: saved owner Blueprint with function `GetValue`; saved referencer Blueprint with a typed `GetValue` call; unsaved child Blueprint of the owner (loaded, no registry package dependency). Unload the referencer, `scope=all`, `deep_scan=true`, `max_blueprints=1`. Assert the referencer is the one scanned and its call is returned; the child is the unscanned candidate.
- `Cortex.Reflect.FindUsages.CoverageAdviceMixedLoadedUnloaded`: one saved loaded candidate plus three saved unloaded candidates, `deep_scan=false`, `max_blueprints=1`. Assert the unloaded candidates are reported as unloaded (message names `deep_scan` and the count) and not blamed on the spent budget.

Run `Cortex.Reflect.FindUsages.CoveragePartialNotScannedCap+Cortex.Reflect.FindUsages.CoverageComplete+Cortex.Reflect.FindUsages.DependencyPriority`. Expected RED: missing `coverage`/`paths_truncated`, 21 listed paths, and the priority test returns no usage (the loaded child consumes the budget).

## Task 2: native implementation (GREEN)

1. Collect owner-package referencers once (also reused by the `scope=all` candidate enumeration), and keep a package set for priority.
2. Build one `FFindUsagesCandidate` list (object path, package path, loaded Blueprint, referencer flag) from the loaded and unloaded maps; sort referencer-first, loaded-second, object path.
3. Scan the unified list; classify an unloaded candidate with `deep_scan=false` as unloaded before the budget check (the budget cannot inspect it), then budget, not-loaded, and unavailable; `not_scanned` keys are object paths.
4. Emit `coverage`, `coverage_message` (partial only), `total_candidates`, `not_scanned.paths_truncated`; cap `not_scanned.paths` at `not_scanned_limit` default 20.
5. Update the handler docs for `deep_scan`, `max_blueprints`, `not_scanned_limit`.
6. Update the #122 not_scanned assertion to the object path.

Run the three tests plus `Cortex.Reflect.FindUsagesWidgetBlueprint` and the full `Cortex.Reflect+` suite. Expected GREEN with zero warnings.

## Task 3: Python surface

`impact_analysis`: read `coverage` and `coverage_message` from the native response; pass the native `paths`/`paths_truncated` through without a second cut. Update the capabilities fixture entry (new parameter and corrected descriptions), regenerate the fallback, run the MCP capabilities/tool-listing suites.

## Task 4: verification + publication

Run the MSVC editor build, the native `Cortex.Reflect+` suite, the Python MCP suites touched by the fixture/impact change, and `python cli/clang/clang-syntax-check.py` on the changed C++ units. Record the evidence in `docs/verification/2026-12-01-issue298.md`, bump the patch versions, commit, push, open the PR, review, merge, and reconcile the issue.
