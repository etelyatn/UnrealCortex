# Issue 432: shrink the always-loaded MCP tool surface — implementation plan

Design: [2026-12-15-issue432-tool-surface-budget-design.md](2026-12-15-issue432-tool-surface-budget-design.md).

## Repository and branch scope

This change is Python MCP only (no C++ changes, no UE build or Clang gate required).

- **UnrealCortex (`Plugins/UnrealCortex`)**: create a normal branch
  (`feat/issue432-tool-surface-budget`; do not use worktrees). Code, tests, plugin design/impl docs,
  verification report, release files.
- **cortex-toolkit (`cortex-toolkit`)**: normal branch for docs/template updates and patch version
  bump if toolkit resources change. The surface fixture should remain unchanged; `--check` proves it.
- **CortexSandbox (parent)**: system docs, tech-debt note, and submodule gitlink updates as a
  separate scoped commit (or explicitly report what is preserved).

## Files

### UnrealCortex MCP (`Plugins/UnrealCortex/MCP/`)

| File | Change |
|---|---|
| `src/cortex_mcp/capabilities.py` | Add `_ROUTER_SUMMARIES`, `router_descriptions(domains)`, `anim_notes()` (renamed `_build_animation_hint` plus callable complete-family command list), `TOOL_DOMAINS`, `TOOLSET_DOMAINS`, `TOOLSET_NAMES`, new `resolve_toolset`. Delete `_COMPOSITE_HINTS`, `_composite_hint`, `_command_name_list`, `_router_body`, `_router_docstring`, `minimal_router_docstrings`, `build_router_docstrings`, `_animation_commands_for_docstring`, `_REFLECT_STANDALONE_TOOLS`, `_UI/_BLUEPRINT/_DATA_TOOLSET`, `_TOOLSETS`. |
| `src/cortex_mcp/tool_guides.py` (new) | `TOOL_GUIDES` dict of static on-demand texts moved verbatim (D2). |
| `src/cortex_mcp/capability_index.py` | `domain_notes(domain, document)`; JSON `notes` when `domain` is given; text embeds notes under `# notes` without duplicating a JSON `notes` key; `render_text` without indentation, notes section, full-index notes pointer header. |
| `src/cortex_mcp/server.py` | Use `router_descriptions(registered)` instead of `build_router_docstrings(capabilities)`. |
| `src/cortex_mcp/tools/routers.py` | Shorter accurate `_TIMEOUT_S_SCHEMA` description (D4: per-call override, 1-3600, replaces the command default window); `_capabilities` docstring mentions domain notes. |
| `src/cortex_mcp/tools/composites/{blueprint,material,widget,level,statetree}.py` | Short descriptions within caps (≤500, `blueprint_compose` ≤750) keeping required phrases plus the `Specs: core_cmd capabilities {domain:"<d>"}.` pointer; stop building descriptions from `captured.__doc__`; remove long `_CREATE_DOC`, `_SAFE_UPDATE_DOC`, `_*_DISAMBIG` blocks. |
| `src/tools/{material,umg,level,statetree}/composites.py` | Old function docstrings shrink to one line (moved text lives in `TOOL_GUIDES`). |
| `src/cortex_mcp/tools/standalone/{editor,profile,capabilities}.py` | Shorter descriptions within caps (≤400) plus pointer where the spec moved; capabilities resource description mentions domain notes. |
| `src/tools/reflect/{impact,context,cache}.py` | Shorter descriptions/docstrings within caps; `impact_analysis` full text moves to `TOOL_GUIDES` with a description pointer (`Specs: core_cmd capabilities {domain:"reflect"}.`). |
| `tests/test_tool_surface_budget.py` (new) | `surface_sizes(capabilities, toolset="all")` helper (restores patched server state with try/finally), hard budget 27,000 / target ≤25,000, per-tool caps, command-count invariance, tool ownership, preset completeness, no orphaned `TOOL_GUIDES`. |
| `tests/fixtures/capabilities_anim_live.json` (new) | `{"plugin_version": "0.4.103", "domains": {"anim": <Saved cache anim record>}}`; test-only, not read by fallback/toolkit sync. |
| Tests to update | `test_capabilities.py`, `test_capability_index.py`, `test_tool_listing_contract.py`, `test_server_registration.py`, `test_tool_output.py`, `test_blueprint_safe_patch.py` (585-600 -> guide), `test_material_composites.py:1314` (-> guide/description), `test_object_tools.py:43`, `test_{sequencer,niagara,metasound,mvvm,customizable_object}_domain.py`, `test_replay_boundary.py:908`, `test_routers.py` (description fixture expectations). |

