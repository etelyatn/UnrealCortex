# Issue 433: `umg.act` default hit path payload — implementation

Design: `docs/plans/2026-12-15-issue433-umg-act-hit-path-design.md`

## Changes

| Path | Change |
|---|---|
| `Source/CortexUMG/Private/Operations/CortexUMGLiveWidgetOps.cpp` | `FLiveActRequest::bIncludeHitPath`; parse optional boolean `include_hit_path` in `LiveParseActRequest`; `LiveBuildActEnvelope` emits `hit_path` only when `bIncludeHitPath` is true; `LiveHitPathArray` emits every path frame (drop the 32-entry cap and `hit_path_truncated`). |
| `Source/CortexUMG/Private/CortexUMGCommandHandler.cpp` | `umg.act` description notes hit path is opt-in and full; declare `.Optional(TEXT("include_hit_path"), TEXT("boolean"), ...)`. |
| `Source/CortexUMG/Private/Tests/CortexUMGLiveInteractionTest.cpp` | Unoccluded Button click payload assertions (no hit path, condensed length < 600, actionable fields present); overlay refusal default/opt-in assertions (plus full-path entry asserting target frame present); non-boolean refusal assertion with message. |
| `MCP/tests/fixtures/capabilities_cache_full.json` | Update `umg.act` description and append `include_hit_path` parameter metadata to match the handler declaration. |
| `MCP/src/cortex_mcp/_fallback_generated.py` | Regenerate via `MCP/scripts/sync_fallback.py` from the fixture. |
| `README.md` | Mention the compact default and `include_hit_path` opt-in in the live-screen summary. |
| `docs/plans/2026-12-11-issue376-umg-live-ui-design.md` | Response shape, parameters and hit-path truncation note reflect the opt-in and uncapped path. |
| `cortex-toolkit/` (separate repo branch) | `resources/mcp-tool-reference.md`, `resources/ui-development.md`, `skills/cortex-umg/SKILL.md`; re-pin `tests/fixtures/cortex-mcp-surface.json`; patch version bump. |
| Parent `docs/systems/cortex-umg.md` | Update the `umg.act` hit-path description (separate scoped parent commit/PR or reported preserved scope). |

## TDD order

1. Add failing C++ assertions to `CortexUMGLiveInteractionTest.cpp`:
   - `Cortex.UMG.LiveInteraction.ClickRefusedByOverlay`:
     - default occluded refusal has no `hit_path`/`hit_path_truncated` and keeps `refused_by`
       naming `Overlay`;
     - a second occluded request with `include_hit_path: true` includes `hit_path` containing an
       `Overlay` frame and still names `Overlay` in `refused_by`;
     - unoccluded Button click final reply serialized with `TCondensedJsonPrintPolicy` is < 600
       chars, has no `hit_path`/`hit_path_truncated`, and keeps `target`, `handler`, `refused`
       and `handled`;
     - unoccluded dry-run click with `include_hit_path: true` returns a non-empty `hit_path` whose
       entries carry `name`/`class`/`slate_type` and include the `Button` frame (full path reaches
       the game widget), with no `hit_path_truncated`;
     - a non-boolean `include_hit_path` returns `INVALID_FIELD` whose message contains
       `include_hit_path must be a boolean`.
2. Verify red by building and running `Cortex.UMG.LiveInteraction.ClickRefusedByOverlay`.
3. Implement the request flag, parser and envelope gate; drop the hit-path cap/truncation flag;
   register the param and update description.
4. Verify green with the focused test, then the full `Cortex.UMG.LiveInteraction+` suite.
5. Update fixture, regenerate fallback, update README and issue 376 design doc; update parent
   `docs/systems/cortex-umg.md:131` (separate scoped parent commit/PR or explicitly preserved
   scope); write `docs/verification/2026-12-15-issue433.md`.
6. Commit plugin change, then re-pin toolkit surface with
   `sync-cortex-mcp-surface.py --plugin ../Plugins/UnrealCortex --ref <plugin-commit>` before
   documenting `include_hit_path` in toolkit guides. Bump plugin 0.4.106 -> 0.4.107 and toolkit
   0.12.67 -> 0.12.68 as separate release commits. Run toolkit surface/tool-name/taxonomy and
   version-parity shell tests.
