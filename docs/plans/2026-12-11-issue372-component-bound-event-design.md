# Issue 372: configured component-bound events — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/372 (bug/feature, UE 5.8).

## Problem

`graph.add_node` accepts `node_class: "K2Node_ComponentBoundEvent"` because any resolvable
`UEdGraphNode` class is accepted, but no construction parameter can configure it. The created node
keeps `ComponentPropertyName`/`DelegatePropertyName` as `NAME_None`, has no event reference, and
titles itself "None (None)"; `UK2Node_ComponentBoundEvent::InitializeComponentBoundEventParams`
is never called. `graph.apply_patch` shares the same contract and therefore has the same gap.

The engine path the editor uses (the "+" under a widget variable's Events) is
`FKismetEditorUtilities::CreateNewBoundEventForClass` /
`UBlueprintBoundEventNodeSpawner::BindToNode`: resolve the component property and the delegate,
create the node, call `InitializeComponentBoundEventParams(ComponentProperty, DelegateProperty)`,
then allocate the default pins. The initializer stores the component property name, the delegate
property name and its authoritative owner class, wires `EventReference` to the delegate signature,
and sets the generated `BndEvt__...` custom function name.

The migration trigger: a Designer widget is renamed or retyped (or a Blueprint dispatcher is
replaced by a native delegate), so the old bound event is removed and must be created again on the
new component property/delegate. Without this route the only workaround is native C++ binding plus
a `BlueprintImplementableEvent`, which needs a build.

## Decisions

1. **A `ComponentBoundEvent` family in `FCortexGraphNodeContract`**, resolved to
   `UK2Node_ComponentBoundEvent`. Required params are `component_name` and `delegate_name`; there is
   no unconfigured form. Because `graph.add_node`, `graph.describe_node` and the `graph.apply_patch`
   node shell all consume the same contract (`Validate`, `Describe`, `ApplyNodeConstructionParams`),
   the family is available on all three routes with one definition. `apply_patch` node objects are
   additive support, not a separate implementation. The family accepts no other construction
   params: extra fields are refused instead of being silently ignored, because `function_name` on
   this `UK2Node_Event` subclass would otherwise reach the generic event branch and overwrite the
   configured event reference.
2. **Component resolution.** The component is an `FObjectProperty` with `CPF_BlueprintVisible`,
   found by a hierarchy-walking `FindFProperty<FObjectProperty>` from the Blueprint's skeleton class
   (falling back to the generated class), exactly as the engine does (`IsDelegateValid` and the UMG
   `BindToEventProperty` route both use `FindFProperty`). This covers a Blueprint variable, an SCS
   component variable, a designer widget variable and an inherited native component property. A
   designer widget found in the `WidgetTree` whose property is absent and whose `bIsVariable` is
   false gets the existing actionable `umg.set_widget_variable` guidance; a missing property on a
   compiled widget variable prompts a Blueprint compile, mirroring the engine's
   "Failed to find widget variable" refusal. A widget property that exists only as a hidden
   auto-generated binding is refused by the visibility check. External owner classes are not
   accepted: a bound event binds a property of the Blueprint's own class.
3. **A binding exists at most once.** `FKismetEditorUtilities::FindBoundEventForComponent` is the
   engine's own duplicate guard (the UMG details route and `UK2Node_ComponentBoundEvent::CanPasteHere`
   both use it). The family refuses a second binding for the same component property + delegate with
   `INVALID_OPERATION`, naming the existing node. `graph.apply_patch` applies the same check only for
   a **new** deterministic identity; a replay of a successful patch is reconciled by its existing
   node GUID before that check, so idempotent replay keeps working. Because planned nodes live only
   in the transient planning graph, one patch also refuses two new nodes that name the same
   component/delegate pair. The pair is part of the planned identity, so a replay that changes it is
   refused by the readback comparison instead of silently reusing the old binding.
4. **Delegate resolution.** The delegate must be an `FMulticastDelegateProperty` on the component
   property's class (`PropertyClass`), carry `CPF_BlueprintAssignable`, and have a signature
   function. This matches the editor spawner's binding compatibility rule without re-implementing
   its category-visibility filter.
