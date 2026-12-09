# Issue 335: inspection and PIE input gaps — design

**Issue:** [etelyatn/UnrealCortex#335](https://github.com/etelyatn/UnrealCortex/issues/335)
**Date:** 2026-12-09
**Status:** Implemented

## Problem

Moving a Widget Blueprint's logic to C++ surfaced ten gaps across reflect inspection, Blueprint readbacks,
graph removal reports, core schema lookups, and PIE input injection. Each item is treated as an additive
contract fix; no existing route is removed or narrowed.

## Decisions per item

| # | Gap | Decision |
|---|---|---|
| 1 | `reflect.find_usages` published `class_name` as optional while the handler required it | Publish `class_name` as `Required`. The handler already failed closed with `INVALID_FIELD`; the schema now matches it. No all-class search is invented. |
| 2 | `find_usages` listed a cast as a usage of a searched function | Keep the class-context references (cast/spawn/component) but tag every reference with `kind`: `member` for read/write/call/message references to the searched symbol, `type` for class-context references. A caller can filter type references; no existing capability is dropped. |
| 3 | `reflect.class_hierarchy` listed only resident classes and included `SKEL_`/`REINST_` classes | The loaded walk filters `SKEL_`/`REINST_` (and removes them from the engine-ancestor precompute). After it, on-disk Blueprint descendants are merged from Asset Registry tags (`GeneratedClassPath`/`ParentClassPath`/`NativeParentClassPath`) as `loaded:false` nodes with the same `name`/`type`/`class_path` identity. Depth and `max_results` apply to the merged tree; duplicate class paths are skipped. A registry record whose engine parent was pruned attaches under the nearest emitted ancestor, and any record that cannot be placed is counted in `unplaced_unloaded_blueprints` with a note. If the registry is gathering, the response says `includes_unloaded_blueprints:false` plus `unloaded_blueprints_note` instead of silently listing only resident classes. |
| 4 | `blueprint.graph_metrics` followed an `ObjectRedirector` silently | Read the Asset Registry `DestinationObject` tag of the requested path (normalized through the same mounted-content helper as `LoadBlueprint`). When it is a redirector, the metrics payload keeps the requested `asset_path` and adds `resolved_from_redirector` with the destination object path. Applies to the single and `asset_paths` batch forms. |
| 5 | `graph.remove_nodes` reported a redirector package as an unloaded caller | Referencer packages that contain only `UObjectRedirector` assets are excluded from the override-caller candidate set. A redirector cannot call the event. |
| 6 | `FText` readbacks omitted namespace/key | `TextToJson` reports `namespace` and `key` for literals that have them (an empty namespace is valid); string-table texts keep `string_table.{table_id,key}`. `NormalizeTextDescriptor` requires strict string fields, a non-empty key, and namespace/key together (empty namespace allowed); `TextDescriptorsEqual` compares identities case-sensitively. `PARTIAL_TEXT_METADATA` is emitted only when no table or literal identity exists. Snapshot comparison routes FText values through `TextDescriptorsEqual`; the pin-write consumer accepts an engine-assigned identity when the caller supplied none. Class-defaults, snapshot, and reparent `cdo_delta` inherit the shared serializer. |
| 7 | `inject_input_action` never reached CommonUI action bindings | Add `delivery` (`inject` default, or `mapped_keys`). `mapped_keys` queries `UEnhancedInputLocalPlayerSubsystem::QueryKeysMappedToAction` (the same query CommonUI uses) and synthesizes a tap of those keys for `duration_ms`, which drives CommonUI's key-based action routing. Every mapped key is preflighted against the PlayWorld editor shortcuts, so a mapped Escape is refused (or allowed with `allow_editor_shortcut:true`) before any key is pressed. The command description states the difference. |
| 8 | `inject_key Escape` executed the editor's stop-PIE shortcut | Before a press/tap, the live key chord is compared with the **active** chords of the `FPlayWorldCommands` control set (stop/resume/pause, single-step, possess/eject/late-join, debug step/abort). A match is refused with `INVALID_OPERATION` unless `allow_editor_shortcut:true`; a release is never guarded. `inject_input_sequence` reports a refused step as the sequence result instead of counting it. |
| 9 | `inject_mouse` could not click a covered PIE window | Add `target` (`auto` default, or `pie_window`). `pie_window` hit-tests only the PIE window's own `FHittestGrid` at the screen point and routes the pointer move/down/up/wheel event inside that path. A scoped guard restores the OS cursor if a widget reply repositions it; the OS window focus is not activated. A point outside the PIE viewport is refused with `INVALID_OPERATION`. |
| 10 | `core.get_operation_schema` accepted one command per call | Add exclusive `operations: [{domain, command}, ...]` (max 200, entries require exact string fields). Each entry returns the same live schema object or an inline `error{code,message,details}`. The single `domain`+`command` form is unchanged; the schema now publishes both forms. |

## Compatibility

- All changes are additive fields/params or corrections to a documented schema. Existing requests keep working.
- `find_usages` still returns class-context references; `kind` is additive.
- `class_hierarchy` loaded nodes gain `class_path`; Blueprint nodes gain `loaded`. Registry nodes can increase
  counts, which now reflect the merged tree.
- `inject_key` now refuses editor chords by default; this is the requested safety change and has an explicit override.
- `inject_mouse`/`inject_input_action` defaults are unchanged.

## Non-goals

- No all-class `find_usages` search.
- No automatic editor-shortcut execution from injected input.
- No OS-level input attaching; the PIE-window route is Slate-internal.
- No changes to parent gitlinks or unrelated modules.
