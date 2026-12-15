# Issue 432 — tool surface budget verification

**Issue:** [UnrealCortex#432](https://github.com/etelyatn/UnrealCortex/issues/432)
**Branch:** `feat/issue432-tool-surface-budget` in `Plugins/UnrealCortex` (integrated `origin/main` `505be5e9`, including #429/#431)
**Versions:** UnrealCortex plugin `0.4.107`, MCP package `0.2.100`, cortex-toolkit `0.12.68`
**Plan:** `docs/plans/2026-12-15-issue432-tool-surface-budget-design.md` and
`docs/plans/2026-12-15-issue432-tool-surface-budget-impl.md`
**Plan review:** drafted with the omp PLAN model (`anthropic/claude-opus-5-5:high`), independently
reviewed with a fresh reviewer; reviewed findings corrected in the plan before implementation
(pointer cost/budget, `timeout_s` override semantics, notes format, guide-orphan checks, missing doc
and toolkit sites, `rtk` commands).

## Acceptance ledger

| Criterion | Evidence (observed) | Result |
|---|---|---|
| Default `tools/list` materially smaller, target half of today's 55k, no command lost | Same wire-object measurement (`model_dump` compact JSON) as the 54,326-char baseline: live Saved cache 54,326 (37 tools) -> 23,541 (37 tools); worst optional domain case 56,020 (39 tools) -> 24,985 (39 tools); no-cache 22,462 (35 tools); fixture 22,984 (36 tools). `test_tool_surface_budget.py` enforces hard `<=27,000` (the design target `<=25,000` is met at 24,985), per-tool caps and command-list invariance. Native command discovery remains `core.capabilities` + `core.get_operation_schema`; no command was removed from either. | Pass |
| Narrowed preset exposes only selected domains' tools plus `core_cmd` | `TOOL_DOMAINS` assigns each non-router tool one owner; `TOOLSET_DOMAINS` defines `blueprint`, `data`, `fx`, `level`, `ui`; `resolve_toolset` returns only selected registered domains' routers + owned tools + `core_cmd`. Tests: `test_resolve_toolset_returns_the_exact_design_presets`, `test_each_preset_exposes_only_selected_domain_tools_plus_core_cmd`, and stdio `test_startup_toolset_exposes_exactly_the_design_surface` (includes `fx`, `level`). Preset observed sizes: blueprint 14 tools / 9,064 chars; data 8 / 4,911; fx 9 / 6,251; level 7 / 4,702; ui 14 / 9,730. Optional `gen`/`anim`/`replay` stay `all`-only. | Pass |
| Capability index text stays <= ~4k tokens | Text command lines have no indentation; full index adds the domain-notes pointer header; domain JSON has static `notes` (text embeds under `# notes`). Fixture text 13,606 chars; fixture + recorded 0.4.103 live `anim` record (436 commands) is 14,957 chars, 4.25% of the full compact document, under the 16,000-char and 8% assertions. `test_capability_index.py` covers notes from live/cache/fallback, anim complete-family gating, and full-index/domain text shape. | Pass |
| Public behavior and refusals preserved | All existing composite/transport/validation tests pass; moved specs remain available via `core.capabilities {domain}` notes (including editor-down fallback); `test_core_capabilities_domain_notes_work_without_an_editor` drives the shipped stdio server and returns the blueprint guide without an editor. | Pass |

## Commands executed

All via `rtk` from `CortexSandbox`:

- `cd Plugins/UnrealCortex/MCP && uv run --no-sync pytest tests/ -m "not e2e and not scenario and not stress" -q`
  -> **1549 passed, 279 deselected** (no warnings reported; after the final merged code/version edits).
- `uv run --frozen --project Plugins/UnrealCortex/MCP python cortex-toolkit/scripts/sync-cortex-mcp-surface.py --plugin Plugins/UnrealCortex --check`
  -> `surface snapshot valid; 0 plugin addition(s) not in snapshot`.
- `cd cortex-toolkit && uv run --frozen --project ../Plugins/UnrealCortex/MCP pytest tests/test_cortex_tool_names.py tests/test_surface_script.py -q`
  -> **14 passed**.
- `bash tests/test-skill-taxonomy.sh` in `cortex-toolkit` -> passed.
- `bash tests/test-codex-plugin.sh && bash tests/test-opencode-plugin.sh` in `cortex-toolkit` -> passed.
- `uv run --frozen --project ../Plugins/UnrealCortex/MCP pytest tests/test_bp_migrate_recovery_guidance.py tests/test_typed_blueprint_authoring_guidance.py -q` in `cortex-toolkit`
  -> **35 passed, 167 subtests passed**.
- `uv lock` in `Plugins/UnrealCortex/MCP` -> refreshed `cortex-mcp` `0.2.97 -> 0.2.98`.

## Limits and notes

- No Unreal Editor was running in this workspace (`Saved/CortexPort-*.txt` absent), so the optional
  live-editor smoke (`source: live_editor`, `CORTEX_TOOLSET=fx` over a live session) and the
  editor-dependent `e2e`/`scenario`/`stress` stages were not run. The shipped-server stdio test
  exercises the editor-down fallback path; the existing `e2e`-marked tests fail at fixture setup
  with `ConnectionError: No running Unreal Editor found`, not a product assertion.
- No C++ changed; UE build, Unreal automation, and Clang syntax gates are not required.
- The budget is measured with the pinned MCP/pydantic schema serialization; worst-case headroom is
  2,015 chars under the 27,000 hard budget (24,985, meeting the design target `<=25,000`).
- Plan-vs-delivery: fixed router summaries use the short per-domain pointer with the full
  discovery call defined once in `core_cmd`; notes live in `src/cortex_mcp/tool_guides.py`; all
  three plan blockers and the documented doc/toolkit sync sites are covered by the commits.

## Post-review corrections

An independent two-axis review (Standards + Spec) reported no blockers. The Spec P2 finding was
fixed before integration: the default budget test now fails only at the 27,000 hard budget, not at
the 25,000 target. P3 findings were also fixed: restored dropped Reflect standalone facts, added a
domain-scoped live-like response-budget test, corrected the `cortex://capabilities` resource
description (full index without domain notes), reused `project_commands` in `domain_notes`, and
fixed toolkit/tech-debt doc nits. After merging updated `origin/main` (#429/#431) and resolving
the niagara test conflict, the version bump was advanced to 0.4.107 / 0.2.100 and the fast suite
was rerun (1549 passed, 279 deselected).
