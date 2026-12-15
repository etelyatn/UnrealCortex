# Issue 433: `umg.act` default hit path payload — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/433 (reported against 0.4.103).

## Problem and root cause

Every `umg.act` reply embeds the full Slate hit path (`hit_path`, up to 32 entries of `{name, class,
slate_type}`) whenever target resolution produced one. A PIE hit path starts at the editor window
(`SWindow`, `SDockingArea`, overlays), so the 32-entry root-capped report is mostly `{name: null,
class: null, slate_type: ...}` editor chrome (~1.7k compact JSON characters) and can stop before
the game widgets; the actionable answer (`action`, `dry_run`, `ref`, `target`, `handler`, `refused`,
`refused_reason`, `refused_by`, `handled`) is ~250–350 characters. `target`, `handler` and
`refused_by` already identify every actionable widget; the hit path is diagnostic.

## Accepted scope

1. Add optional boolean parameter `include_hit_path` (default `false`) to `umg.act`. The strict
   parameter router accepts it; a non-boolean value is `INVALID_FIELD` from `LiveParseActRequest`.
2. Default `umg.act` replies omit `hit_path` for every action, success, refusal and `dry_run`.
   Every existing field keeps its current value and presence rule.
3. `include_hit_path: true` returns the complete Slate hit path (`hit_path`, every frame from the
   window root to the leaf) whenever target resolution produced one after the hit test ran:
   successful targets, `occluded`, the second `not_in_viewport` branch, and the
   `not_focusable`/`not_text_entry`/`focus_failed`/`text_not_consumed` refusals. Pre-hit-test
   refusals (`hidden`, `disabled`, `not_built`, `not_hit_test_visible`, `zero_size`, `offscreen`)
   and `release_held` never have a hit path and still omit it. The 32-entry cap and
   `hit_path_truncated` are removed: the default reply pays nothing for the path, so the opt-in
   report returns the whole path (reaching the game widgets after editor chrome) instead of the
   truncated editor-only prefix the issue reported.
4. `refused_by`, `target` and `handler` are unchanged.

Why omission instead of a compact named-frame hit path: a compact report containing the UMG-mapped
frames plus the leaf is about five entries (~300+ characters) on a typical root → CanvasPanel →
VerticalBox → Button → TextBlock screen, which with the ~280-character envelope approaches or
exceeds the 600-character acceptance ceiling. Omission keeps typical replies ~280–350 characters and
still exposes the full path behind an explicit opt-in.

Acceptance criteria:

- A typical `umg.act click` on a Button returns well under 600 characters by default and still
  includes `handled`/`refused`, `refused_reason`, `refused_by`, `target` and `handler` as applicable.
- The full hit path remains available on request.
- Refusal cases keep naming the blocking widget (`refused_by`).

## Excluded slices

- No reordering or filtering of hit-path frames; the opt-in report stays window-root to leaf.
- No change to `qa.interact_widget` (its `hit_path` is a separate world-space report).
- No change to `umg.get_live_tree` or `umg.find_live`.
- No change to the MCP 40k response budget or truncation policy; no new summary/count fields.
- Parent CortexSandbox gitlinks/docs are not part of the plugin change; the
  `docs/systems/cortex-umg.md` update is a separate scoped parent commit/PR or reported preserved
  scope. Toolkit synchronization is a separate companion repository change.

## Risks and refusal behavior

- Callers that read `hit_path` by default must pass `include_hit_path: true`; documented in the
  command description, capabilities fixture, README and toolkit guides.
- The opt-in full path is larger (typically ~40–60 frames of editor chrome plus the game frames)
  but only paid on request; typical replies remain ~280–350 characters.

## Verification plan (finite)

| Criterion | Minimal proof | Exit / next action |
|---|---|---|
| Default click reply stays compact and keeps actionable fields | Unoccluded Button click in `Cortex.UMG.LiveInteraction.ClickRefusedByOverlay` serialized as condensed JSON: no `hit_path`/`hit_path_truncated`, `target`/`handler`/`refused`/`handled` present, length < 600 | pass -> next row |
| Occluded refusal keeps `refused_by` and omits hit path by default | Same test: default occluded reply names `Overlay`, has no `hit_path`; `include_hit_path: true` includes `hit_path` (with an `Overlay` frame) and still names `Overlay` | pass -> next row |
| Full hit path remains available on request | Same test requests `include_hit_path: true` on the unoccluded Button (dry run): non-empty `hit_path` entries carry `name`/`class`/`slate_type` and include the target `Button` frame (proves the path reaches game widgets); no `hit_path_truncated` field | pass -> next row |
| Invalid `include_hit_path` type is refused | PIE test calls `umg.act` with `include_hit_path: "yes"` and asserts `INVALID_FIELD` with message `include_hit_path must be a boolean` (fails before the param is declared, when the router calls it unknown) | pass -> next row |
| Native build and UMG live interaction suite | UBT `CortexSandboxEditor Win64 Development`; `RunTests.ps1 'Cortex.UMG.LiveInteraction+'` (zero warnings, log has no "skipping live interaction assertions") | pass -> next row |
| Capabilities/fallback and toolkit documentation match | Python non-e2e stage; `sync_fallback.py --from-fixture --check`; toolkit surface re-pin after plugin commit, `test_cortex_tool_names.py`, `test_surface_script.py`, `test-skill-taxonomy.sh`, version-parity shell tests | pass -> next row |
| Clang syntax gate and candidate review | `cli/clang/clang-syntax-check.py` on changed C++; independent candidate review | pass -> publish/merge |
