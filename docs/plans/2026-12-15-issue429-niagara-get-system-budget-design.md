# Issue 429: Niagara `get_system` default budget — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/429 (reported against 0.4.103).

## Problem and root cause

`niagara.get_system` with no arguments includes all five sections, including `stacks`. Every emitter
eagerly serializes its four stacks, modules, and inputs, so ordinary 3-emitter systems exceed the
MCP 40,000-character budget (`SimpleExplosion`: 65,767 chars; project 3-emitter system: 42,804
chars). Narrowing with `include: ["user_params"]` or the four limits works.

The Python response guard only treats arrays with at least 10 entries as truncatable
(`_MIN_LIST_SIZE = 10`). The oversized `get_system` payload has 3 emitters and few user parameters,
so the generic path reports `"has no truncatable array"` and gives a generic narrowing hint instead
of naming `emitter_limit`, `module_limit`, `input_limit`, `param_limit`, or `include`. There is no
complete-or-refuse policy for `niagara.get_system`.

## Accepted scope

1. **Default is a summary** (`CortexNiagara`): absent `include` returns `emitters` (identity only:
   id, name, enabled, mode, version, sim target, renderers), `user_params` (with defaults), `bounds`,
   and `compile` summary. It omits per-emitter `stacks[]` (modules and inputs).
2. **Full stacks stay explicit**: `include: ["stacks"]` (with or without `"emitters"`) keeps the
   existing full stack/module/input shape, and `get_emitter` remains the per-emitter detail read.
   Explicit `include` behavior and the four limit parameters are otherwise unchanged.
3. **Budget refusal names the native selectors** (`cortex_mcp.response`): add a complete-or-refuse
   policy for `niagara.get_system` that names `param_limit` (user parameters) and `emitter_limit`
   (emitters), and when `include` has `stacks` also names `module_limit`/`input_limit` or reading one
   emitter with `get_emitter` and `usage`; it also names `include` narrowing (for example
   `["emitters","user_params"]` drops the compile script list, `["user_params"]` alone) and makes
   clear that `stacks` is opt-in. The generic "no truncatable array" wording is never returned for
   this command.
4. **Documentation and schema**: update the command/parameter descriptions, the capabilities
   fixture, plugin README, issue 379 contract note, and the toolkit Niagara skill/resource/template
   so callers know the default summary and the `stacks` opt-in.

Acceptance criteria:

- `get_system` with no extra arguments succeeds within 40,000 compact JSON characters on the stock
  `SimpleExplosion` template and on a 3-emitter project system with a user parameter default.
- The default reply still lists `emitters` and `user_params` (including defaults).
- Any remaining `RESPONSE_TOO_LARGE` refusal names the exact `get_system` limit parameters to lower
  and the `include` selector.

## Excluded slices

- No change to `get_emitter`, `get_compile_state`, or the generic MCP truncator (`_MIN_LIST_SIZE`).
- No new `include: ["summary"]` value and no change to limit defaults/maxima or pagination.
- No authoring/mutation command changes.
- No parent CortexSandbox gitlink/docs commit; toolkit publication is a separate companion PR.

## Risks and refusal behavior

- Callers that relied on `get_system` returning stacks by default must now pass
  `include: ["stacks"]` or call `get_emitter`; accepted by the issue and documented.
- An unusually large summary (many emitters, parameters, or compile script rows) can still exceed
  the budget. It is refused whole, not truncated, with selector-specific guidance; narrowing
  `include` (for example to `["emitters","user_params"]`) also drops the compile summary.

## Verification plan (finite)

| Criterion | Minimal proof | Exit / next action |
|---|---|---|
| Default summary fits stock SimpleExplosion | C++ `Cortex.Niagara.Read.SystemInventory` reads default, asserts no `stacks`, emitters + user_params present, compact JSON < 40,000 | pass -> next row |
| Default summary fits 3-emitter project system with user param default | New C++ read test copies SimpleExplosion to `/Game/Temp`, adds a user parameter default, default `get_system` lists 3 emitters + parameter + default and serializes < 40,000 | pass -> next row |
| Live MCP route fits real stock and project systems | With a built editor running this plugin, call `niagara_cmd get_system {asset_path}` on SimpleExplosion and `/Game/LevelPrototyping/Interactable/JumpPad/Assets/NS_JumpPad`; record compact JSON length < 40,000, emitters + user_params/defaults present, no emitter `stacks` | pass -> next row |
| Explicit `stacks` / `get_emitter` still returns modules and input values | Same C++ read tests with `include: ["stacks"]` and `get_emitter`, plus existing Niagara suite | pass -> next row |
| Remaining budget refusal names exact selectors | Python response/router test with oversized `niagara.get_system` data asserts `RESPONSE_TOO_LARGE`, no `_truncated`, no "truncatable array", and all four limit names + `include` in `_suggestion` | pass -> next row |
| Build and zero-warning native suite | UBT build + `RunTests.ps1 'Cortex.Niagara+'` | pass -> next row |
| Python non-e2e suite and fallback fixture | staged non-e2e pytest; `sync_fallback.py --from-fixture --check` | pass -> next row |
| Clang syntax gate and candidate review | `cli/clang/clang-syntax-check.py` on changed C++; independent candidate review | pass -> publish/merge |