5. **Engine parity on apply.** On success the contract calls
   `InitializeComponentBoundEventParams(ComponentProperty, DelegateProperty)` exactly as the editor
   does; the caller then allocates default pins, so the node arrives with the delegate's parameter
   pins, `Delegate` output pin and `Then` pin. The engine's `ReconstructNode()` is not called
   separately: the node is new and has no pins yet, which is the `SpawnNode` path, not the
   re-binding path (`BindToNode`). The property object must exist: a widget variable that is
   marked `is_variable` but has not been compiled yet is refused with a compile prompt rather than
   hand-initializing the node from the widget class.
6. **Refuse before mutation.** `Validate` runs before `FScopedTransaction`/`Graph->Modify()` and
   before any node is created, so an unconfigured or invalid request leaves the graph unchanged.
   `graph.add_node` also refuses the resolved class when the target graph is not an ubergraph (the
   engine's `IsCompatibleWithGraph` rule that planning already applies), so a bound event cannot be
   created into a function or macro graph where it could never compile. This is the issue's
   "refuse unconfigured creation" requirement.
7. **Readback.** `graph.apply_patch`'s `CompareNodeSymbol` resolves native state by node class.
   `UK2Node_ComponentBoundEvent` derives from `UK2Node_Event`, so the new branch must precede the
   event branch and compare `component_name`/`delegate_name` against
   `ComponentPropertyName`/`DelegatePropertyName`. Serialized bound events and the `graph.add_node`
   response also publish `component_name` and `delegate_name` (additive fields next to
   `class`/`display_name`), so a consumer can verify the binding without parsing the title.
8. **Actor-bound events are refused, not authored.** `UK2Node_ActorBoundEvent` identifies its target
   with a live `AActor*` (`EventOwner`) in a level script graph, not an object property of the
   Blueprint class. `graph.add_node` addresses a Blueprint asset by path and has no actor-addressing
   scheme or level-package save lifecycle for that mutation; configuring it cannot be done from
   `component_name`/`delegate_name`. Because the issue also asks to stop leaving dead "None (None)"
   nodes, the class is marked unsupported by the contract with a reason pointing at TD-GRAPH-012
   instead of keeping the generic class-path fallback. No `ActorBoundEvent` family is added.

## Error contract

All refusals are native contract errors raised before any mutation. Field-scoped refusals use
`INVALID_FIELD` with `error.details.field`, `error.details.message` and `error.details.describe_node`;
graph-state refusals use `INVALID_OPERATION`.

| Case | Code | Message intent |
|---|---|---|
| No `params.component_name` | `INVALID_FIELD` | `ComponentBoundEvent requires params.component_name` |
| No `params.delegate_name` | `INVALID_FIELD` | `ComponentBoundEvent requires params.delegate_name` |
| Unknown construction param | `INVALID_FIELD` | Names the field and the two accepted params |
| Component property not found | `INVALID_FIELD` | Name and Blueprint class; lists the accepted component sources |
| Designer widget not a variable and not a property | `INVALID_FIELD` | `umg.set_widget_variable` guidance |
| Widget variable property missing after `is_variable` | `INVALID_FIELD` | Compile the Blueprint and retry |
| Object property is not `CPF_BlueprintVisible` | `INVALID_FIELD` | Property is not Blueprint-visible |
| Non-object property | `INVALID_FIELD` | A bound event needs an object property |
| Delegate not found on the component class | `INVALID_FIELD` | Delegate + component class |
| Delegate is not `CPF_BlueprintAssignable` | `INVALID_FIELD` | Delegate + class; `BlueprintAssignable` required |
| Delegate has no signature function | `INVALID_FIELD` | Delegate cannot provide event pins |
| A binding for this component + delegate already exists | `INVALID_OPERATION` | Names the existing node/GUID; remove or reuse it |
| Target graph is not an ubergraph | `INVALID_OPERATION` | Bound events require an event graph |
| `K2Node_ActorBoundEvent` requested | `INVALID_FIELD` | Needs a live level actor/level script; TD-GRAPH-012 |

## Non-goals

- Actor-bound event authoring and its level-actor addressing (see decision 8; TD-GRAPH-012).
- Auto-creating a missing component variable or toggling `bIsVariable`; the documented repair stays
  `umg.set_widget_variable`.
- Auto-compiling the Blueprint so a just-toggled widget variable becomes bindable. `add_node`
  performs no compile today; the caller compiles, as the engine's `BindToEventProperty` also
  requires the skeleton property to exist.
- Changing `K2Node_AddDelegate`/`CreateDelegate` or native C++ binding generation.
- Generalizing the unknown-param refusal or the duplicate-binding rule to other node families. Both
  are family-scoped because only this family is initializer-driven and identity-bearing.