### Release and documentation

UnrealCortex repository:

- `UnrealCortex.uplugin`: `Version` 125 -> 126, `VersionName` `0.4.105`.
- `README.md`: status line `v0.4.105 Beta`.
- `MCP/pyproject.toml`: `version` `0.2.97` -> `0.2.98`; run `uv lock` in `MCP/`.
- `MCP/tests/fixtures/capabilities_cache_full.json`: `plugin_version` -> `0.4.105`; update pin in
  `MCP/tests/test_capabilities.py`.
- `docs/plans/2026-12-15-issue432-tool-surface-budget-{design,impl}.md` (this pair).
- `docs/verification/2026-12-15-issue432-tool-surface-budget.md` (new verification report).

CortexSandbox root repository:

- `docs/systems/python-mcp.md`: fix stale counts/standalone membership, router description behavior,
  preset table/list, `core.capabilities` notes, `CORTEX_TOOLSET=all|blueprint|data|fx|level|ui`,
  settings table.
- `docs/systems/cortex-core.md`: capabilities notes/compaction sentence.
- `docs/systems/cortex-animation.md`: replace claims that the anim description lists commands with
  the notes-based discovery behavior.
- `docs/systems/cortex-statetree.md:272`: replace "router docstrings include the full command set".
- `docs/systems/INDEX.md:90`: router docstrings are no longer generated from the persisted cache.
- `docs/tech-debt/python-mcp-tech-debt.md`: record index headroom lever (optional).
- Parent submodule pointers updated separately from plugin/toolkit commits.

cortex-toolkit repository:

- `resources/mcp-tool-reference.md` (router description note ~line 28 and capabilities paragraph
  ~56-62) and `resources/mcp-architecture.md` (~28-36) for capabilities notes and presets.
- Anim wording that says families are used "only when live capabilities advertise" them:
  `skills/cortex-animation/SKILL.md:45`, `resources/mcp-tool-reference.md:1116,1200`,
  `resources/project-structure.md:72` (now the anim notes list callable complete families; the index
  lists every live command).
- `templates/context-block.md:8`: "On MCP parameter errors, fetch `core_cmd get_operation_schema`
  — never guess parameter names. For composite specs or workflow notes: `core_cmd capabilities
  {domain}`."
- Patch version bump 0.12.66 -> 0.12.67 in `package.json`, `.claude-plugin/plugin.json`,
  `.claude-plugin/marketplace.json` (metadata + plugin), `.codex-plugin/plugin.json`,
  `.cursor-plugin/plugin.json`; version-parity checks must pass.
- `tests/fixtures/cortex-mcp-surface.json` stays unchanged (no tool/param names change); verify with
  `sync-cortex-mcp-surface.py --check`.

## TDD steps

Each step: write the failing test first, run it and observe the expected failure, implement, run
tests green. All shell commands go through `rtk`:

```bash
rtk bash -lc 'cd Plugins/UnrealCortex/MCP && uv run pytest <files> -v'
```

### Step 0 — Baseline and budget harness (red until steps 1-3)

Add `tests/test_tool_surface_budget.py`:

- `test_default_surface_fits_budget[no_cache|all_optional]` (≤27,000 hard budget, target ≤25,000;
  full wire tool JSON as defined in D7; baseline no-cache/live/worst-case measured).
- `test_surface_does_not_grow_with_commands` (fixture+optional vs empty command lists+the same
  optional domains are byte-identical).
- `test_per_tool_description_caps` (router ≤280 except `core_cmd` ≤900, composite ≤500
  (`blueprint_compose` ≤750), standalone ≤400).
