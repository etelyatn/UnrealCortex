# Issue 298 design: find_usages partial coverage and unbounded not_scanned

Issue: https://github.com/etelyatn/UnrealCortex/issues/298 (reported on 0.4.33, macOS, UE 5.8; baseline for this work is `origin/main` 0.4.38).

## Report

`reflect.find_usages` with `class_name` + `symbol` and no `path_filter`:

- `blueprints_scanned: 50` (the `max_blueprints` default) while `not_scanned.paths` listed 390 asset paths; the schema described `max_blueprints` as a deep-scan-only limit.
- `usages: []`, `total_usages: 0`, although a real call existed in one of the unscanned Widget Blueprints; a `path_filter` re-run found it. A caller reading only `usages`/`total_usages` gets a confident "no usages" from a partial scan.

## Current behavior (source)

`FCortexReflectOps::FindUsages` (`Source/CortexReflect/Private/Operations/CortexReflectOps.cpp`):

- Candidates are package referencers of `OwnerClass->GetOutermost()` plus loaded derived Blueprints; with `scope: derived`, registry-derived/interface-implementing Blueprints.
- Loaded candidates are scanned first, both sets in lexical order; unloaded candidates are only scanned with `deep_scan: true`.
- `blueprints_scanned` stops at `max_blueprints` (default 50) for every scan mode, not just deep scans.
- Every unscanned candidate path is emitted; loaded candidates contribute their object path, unloaded candidates their package path (mixed format).
- The response has no coverage signal, so `usages: []` is indistinguishable from an exhaustive scan.

## Decisions

1. **Coverage is a top-level contract.** Every response carries `coverage: "complete" | "partial"` and `total_candidates`. A partial scan also carries a short `coverage_message` naming the reason(s) and the parameter that would widen the scan (`deep_scan=true`, a larger `max_blueprints`, or a narrower `path_filter`). `coverage` is partial exactly when some candidate was not inspected.
2. **`not_scanned.paths` is bounded and deterministic.** Paths are asset object paths (same identity as `usages[].asset_path`), sorted, capped at 20 by default. `not_scanned.count` remains the full number. `not_scanned.paths_truncated` says whether the list was cut. New native parameter `not_scanned_limit` (positive, default 20) lists more, up to the whole set.
3. **Scan budget follows relevance.** Candidates are ordered by: direct package referencer of the declaring class's package first, then already-loaded candidates, then lexical object path. The Asset Registry in UE 5.8 has no class-level dependency category, so the declaring package (native module for native classes, Blueprint package for Blueprint classes) is the finest granularity available; this is the reporter's suggestion 3. This is a scan-order improvement, not the report's fix: the reported 0-usage result comes from unloaded candidates plus the budget and is addressed by the coverage contract above.
4. **Skip reasons are attributed to the parameter that can change them.** An unloaded candidate cannot be inspected without `deep_scan`, so it is counted as "unloaded" even after the budget is spent; only loaded candidates and deep-scan candidates are attributed to `max_blueprints`. Otherwise the reporter's own shape (50 loaded scanned, unloaded candidates remaining, `deep_scan=false`) would be told to raise `max_blueprints`, which cannot help.
5. **Parameter documentation matches behavior.** `max_blueprints` is documented as the inspection budget for every scan mode; `deep_scan` is documented as loading and inspecting unloaded candidates. `not_scanned` is documented as the truthful complement of the budget.

## Response contract (delta)

| Field | Type | Condition |
|---|---|---|
| `coverage` | `"complete"` \| `"partial"` | always |
| `coverage_message` | string | only when `coverage == "partial"` |
| `total_candidates` | number | always; `blueprints_scanned + not_scanned.count` |
| `not_scanned.count` | number | always; full unscanned count |
| `not_scanned.paths` | array of object paths | sorted, capped by `not_scanned_limit` |
| `not_scanned.paths_truncated` | boolean | always |

Existing fields (`symbol`, `defined_in`, `symbol_type`, `scope`, `blueprints_scanned`, `usages`, `total_usages`, `total_classes`, `interface_hint`) keep their semantics.

Python `impact_analysis` consumes the native `coverage`/`coverage_message` and stops re-truncating the already bounded native list.

## Non-goals

- No change to `usages`/`total_usages`/`limit` semantics (usage-class window) or to `deep_scan` behavior.
- No file export: `not_scanned_limit` recovers the full list.
- No class-level dependency graph (engine category absent); package granularity is documented in `coverage_message` context and the design.
- No change to other reflect commands' `not_scanned`-like fields.

## Acceptance

| Criterion | Proof |
|---|---|
| Partial scan is signalled and not read as exhaustive | `Cortex.Reflect.FindUsages.CoveragePartialNotScannedCap`: `coverage=partial`, message names `deep_scan` |
| `not_scanned.paths` capped at 20, `count` full, sorted, truncation flagged, `not_scanned_limit` widens | same test: 21 unloaded candidates, 20 listed, `paths_truncated=true`; `not_scanned_limit=100` lists 21 |
| Complete scan reports complete | `Cortex.Reflect.FindUsages.CoverageComplete`: `deep_scan=true`, 3 candidates, `coverage=complete`, no message |
| Dependency-first budget | `Cortex.Reflect.FindUsages.DependencyPriority`: `max_blueprints=1` scans a saved referencer before an unsaved derived Blueprint and returns its call |
| Skip advice names the widening parameter | `Cortex.Reflect.FindUsages.CoverageAdviceMixedLoadedUnloaded`: one loaded candidate spends the budget, three unloaded remain, `deep_scan=false`; message names `deep_scan` and the unloaded count, not `max_blueprints` |
| Python composite consumes native coverage | `impact_analysis` returns `scan_coverage` from the native field and does not re-cut the native list |
| Existing reflect behavior unchanged | `Cortex.Reflect+` suite, including the #122 not_scanned assertion |
