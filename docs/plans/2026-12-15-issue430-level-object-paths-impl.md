# Issue 430: level object paths — implementation plan

- **Design:** `Plugins/UnrealCortex/docs/plans/2026-12-15-issue430-level-object-paths-design.md`
- **Issue:** https://github.com/etelyatn/UnrealCortex/issues/430
- **Branch:** `Plugins/UnrealCortex`, `feat/issue430-object-paths`
- **Plan review:** independent reviewer found the initial plan's CortexLevel test unable to register
  the private `CortexObjectCommandHandler`, a fixture copy that would add live-only `anim`, a missed
  fixture `plugin_version` bump, no native red test for descriptions, untested extra reply sites,
  a stale toolkit full-path example, and a wrong World Partition risk note. All corrected below
  before implementation.

## Changes

| File | Change |
|---|---|
| `Source/CortexLevel/Private/CortexLevelUtils.cpp` | `SerializeActorSummary` adds actor `object_path`; `AppendComponentSummary` adds component `object_path` |
| `Source/CortexLevel/Private/Operations/CortexLevelTransformOps.cpp` | `SerializeActorDetails` adds actor `object_path` and per-component `object_path` |
| `Source/CortexLevel/Private/Operations/CortexLevelComponentOps.cpp` | `SerializeComponent` adds component `object_path` |
| `Source/CortexLevel/Private/Operations/CortexLevelActorOps.cpp` | `spawn_actor` reply adds actor `object_path` |
| `Source/CortexCore/Private/CortexObjectCommandHandler.cpp` | Shared `object_path` description with concrete actor, component, asset and CDO examples, reused by describe/get/set |
| `Source/CortexLevel/Private/Tests/CortexLevelQueryTest.cpp` | `Cortex.Level.Query.ObjectPath` round-trip test through `FCortexCoreModule::GetCommandRouter()` (real editor router): spawn, level replies carry `object_path`, `object.get` resolves the actor path, `object.describe` resolves the returned component path and lists editable properties; cleanup via `delete_actor` |
| `Source/CortexCore/Private/Tests/CortexObjectPropertyOpsTest.cpp` | Native description test over `FCortexObjectCommandHandler::GetSupportedCommands()` for concrete actor and CDO path examples on all three `object_path` params |
| `MCP/tests/fixtures/capabilities_cache_full.json` | Targeted edit of the three `object_path` descriptions (not a live cache copy: the fixture excludes live-only `anim`) and `plugin_version` in the release commit |
| `MCP/tests/test_object_tools.py` | Offline fixture assertion that all three `object_path` descriptions include concrete actor and CDO examples |
| `docs/systems/cortex-level.md` | Document `object_path` on actor/component replies and composition with `object_cmd` |
| `docs/verification/2026-12-15-issue430.md` | Verification report (acceptance ledger, commands, limits) |
| `UnrealCortex.uplugin`, `README.md`, `MCP/pyproject.toml`, `MCP/uv.lock`, `MCP/tests/test_capabilities.py`, `MCP/tests/fixtures/capabilities_cache_full.json` | Patch bump `Version` 128 -> 129, plugin `0.4.107 -> 0.4.108`, MCP `0.2.100 -> 0.2.101`, fixture `plugin_version` |
| `cortex-toolkit/resources/mcp-tool-reference.md`, `cortex-toolkit/resources/level-design.md` | Mention returned `object_path` fields, correct the wrong `PersistentLevel.PointLight_0` full-path example, add concrete path formats; toolkit bump `0.12.68 -> 0.12.69` |

## Ordered steps (TDD)

1. **Red.** Add `Cortex.Level.Query.ObjectPath` and the native `Cortex.Core.Object.Description`
   test, plus the offline fixture-description assertion. Build; run the tests and confirm the
   behavioral assertions fail (missing `object_path`, describe path unresolvable, descriptions
   without examples).
2. **Green.** Add `object_path` to the shared level serializers, `list_components` component
   serializer, and `spawn_actor`; update the object command `object_path` description.
3. Build; run `Cortex.Level.Query.ObjectPath`, `Cortex.Core.Object.Description`, plus
   `Cortex.Level+` and `Cortex.Core.Object+` for regressions and zero warnings.
4. Update the three `object_path` descriptions in `MCP/tests/fixtures/capabilities_cache_full.json`
   to the exact native text; validate `sync_fallback.py --from-fixture --check`; run focused MCP
   tests (`test_object_tools.py`, `test_capabilities.py`, `test_tool_surface_budget.py`,
   `test_capability_index.py`, `test_level_tools.py`, `test_tool_listing_contract.py`).
5. Run the Clang syntax gate on changed plugin C++.
6. Update parent system docs/verification and toolkit reference docs; run toolkit
   `sync-cortex-mcp-surface.py --check`, `test_cortex_tool_names.py`, version parity check.
7. Bump plugin/MCP and toolkit patch versions in separate release commits; rerun affected
   assertions after the bump; independent candidate review; PR/merge and issue reconciliation.

## Verification matrix

| Criterion | Minimal proof |
|---|---|
| Actor `object_path` returned by `get_actor`/`list_actors`/`spawn_actor` resolves through `object.*` without hand-building the map path | `Cortex.Level.Query.ObjectPath`: spawn reply `object_path` equals `list_actors`/`get_actor` `object_path`; `object.get` with that path and `property_path: bHidden` succeeds |
| `object.describe` on the returned component path works and returns editable properties | Component `object_path` from `get_actor` (and `list_components`/`find_actors`) passed to `object.describe`; asserts `RelativeLocation` row with `editable: true` and `category: Transform` |
| Object command descriptions include concrete actor-path and CDO-path examples | Native `Cortex.Core.Object.Description` test over `GetSupportedCommands()`; fixture assertion in `test_object_tools.py` |
| No level/core regression | `Cortex.Level+` and `Cortex.Core.Object+` automation suites; Clang syntax gate |

## Risks

- `GetPathName()` follows the actor's Outer chain (world -> level -> actor), so a World Partition
  actor still reports `/Game/<Map>.<Map>:PersistentLevel.<Actor>`, the form the issue reports as
  resolvable. The acceptance proof is a live editor round-trip, not a constructed string.
