# Issue 341: PIE preflight and inspection gaps — implementation

**Design:** [2026-12-09-issue341-inspection-gaps-design.md](2026-12-09-issue341-inspection-gaps-design.md)
**Issue:** [etelyatn/UnrealCortex#341](https://github.com/etelyatn/UnrealCortex/issues/341)

## Shared contracts

| Surface | Change |
|---|---|
| `editor.start_pie` / `editor.restart_pie` | Refuse with `COMPILE_FAILED` when a loaded Blueprint is in `BS_Error`; `details.count` plus `details.blueprints[{asset_path, name}]`. Nothing is queued, no deferred callback is registered. `restart_pie` forwards a synchronous start refusal through its deferred callback (a copy is kept for the answer), so the client gets the refusal instead of a timeout. |
| `graph.remove_nodes` | `override_events[]` gains `overridable` (the resolved declaration is a `FUNC_BlueprintEvent`); `has_native_default` is `true` only for an overridable native declaration. |
| `reflect.search`, `reflect.class_detail` | `blueprint_children_count` excludes `SKEL_`/`REINST_` classes. |
| `blueprint.list` | New optional `name_filter` (case-insensitive asset-name substring; strict string). |
| `core.get_operation_schema` | New optional `operation` (`domain.command`); batch entries accept `{operation}`. |

## Source map

| Area | Files / symbols |
|---|---|
| PIE preflight | `CortexEditorPIEOps.cpp`: `FPIEPreflightBlueprint`, `CollectPIEPreflightBlueprints`, `StartPIE` (refusal after the callback check, before `RegisterPendingCallback`), `RestartPIE` (forwarded refusal). |
| PIE schema text | `CortexEditorCommandHandler.cpp`: `start_pie` description. |
| Override report | `CortexGraphOverrideEvents.cpp`: `bOverridable`/`bNativeDefault`; `CortexGraphOverrideEvents.h` contract comment. |
| Reflect counts | `CortexReflectOps.cpp`: `IsEditorInternalReflectClass`, `ClassDetail`, `Search`. |
| Blueprint list | `CortexBPAssetOps.cpp`: `List` (`name_filter` parse and row filter); `CortexBPCommandHandler.cpp` metadata. |
| Core schema | `CortexCoreCommandHandler.cpp`: `SplitDottedOperationName`, `HandleOperationSchema` (single and batch forms), `get_operation_schema` metadata. |
| MCP fallback | `MCP/tests/fixtures/capabilities_cache_full.json` (surgically extended) and `MCP/src/cortex_mcp/_fallback_generated.py` regenerated with `scripts/sync_fallback.py --from-fixture`. |

## Tests

| File | Tests | What failed before the change |
|---|---|---|
| `CortexEditor/Private/Tests/CortexEditorIssue341Test.cpp` | `Cortex.Editor.Issue341.StartPIE.RefusesCompileErrors`, `.RestartPIE.ForwardsCompileErrorRefusal` | `start_pie` returned a deferred result, requested the session and left PIE `starting`; a restart's synchronous start refusal never reached the callback. |
| `CortexGraph/Private/Tests/CortexGraphIssue341Test.cpp` (+ `CortexGraphIssue341TestTypes.h`) | `Cortex.Graph.Issue341.RemoveNodes.DeadEventOverride` | `has_native_default` was `true` for a plain `BlueprintCallable`; `overridable` did not exist. |
| `CortexReflect/Private/Tests/CortexReflectIssue341Test.cpp` (+ `CortexReflectIssue341TestTypes.h`) | `Cortex.Reflect.Issue341.Hierarchy.ExcludesEditorInternals` | `search` and `class_detail` counted 2 for one Blueprint child (generated class + `SKEL_`). |
| `CortexBlueprint/Private/Tests/CortexBPIssue341ListNameFilterTest.cpp` | `Cortex.Blueprint.Issue341.List.NameFilter` | `name_filter` was an unknown param; every row came back and a numeric filter was accepted as text. |
| `CortexCore/Private/Tests/CortexOperationSchemaTest.cpp` (extended) | `Cortex.Core.OperationSchema` | `operation` was rejected by param validation ("Unknown param 'operation'. Accepted params: domain, command, operations"); a numeric `operation` was coerced and answered as an unknown command. |

Fixtures: the reflect test creates a Blueprint under `UCortexReflectIssue341Root` and compiles it so the
editor really holds a `SKEL_` class next to the generated class; the graph test uses a native fixture actor
with one plain `BlueprintCallable` function and one `BlueprintNativeEvent`; the editor test creates one
Blueprint, sets `BS_Error` and keeps a healthy Blueprint beside it. Every fixture retires its packages, resets
any queued play session and deletes created assets.

## Verification

See [docs/verification/2026-12-09-issue341.md](../verification/2026-12-09-issue341.md).

## Limitations

- The preflight reads the instant of the request. A dirty Blueprint whose pre-play auto-compile fails, and the
  `AutoRecompileBlueprints=false` prompt, are still modal (TD-EDITOR-008).
- The refusal lists the loaded Blueprints by `GetPathName()` (`/Package/Object`), not by asset-path form.
- `name_filter` matches the asset name only, not the package path; use `path` for folders.
