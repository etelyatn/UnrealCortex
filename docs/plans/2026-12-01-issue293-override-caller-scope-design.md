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
  is its `FunctionReference` target class. When a pin is linked into the call's self pin, that linked class is the
  dispatch class instead: the Blueprint editor always names the declaring class in an external function reference,
  and a Blueprint below the declaring class gets a self-context reference even when the call is made through a
  target-typed reference. A Self node's linked pin carries `PSC_Self` rather than a class object and resolves to the
  owning Blueprint's class. A call in the Blueprint itself, in a subclass, or in another Blueprint through a reference
  typed as the Blueprint (or a subclass) qualifies.
- A `UK2Node_CallParentFunction`: the dispatch class is the owning Blueprint's direct parent class, not the
  declaring class. Only a parent call in a subclass whose parent chain falls into the removed Blueprint's class
  qualifies (the common subclass-calls-parent case); the Blueprint's own `Call Parent` leaves its override and is
  excluded.
- Calls through an ancestor class (the declaring class, `UserWidget`, or an intermediate base) with no target-typed
  link are not attributed to the removed Blueprint. The pre-flight describes direct call sites; dynamic dispatch
  through an ancestor-typed variable is not statically attributable.
- Nodes in the removal set are still excluded. The scan still resolves a copy of each reference and never rewrites
  the node.

### Completeness and `unloaded_referencers`

A call dispatched to this Blueprint or a derived Blueprint can live in the class's own package or in a package that
references it. Asset-registry package dependencies are direct, so a grandchild Blueprint imports its parent's
package, not this Blueprint's; the derived class set supplies the intermediate packages. Completeness therefore uses
the candidate caller packages: the removed Blueprint's package, every derived Blueprint package, and the
asset-registry referencers of all of them. The class chain up to the declaring class is no longer used:

- `blueprint_callers_complete` is true only when the declaration resolved, the asset registry is ready, and every
  candidate package is loaded (a resident package with an unloaded asset is not inspected).
- `unloaded_referencers` lists the unloaded candidates (sorted, capped at 50) and
  `unloaded_referencer_count` is their full count. An unresolved declaration keeps an empty list and no completeness
  claim, as before.
- The declaring engine/native package and ancestor class packages no longer contribute referencers.

## Non-goals

- No runtime dataflow that proves an ancestor-typed call receives this Blueprint instance.
- No C++ call-site enumeration; `native_callers: "not_enumerable"` is unchanged.
- No change to `has_native_default`, `declared_in`, `native_declaration`, `declaration_resolved`, removal, cascade,
  transactions or the response envelope.

## Verification

- `Cortex.Graph.Issue293.RemoveNodes.CallerScope`: a sibling Blueprint's `Call Parent`, self-context call and
  declaring-class-linked call are not callers; a subclass self-context call, an external call typed as the removed
  Blueprint, and an editor-made owner call linked from a target-typed variable are callers.
- `Cortex.Graph.Issue293.RemoveNodes.EngineEventReferencers`: removing `ReceiveBeginPlay` from an unsaved Blueprint
  reports zero unloaded referencers and claims completeness, regardless of the unloaded `/Script/Engine` corpus.
- `Cortex.Graph.Issue293.RemoveNodes.DerivedPackageCompleteness`: a saved child and grandchild are registered derived
  classes; the unloaded grandchild package is not a direct referencer of the target package but is listed as an
  unloaded candidate and blocks the completeness claim.
- Updated #277 tests pin the same narrowing (`OverrideEvents`, `OverrideEventsCompleteness`,
  `OverrideEventsResidentPackageUnloadedAsset`, `OverrideEventsCallerRedirect`) and the existing scope/refusal tests
  stay green.
