# Issue 338 implementation guide

## Changed surfaces

| Surface | File | Change |
|---|---|---|
| `blueprint.search` node titles | `Source/CortexBlueprint/Private/Operations/CortexBPSearchOps.cpp` | Removed the first-line truncation; the full `FullTitle` is matched and published |
| `reflect.find_usages` variables | `Source/CortexReflect/Private/Operations/CortexReflectNodeRefs.{h,cpp}` | New `GetVariableMemberOwner`: local variables have no class owner; self-context resolves to the Blueprint class; authoritative normalization |
| `reflect.find_usages` scan | `Source/CortexReflect/Private/Operations/CortexReflectOps.cpp` | Variable and call matches go through one owner comparison; Property Access path resolution (including an indexed getter return) and `call`/`read` reporting with `path` |
| `blueprint.get_class_defaults` discovery | `Source/CortexBlueprint/Private/Operations/CortexBPClassDefaultsOps.cpp` | `DisableEditOnTemplate` admitted; `editable_on_template` on every entry; `list_settable_defaults` still excludes them |
| `graph.apply_patch` `replace_call_output` | `Source/CortexGraph/Private/Operations/CortexGraphPatchOps.cpp` | Digests the plan with `awaiting_approval=false`; the published token is phase-independent |
| Dirty package reporting | `Source/CortexBlueprint/Private/Operations/CortexBPDirtyPackageReport.{h,cpp}` | Observational snapshot of root-package dirty flags at construction, newly-dirty names after the operation (never `FEditorFileUtils::GetDirtyPackages`, which can dirty worlds) |
| `blueprint.adopt_native_member` | `Source/CortexBlueprint/Private/Operations/CortexBPAdoptMemberOps.cpp` | Success data and failure details carry `dirty_packages` |
| `blueprint.recompile_dependents` | `Source/CortexBlueprint/Private/Operations/CortexBPCleanupOps.cpp` | Success data and failure details carry `dirty_packages` |
| `level.open_level` | `Source/CortexLevel/Private/Operations/CortexLevelLifecycleOps.cpp`, `Source/CortexLevel/Private/CortexLevelCommandHandler.cpp` | `asset_path` alias with conflict refusal; schema marks both optional |

## Tests

| Criterion | Test |
|---|---|
| 1 | `Cortex.Blueprint.Search.CallNodes` (context-line fragment now matches; value keeps the newline) |
| 2a | `Cortex.Reflect.Issue338.FindUsages.VariableOwnerContext` |
| 2b | `Cortex.Reflect.Issue338.FindUsages.PropertyAccessPath` (non-indexed and indexed getter paths; skips with `AddInfo` when the PropertyAccessNode plugin is absent) |
| 3 | `Cortex.Blueprint.Discovery.Defaults.EditableOnTemplateListed` |
| 4 | `Cortex.Graph.Authoring.Migration.Rewire.SinglePreviewHashApplies` |
| 5 | `Cortex.Blueprint.AdoptMember.EngineAlreadyAdopted` (clean baseline before the apply) |
| 6 | `Cortex.Blueprint.RecompileDependents.Basic` (clean baseline before the run) |
| 7 | `Cortex.Level.Lifecycle.OpenLevel.Success` (alias open) and `Cortex.Level.Lifecycle.OpenLevel.PathAliasConflict` |

The #305 title expectation is updated in `CortexBPSearchTest.cpp`; the #305 design/verification documents stay as historical records, and this design supersedes their first-line rule.

## Build and run

```
UnrealBuildTool CortexSandboxEditor Win64 Development -Project=<project>/CortexSandbox.uproject -WaitMutex -FromMsBuild -NoHotReload -NoHotReloadFromIDE
```

`-NoHotReloadFromIDE` is required when another project's editor holds the engine Live Coding mutex (seen with `CortexSandboxMirror`); it does not touch that editor.

Focused red run used:

```
Cortex.Reflect.Issue338+^Cortex.Blueprint.Search.CallNodes+^Cortex.Blueprint.Discovery.Defaults.EditableOnTemplateListed+^Cortex.Graph.Authoring.Migration.Rewire.SinglePreviewHashApplies+^Cortex.Blueprint.AdoptMember.EngineAlreadyAdopted+^Cortex.Blueprint.RecompileDependents.Basic
```

The Level cases run serially in the rendering-capable launcher (`Cortex.Level...`), not with `-NullRHI`.

## MCP fallback

`open_level`'s schema gained an optional `asset_path` and made `path` optional. Refresh the curated
`tests/fixtures/capabilities_cache_full.json` entry from the live cache and regenerate
`src/cortex_mcp/_fallback_generated.py` with `scripts/sync_fallback.py --from-fixture`, then run
`--check` and `tests/test_capabilities.py`. No other command signature changed; descriptions are not
part of the fallback data.

## Documentation

- Command descriptions updated for `search`, `find_usages`, `get_class_defaults`, `adopt_native_member`,
  `recompile_dependents` and `open_level`.
- Verification report: `docs/verification/2026-12-10-issue338.md`.
