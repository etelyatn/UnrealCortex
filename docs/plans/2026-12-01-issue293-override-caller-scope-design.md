# Issue 293 design: override-event callers scoped to the removed Blueprint

**Request:** [UnrealCortex#293](https://github.com/etelyatn/UnrealCortex/issues/293), split from #288 item 2. Feedback
from a Widget Blueprint-to-C++ migration on 0.4.33 (Windows and macOS): removing `Event Construct` and
`Event PreConstruct` from a Widget Blueprint with `graph.remove_nodes` reported parent-function calls in unrelated
Widget Blueprints and about 400 `unloaded_referencers` of `UserWidget`.

**Base:** `f09c0880` (main, 0.4.41).

## Root cause

`FCortexGraphOverrideEvents::Describe` (added for #277 item 11) answers two different questions with one over-broad
predicate:

1. `CollectOverrideCallerSites` accepts any loaded call node whose scope class is a child of the declaring class:
   `Scope->IsChildOf(DeclaringClass)`. For a native engine event such as `UserWidget::Construct`, every Widget
   Blueprint class qualifies, so an unrelated Widget Blueprint's own `Call Parent: Construct` is reported even though
   it can never dispatch to the removed Blueprint's override. A `UK2Node_CallParentFunction` is worse: its
   `FunctionReference` names the declaring class, but its dispatch starts at the owning Blueprint's direct parent
   class, which the scan never consults.
2. Referencer completeness walks every package in the class chain up to the declaring class, including the declaring
   engine `/Script` package. Every Widget Blueprint asset references `/Script/UMG`, so `unloaded_referencers`
   lists the whole unloaded Widget Blueprint corpus.

Neither field is wrong about the declaring function; both are wrong about the removed **override**.

## Contract

### `blueprint_callers`

A loaded call node is reported only when its dispatch scope is the removed Blueprint's class or a subclass of it:

- A normal `UK2Node_CallFunction`: the self-context scope is the owning Blueprint's class; an external call's scope
  is its `FunctionReference` target class. A call in the Blueprint itself, in a subclass, or in another Blueprint
  through a reference typed as the Blueprint (or a subclass) qualifies.
- A `UK2Node_CallParentFunction`: the dispatch class is the owning Blueprint's direct parent class, not the
  declaring class. Only a parent call in a subclass whose parent chain falls into the removed Blueprint's class
  qualifies (the common subclass-calls-parent case); the Blueprint's own `Call Parent` leaves its override and is
  excluded.
- Calls through an ancestor class (the declaring class, `UserWidget`, or an intermediate base) are not attributed to
  the removed Blueprint. The pre-flight describes direct call sites; dynamic dispatch through an ancestor-typed
  variable is not statically attributable.
- Nodes in the removal set are still excluded. The scan still resolves a copy of each reference and never rewrites
  the node.

### Completeness and `unloaded_referencers`

A package can contain a call dispatched to this Blueprint only if it references the Blueprint's package (its own
package is loaded by definition; subclass and owner packages carry a hard reference to it). Completeness therefore
uses the asset-registry referencers of the removed Blueprint's package, not of the class chain up to the declaring
class:

- `blueprint_callers_complete` is true only when the declaration resolved, the asset registry is ready, and every
  referencer of the Blueprint's package is loaded (a resident package with an unloaded asset is not inspected).
- `unloaded_referencers` lists those unloaded referencers (sorted, capped at 50) and
  `unloaded_referencer_count` is their full count. An unresolved declaration keeps an empty list and no completeness
  claim, as before.
- The declaring engine/native package and ancestor class packages no longer contribute referencers.

## Non-goals

- No runtime dataflow that proves an ancestor-typed call receives this Blueprint instance.
- No C++ call-site enumeration; `native_callers: "not_enumerable"` is unchanged.
- No change to `has_native_default`, `declared_in`, `native_declaration`, `declaration_resolved`, removal, cascade,
  transactions or the response envelope.

## Verification

- `Cortex.Graph.Issue293.RemoveNodes.CallerScope`: a sibling Blueprint's `Call Parent` and self-context call are not
  callers; a subclass self-context call and an external call typed as the removed Blueprint are callers.
- `Cortex.Graph.Issue293.RemoveNodes.EngineEventReferencers`: removing `ReceiveBeginPlay` from an unsaved Blueprint
  reports zero unloaded referencers and claims completeness, regardless of the unloaded `/Script/Engine` corpus.
- Updated #277 tests pin the same narrowing (`OverrideEvents`, `OverrideEventsCompleteness`,
  `OverrideEventsResidentPackageUnloadedAsset`, `OverrideEventsCallerRedirect`) and the existing scope/refusal tests
  stay green.
