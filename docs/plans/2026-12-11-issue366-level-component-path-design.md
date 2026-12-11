# Issue 366: Discoverable component property paths — design

**Issue:** [etelyatn/UnrealCortex#366](https://github.com/etelyatn/UnrealCortex/issues/366)
**Date:** 2026-12-11
**Status:** Implemented

## Problem

`level_compose` documents `{"PointLightComponent0.Intensity": 5000}` for a spawned `PointLight`, but
`PointLightComponent0` is not the component's internal object name: `APointLight` subclasses
`ALight`, whose default subobject is named `LightComponent0` (`Engine/Private/Light.cpp`). The
documented path therefore fails with `PROPERTY_NOT_FOUND`, and a caller has no way to guess the
correct string from the example.

Discovery already exists: `level.list_components` reports each component's internal `name` and
`class`, `include_properties=true` adds a bounded editable-property inventory, and
`level.describe_class` lists the full admitted property set for a class. The missing pieces are a
correct example, an explicit path grammar, and a stable way to address a component whose internal
name the caller cannot know in advance.

## Decision

### Path grammar

A component property path is `<component>.<property path>`:

- `<component>` is either the component instance name returned by `level.list_components`
  (for example `LightComponent0`) or a component class name (`PointLightComponent`,
  optionally `UPointLightComponent`).
- A class name resolves only when exactly one component on the actor has that exact class.
  The match is case-sensitive and does not traverse the class hierarchy, so `LightComponent`
  does not silently select a `PointLightComponent`.
- An instance name always wins over a class match, so an instance literally named
  `PointLightComponent` remains addressable.
- Two or more components of the same class are ambiguous: the command refuses with
  `AMBIGUOUS_COMPONENT` and lists the candidate instance names. It never picks the first
  match, because a silent wrong-component write is worse than a refused call.
- No match keeps the existing `COMPONENT_NOT_FOUND` shape, with `suggestions`.

`level.get_component_property` / `level.set_component_property` take the component identifier in
the `component` field, and their batched `items` forms use the same preflight/commit resolution.
The component commands' `property` field remains a single property name (flat lookup), so the
component fallback in the actor commands resolves exactly `<component>.<property name>` and does
not introduce a second nested-path grammar.

`level.get_actor_property` / `level.set_actor_property` take the whole dotted path in `property`.
They first resolve the path as an actor UPROPERTY path exactly as today. Only when the first
segment is not an actor property do they resolve that segment as a component identifier and
resolve the remaining path against the component. If the first segment is an actor property, the
current behavior is unchanged: a deeper failure is still `PROPERTY_NOT_FOUND` and is not
reinterpreted as a component lookup.

`remove_component` keeps its exact-instance-name lookup; class-prefix removal is destructive and
is not part of this request.

### Write semantics

A component-target write uses the same component contract regardless of which command reaches
it: `Component->Modify()`, `PreEditChange`, the generic value write, `PostEditChangeProperty`,
`MarkRenderStateDirty`, and a viewport redraw. The existing `set_component_property` write block
is extracted into one helper and reused by the actor-command fallback, so undo journals the
component (an `AActor::Modify()` alone does not record component contents) and editor rendering
updates immediately. The transaction scope stays with the command so each call produces one undo
step.

### Documentation and discovery

- The `level_compose` / `level_batch` example becomes
  `{"PointLightComponent.Intensity": 5000}`, which works both through the batch
  component-property route and through `set_actor_property`.
- The batch docstring and capability descriptions state the path grammar and point at
  `list_components` (`name`, `class`, `include_properties`) and `describe_class` for discovery.
- `docs/systems/cortex-level.md` gains a component-path section; the toolkit level resources are
  synchronized to the corrected example and grammar.
- `level.list_components`' response shape is unchanged: the bounded `include_properties`
  inventory (first 20 admitted properties plus `total_property_count`,
  `returned_property_count`, `properties_complete`) and `describe_class` already cover the
  discovery request.

## Rejected alternatives

- **Pick the first class match.** The suggested "first matching component" can write the wrong
  component when an actor has two lights or two meshes. Refusing with candidates is actionable
  and safe.
- **Match subclass names** (`LightComponent` selecting `PointLightComponent`). It enlarges the
  match set and creates ambiguity for no requested case.
- **Return every property from `list_components`.** The bounded window is an existing, tested
  contract; `describe_class` is the full-class discovery path.
- **Change `remove_component` too.** Identifier-based deletion could remove a component the
  caller did not name. The request is about property read/write.

## Risks

- Class and instance names can collide; exact instance names take precedence, preserving every
  existing caller.
- An actor property whose name equals a component class is resolved as the actor property
  first, preserving current `set_actor_property` semantics.
- The fallback only runs when the first segment is not an actor property. A component-like
  typo (`PointLightComponent0.Intensity`) now reports `COMPONENT_NOT_FOUND` with suggestions
  instead of `PROPERTY_NOT_FOUND`; no existing test or consumer pins the old code for that
  input.

## Limitations / excluded slices

- The grammar applies to `level.*` property commands only. `qa.set_actor_property` keeps its
  current actor-path resolver; propagating the grammar to `CortexQA` is a separate decision.
- Subclass-name matching is excluded (see rejected alternatives), as is `remove_component` by
  class.
- `docs/systems/cortex-level.md` lives in the parent CortexSandbox repository, not in the plugin
  submodule; its update is a separate parent-repo commit.

## Verification

- New C++ automation tests fail before the change: class-name component read/write,
  `U`-prefixed class, ambiguous class refusal, and actor-property paths using both the instance
  name and an `U`-prefixed class name.
- Existing `Cortex.Level+`, `Cortex.Core+` and Python `test_level_batch.py` / `test_level_tools.py`
  stay green after the change.
- A live editor smoke on the sandbox project exercises the documented example through
  `level_compose` and through `set_actor_property` on a spawned `PointLight`.
