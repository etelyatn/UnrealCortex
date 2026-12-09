# Issue 335: inspection and PIE input gaps — implementation

**Design:** [2026-12-09-issue335-inspection-input-gaps-design.md](2026-12-09-issue335-inspection-input-gaps-design.md)
**Issue:** [etelyatn/UnrealCortex#335](https://github.com/etelyatn/UnrealCortex/issues/335)

## Shared contracts

| Surface | Change |
|---|---|
| `reflect.find_usages` | `class_name` published as required; references gain `kind` = `member` (read/write/call/message) or `type` (cast/spawn/component). |
| `reflect.class_hierarchy` | Loaded nodes gain `class_path`; Blueprint nodes gain `loaded`. Registry-only descendants are merged as `loaded:false`, sorted under their parent, bounded by `depth`/`max_results`. Response gains `includes_unloaded_blueprints`; when the registry is scanning it also adds `unloaded_blueprints_note`. |
| `blueprint.graph_metrics` | `resolved_from_redirector` on single rows and each `asset_paths` row when the request path is a redirector. |
| `graph.remove_nodes` | `override_events[].unloaded_referencers` excludes redirector-only packages. |
| `FText` | Literal descriptors read/write/compare `namespace`+`key`; `string_table` texts keep `table_id`+`key`; metadata warning only when neither identity exists. |
| `editor.inject_input_action` | `delivery: inject|mapped_keys`, `duration_ms` for mapped keys. |
| `editor.inject_key` | `allow_editor_shortcut` default false; PlayWorld control chords are refused. |
| `editor.inject_mouse` | `target: auto|pie_window`; `pie_window` routes the pointer event inside the PIE window only. |
| `core.get_operation_schema` | `operations` batch form (max 200, per-entry errors); `domain`+`command` single form unchanged. |

## Source map

| Area | Files / symbols |
|---|---|
| Reflect usages | `CortexReflectCommandHandler.cpp` (`find_usages` info); `CortexReflectOps.cpp` `FindUsages` (`kind` fields). |
| Reflect hierarchy | `CortexReflectOps.cpp`: `BuildHierarchyRegistryMaps`, `CollectHierarchyClassPaths`, `AppendRegistryBlueprintChildren`, `BuildHierarchyTree`, `ClassHierarchy`. |
| Graph metrics | `CortexBPGraphMetricsOps.cpp`: `FindRedirectorDestinationPath`, `AddRedirectorProvenance`, `GraphMetrics`. |
| Graph override report | `CortexGraphOverrideEvents.cpp`: `IsRedirectorOnlyPackage`, referencer collection. |
| Text identity | `CortexSerializer.cpp`: `TextToJson`, `NormalizeTextDescriptor`, `TextDescriptorsEqual`, `PropertyToJsonDeep`. |
| PIE input | `CortexEditorInputOps.cpp`: `IsPlayWorldShortcut`, `TryLocatePIEViewportPath`, direct pointer dispatchers, `InjectKey`, `InjectMouse`, `InjectInputAction`; `CortexEditorCursorOps.cpp` `ResolvePIEViewportTarget`; `CortexEditorCommandHandler.cpp` schemas. |
| Core schema batch | `CortexCoreCommandHandler.cpp/.h`: `BuildOperationSchema`, `HandleOperationSchema` (strict string entries). |
| Text pin readback | `CortexGraphNodeOps.cpp`: `RelaxUnspecifiedTextIdentity` for a caller that supplied no identity. |
| Snapshot text identity | `CortexBPSnapshotOps.cpp`: `SnapshotJsonValuesEqual` routes FText descriptors through `TextDescriptorsEqual`. |

## Tests

New automation files (one per owning module):

| File | Tests |
|---|---|
| `CortexReflect/Private/Tests/CortexReflectIssue335Test.cpp` | `Cortex.Reflect.FindUsagesSchemaClassNameRequired`, `.FindUsagesTypeReferenceKind`, `.HierarchyUnloadedBlueprints` |
| `CortexBlueprint/Private/Tests/CortexBPIssue335Test.cpp` | `Cortex.Blueprint.GraphMetricsRedirector`, `.TextIdentityReadback` |
| `CortexGraph/Private/Tests/CortexGraphIssue335Test.cpp` | `Cortex.Graph.RemoveNodesRedirectorReferencer` |
| `CortexCore/Private/Tests/CortexCoreIssue335Test.cpp` | `Cortex.Core.Serializer.TextIdentity`, `Cortex.Core.OperationSchemaBatch` |
| `CortexEditor/Private/Tests/CortexEditorIssue335Test.cpp` | `Cortex.Editor.PIEInput.EscapeEditorShortcut`, `.CoveredViewportClick`, `.ActionMappedKeys`, `.MappedEscapeGuard`, `.PlayWorldChordBinding` |

The fixtures save and unload real packages where the Asset Registry must observe on-disk identity
(`CortexReflectIssue122TestSupport.h`, `CortexGraphTestContentRoot.h`), and use a transient `/Temp` Blueprint
for the text readback. Cleanup retires packages, files, and registry scans.

## Verification

See [docs/verification/2026-12-09-issue335.md](../verification/2026-12-09-issue335.md).

## Limitations

- `class_hierarchy` merges registry children under nodes that survive the loaded walk. When
  `include_engine=false` prunes an engine intermediary, the record attaches under the nearest emitted
  ancestor (resolving native super classes when needed); records that still cannot be placed are counted in
  `unplaced_unloaded_blueprints` and noted instead of being silently dropped.
- `delivery:mapped_keys` drives CommonUI's mechanism (keys mapped to the action) rather than a specific
  `UCommonButtonBase` instance; it uses the same `QueryKeysMappedToAction` query CommonUI uses.
- `inject_mouse target:pie_window` is Slate-internal; the cursor guard restores the OS pointer after a reply,
  but widget focus/capture requests still take effect inside Slate (the OS window is not activated).
- The Escape dispatch tests skip their runtime dispatch assertion when the machine's active `StopPlaySession`
  chord is not plain Escape; `PlayWorldChordBinding` proves the chord matcher against the active chord.
