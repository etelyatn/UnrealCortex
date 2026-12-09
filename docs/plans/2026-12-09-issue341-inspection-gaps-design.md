# Issue 341: PIE preflight and inspection gaps — design

**Issue:** [etelyatn/UnrealCortex#341](https://github.com/etelyatn/UnrealCortex/issues/341)
**Date:** 2026-12-09
**Status:** Implemented

## Problem

A Blueprint-to-C++ migration exposed one hang and four contract gaps across PIE start, the graph override
pre-flight, reflect derived-class counts, Blueprint inventory search and the core schema lookup.

## Decisions per item

| # | Gap | Decision |
|---|---|---|
| 1 | `editor.start_pie` hung until the client timeout while a loaded Blueprint had compile errors, and every later call reported a stalled game thread | Refuse before anything is queued: `COMPILE_FAILED` with `details.count` and `details.blueprints` (`asset_path`, `name`) naming every loaded Blueprint in `BS_Error`. `restart_pie` inherits the refusal through `StartPIE` and forwards it through its deferred callback (the ticker used to drop every synchronous start refusal, leaving the client to time out). The engine's pre-play pass (\(PlayLevel.cpp\): `ResolveDirtyBlueprints` → `ShowCompilationErrorsDialog`) shows a modal dialog inside `PlayInEditor`; a modal dialog runs a nested message loop on the game thread, so the deferred response can never arrive. |
| 2 | `graph.remove_nodes` reported `has_native_default: true` for an event node whose parent function is no longer an event | Add `overridable` (the resolved declaration carries `FUNC_BlueprintEvent`, so the node really overrides something) and compute `has_native_default` only for an overridable native declaration. A now-`BlueprintCallable` function has no `_Implementation`, so removing the node falls back to nothing. The interface reachability rule is unchanged. |
| 3 | `reflect.class_hierarchy` listed and counted the `SKEL_` skeleton class | Already fixed on the target revision by `65f6f0a8` (issue 335 review: the walk and its engine-ancestor precompute skip `SKEL_`/`REINST_`). Verified, no production change. The same unfiltered `GetDerivedClasses` count remained in `reflect.search` and `reflect.class_detail` (`blueprint_children_count` counted the generated class and its skeleton/reinstancing stubs), so one `IsEditorInternalReflectClass` predicate now filters both. `reflect.find_overrides` already filtered `SKEL_` and is untouched. |
| 4 | Finding a Blueprint by name needed a filesystem search or a loaded scope | `blueprint.list` accepts `name_filter`, a case-insensitive substring of the asset name, combinable with `path`, `type` and `exclude_types`. The declared type is enforced: a JSON number or boolean is `INVALID_FIELD` (the JSON layer would otherwise coerce it to text). Null or an empty string means "no filter". |
| 5 | `core.get_operation_schema` rejected the dotted `domain.command` name that error responses report in `_command` | Accept `operation` (e.g. `blueprint.export_snapshot`) as an alternative to `domain`+`command`, exclusive with either split field and with the `operations` batch array. The value has to be a JSON string: the JSON layer coerces numbers, so the declared type is checked instead of answered as an unknown command. Batch entries accept `{operation}` too. Exactly one dot is required: no domain, no command, or a command containing another dot is refused. |

## Compatibility

- Item 1 is the requested behavioral change: `start_pie` used to queue a session and hang; it now answers
  immediately. The engine keeps its own prompt for callers that are not Cortex; nothing is suppressed or
  auto-clicked, and no Blueprint state is mutated.
- Item 2 is additive (`overridable`) plus a correction: `has_native_default` becomes `false` in exactly the
  case where the removal has no fallback. Existing `BlueprintNativeEvent` and `BlueprintImplementableEvent`
  answers are unchanged.
- Items 3-5 are additive: an optional filter, an optional param alias and corrected counts. Existing requests
  keep working.

## Non-goals

- No suppression of engine dialogs; the command refuses instead of pretending there are no errors.
- No forcing of play settings or automatic compile-and-continue behavior.
- No new Blueprint search route; `reflect.search` stays class-based and `blueprint.search` keeps its asset
  scope.
- No changes to parent gitlinks or unrelated modules.

## Remaining scope

Two engine prompts can still appear after the preflight: the `AutoRecompileBlueprints=false` Yes/No prompt for
dirty Blueprints, and the compile-errors dialog for a dirty Blueprint whose pre-play auto-compile fails (the
preflight cannot know the result without compiling first). Tracked as `TD-EDITOR-008` in
`docs/tech-debt/cortex-editor-tech-debt.md`.

**Design:** [2026-12-09-issue341-inspection-gaps-impl.md](2026-12-09-issue341-inspection-gaps-impl.md)