- `test_every_tool_guide_is_served` (every `TOOL_GUIDES` key is a registered tool and appears in
  some domain's notes).
- Expected failure: worst case 56,020 chars; invariance fails because router descriptions list
  commands. Record baseline evidence for the verification report.

### Step 1 — Fixed router descriptions (D1, D4)

Red tests in `test_capabilities.py`:

- Every non-core domain in `CORE_DOMAINS + ("gen", "anim", "replay")` has a description ≤280 chars
  containing the short pointer `More: core_cmd capabilities {domain:"<d>"}`; `core_cmd` ≤900 chars
  defines the full `core_cmd(command="capabilities", params={...})` discovery call and the
  `{command, params}` envelope.
- Required phrases from D1 are present (safety/trust phrases, envelope rule, discovery semantics).
- `router_descriptions` does not depend on the capabilities cache.
- Rewrite `TestCompositeHints` using the worst-case registration (including `gen` so the `gen`
  summary's `gen_compose` reference resolves) and check every `\w+_(cmd|compose)` reference in
  summaries/guides against the registered tool set.

Replace command-listing pin tests in `test_capabilities.py` (domain command-lists, minimal fallback
docstrings, animated family docstrings), `test_{sequencer,niagara,metasound,mvvm,customizable_object}_domain.py`,
`test_object_tools.py`, `test_replay_boundary.py`, `test_server_registration.py` imports/usages, and
`test_tool_output.py` no-cache/cache description assertions with the new pointer/cache-independence
checks. Keep anim family gating tests, moved to `anim_notes` (Step 2).

Green: `capabilities.py`, `server.py`, `routers.py` timeout schema.

### Step 2 — On-demand notes (D2, D5)

Red tests in `test_capability_index.py`:

- JSON output for a domain carries `notes` (e.g. blueprint -> `blueprint_compose` equals
  `TOOL_GUIDES` text; data -> former data hint verbatim); text output embeds notes under `# notes`
  and does not duplicate them as a JSON `notes` key.
- Full index has no `notes` and has the notes pointer header.
- Editor-down fallback path still returns blueprint notes.
- `anim_notes` from `capabilities_anim_live.json` lists complete families and callable commands and
  excludes partial families; move anim family tests from `test_capabilities.py` to `anim_notes`.
- Domain-scoped output for the live-like document fits `MAX_RESPONSE_CHARS`.
- Every moved former `_COMPOSITE_HINTS` text appears verbatim in notes; safety phrases remain in
  always-loaded summaries. Every `TOOL_GUIDES` key is a registered tool and is served in some
  domain's notes (no orphaned guides).
- `test_no_advertised_description_names_an_unregistered_tool` is extended to `TOOL_GUIDES`.

Also update `render_text` tests for no indentation and header pointer (colon assertions apply only
to the index section before `# notes`; moved prose can contain colons), and add a 436-command
(fixture + anim) text budget test (`<= 16,000` chars and `<= 8%` of full document).

Green: `tool_guides.py`, `capability_index.py`, `tools/standalone/capabilities.py`.

### Step 3 — Composite and standalone trimming (D3)

Red tests:

- Per-tool caps and required phrases: `blueprint_compose` (`mode='create'`, `mode='update'`, `patch`,
  `expected_validation_hash`, `prune_island`, `retire_entries`, `re-preview`, `refused`);
  `level_compose` (`save=true`, `$ops[id].name`); `statetree_compose` (`schema_class`,
  `expected_fingerprint`); `material_instance_compose` (`UMaterialInstanceConstant`);
  `editor_restart` (`UNSAVED_CHANGES`, `force=true`, `'starting'`); `editor_start`
  (`editor_restart`, `'starting'`); `qa_test_step` keeps `_STEP_SHAPE`.
- Every composite/standalone whose long spec moved to `TOOL_GUIDES` contains the short pointer
  `Specs: core_cmd capabilities {domain:"<d>"}` in its always-loaded description.
- `test_blueprint_safe_patch.py:585-600` long phrases assert against
  `TOOL_GUIDES["blueprint_compose"]`.
- `test_material_composites.py:1314` asserts the old function docstring/description updated contract
  and guide text.

Green: composite modules, standalone modules, Reflect docstrings, old composite function docstrings.
Step 0 budget/invariance tests turn green. If worst case exceeds 25,500 chars, apply D7 trims
(router summaries shorter while keeping required safety phrases; `gen_compose` ≤250; standalone
descriptions ≤300) before accepting; exceeding 27,000 fails.

### Step 4 — Presets (D6)

Red tests:

- `test_resolve_toolset_returns_the_exact_design_presets` with new `BLUEPRINT`, `DATA`, `FX`, `LEVEL`,
  `UI` literal sets in `test_capabilities.py`; `test_tool_output.py` continues importing those
  constants from `test_capabilities.py`.
- `test_every_registered_tool_has_an_owning_domain` (worst-case registration).
- `test_preset_exposes_only_selected_domain_tools_plus_core_cmd` (owners within selected domains plus
  `core`, complete, contains `core_cmd`, never exposes `gen_compose`/`anim_cmd`/`replay_cmd`).
- Unknown-name message lists `all, blueprint, data, fx, level, ui`.
- stdio `test_startup_toolset_exposes_exactly_the_design_surface` includes `fx` and `level`;
  `test_tool_listing_contract.py:104-115` iterates every preset name.

Green: `capabilities.py`.

### Step 5 — Final regression and docs

- Run targeted tests, then the staged non-e2e suite once.
- Update system docs/tech-debt, toolkit docs/template, version bumps, `uv lock`, verification report.

## Verification and evidence

Targeted run (update paths as tests are renamed):

```bash
rtk bash -lc 'cd Plugins/UnrealCortex/MCP && uv run pytest \
  tests/test_tool_surface_budget.py tests/test_capabilities.py \
  tests/test_capability_index.py tests/test_tool_listing_contract.py \
  tests/test_server_registration.py tests/test_tool_output.py \
  tests/test_blueprint_safe_patch.py tests/test_material_composites.py \
  tests/test_object_tools.py tests/test_sequencer_domain.py \
  tests/test_niagara_domain.py tests/test_metasound_domain.py \
  tests/test_mvvm_domain.py tests/test_customizable_object_domain.py \
  tests/test_replay_boundary.py tests/test_routers.py \
  tests/test_issue227_transport.py tests/test_reflect_tools.py -v'
```

Regression (zero warnings):

```bash
rtk bash -lc 'cd Plugins/UnrealCortex/MCP && uv run pytest tests/ \
  -m "not e2e and not scenario and not stress" -v'
```

Measurements for the verification report:

- Exact tools/list totals for no-cache, live cache, worst-case optional domains, and each preset.
- Exact `core.capabilities` text length for the live cache and the 436-command test document.
- Each acceptance row:
  1. **Default surface smaller:** before/after totals, budget test green, invariance test green,
     notes/discovery tests green, stdio call `core_cmd capabilities {domain:"blueprint", format:"text"}`
     returns the `blueprint_compose` guide without an editor.
  2. **Preset exposure:** resolve/preset ownership/stdio membership tests and per-preset sizes.
  3. **Index text budget:** 436-command test plus measured live Saved-cache text length.
- Optional live smoke with editor: restart MCP server, call `core_cmd capabilities` with/without
  domain (`source: live_editor`), `CORTEX_TOOLSET=fx` tools/list.
- Toolkit checks:

```bash
rtk bash -lc 'cd C:/Devspace/UnrealCortexDev/CortexSandbox && \
  uv run --frozen --project Plugins/UnrealCortex/MCP python \
  cortex-toolkit/scripts/sync-cortex-mcp-surface.py --plugin Plugins/UnrealCortex --check'
rtk bash -lc 'cd cortex-toolkit && uv run --frozen --project ../Plugins/UnrealCortex/MCP \
  pytest tests/test_cortex_tool_names.py tests/test_surface_script.py -v && \
  bash tests/test-skill-taxonomy.sh'
```

- Not required: UE build, Unreal automation, Clang syntax gate (no C++ changes).

## Risks and limits

- Agents must call `core.capabilities {domain}` once per unfamiliar domain for full workflow
  guidance; composite specs remain available without an editor through static notes.
- Budget depends on pinned `mcp`/pydantic schema dumps; the 27k hard budget (target ≤25k) leaves
  headroom for small dependency changes.
- Moving composite examples reverses the earlier token-efficiency §2.2 decision; this needs the
  user sign-off listed in the design doc before implementation. The 27,000 hard budget includes the
  issue's "half of 55k" acceptance target; if the measured surface stays above 25,500, apply the
  design's short-pointer/summary trims before accepting the measurement.
