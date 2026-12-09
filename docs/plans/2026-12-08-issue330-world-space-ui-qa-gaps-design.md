# Issue 330 design: World-space UI QA gaps

**Request:** [UnrealCortex#330](https://github.com/etelyatn/UnrealCortex/issues/330). Four gaps found while inspecting and testing a world-space `UWidgetComponent` UI in PIE:

1. No command sends pointer events (press, release, hover, scroll, click) to a world-space `UWidgetComponent`.
2. `umg.get_widget` and `umg.get_tree` omit `USizeBox` overrides and other non-default widget properties.
3. `umg.get_live_widgets` / `umg.snapshot_live_widgets` neither flag mid-transition CommonUI switchers/stacks, allow waiting for transitions to finish, nor report the accumulated render-transform scale affecting `absolute_size`.
4. `blueprint.set_component_defaults` gives a generic `COMPONENT_NOT_FOUND` message when targeting a native or inherited component instead of naming the working route.

## 1. World-space `UWidgetComponent` interaction (`qa.interact_widget`)

Add `qa.interact_widget` in `CortexQA` (`CortexQAWidgetOps.h/.cpp`; `CortexQA.Build.cs` adds private engine dependency `"UMG"` — no cross-domain dependency on `CortexUMG`).

### Parameters (`StrictParams`)

| Param | Type | Required | Notes |
|---|---|---|---|
| `actor` | string | yes | PIE actor identifier (`FCortexQAUtils::FindActorByName`) |
| `action` | string | yes | `"click"`, `"press"`, `"release"`, `"hover"`, or `"scroll"` |
| `component` | string | no | `UWidgetComponent` name on the actor; optional when the actor has exactly one `UWidgetComponent` (0 -> `COMPONENT_NOT_FOUND`, >1 -> `AMBIGUOUS_COMPONENT`) |
| `widget_name` | string | no | Child `UWidget` name inside the component's `UserWidget` (searches root `WidgetTree` then nested `UUserWidget` trees); mutually exclusive with `x`/`y` |
| `x` | number | no | Finite widget-space X coordinate in `[0, EffectiveDrawSize.X)`; required with `y` when `widget_name` is omitted |
| `y` | number | no | Finite widget-space Y coordinate in `[0, EffectiveDrawSize.Y)`; required with `x` when `widget_name` is omitted |
| `button` | string | no | `"left"` (default), `"right"`, or `"middle"`; rejected on `hover` and `scroll` |
| `scroll_delta` | number | no | Finite non-zero scroll wheel delta in Slate wheel notches (`> 0` up, `< 0` down); required on `scroll`, rejected on other actions |

### Execution, Coordinates & Virtual User Lifecycle

1. Validate parameter combinations and types before world/actor lookup (`INVALID_FIELD` on unknown action/button, both `widget_name` and `x`/`y`, missing target, partial `x`/`y`, non-finite numbers, `button` with `hover`/`scroll`, `scroll_delta` missing/zero/non-scroll).
2. Require active PIE (`PIE_NOT_ACTIVE`), resolve actor (`ACTOR_NOT_FOUND`), resolve `UWidgetComponent` (`COMPONENT_NOT_FOUND`, `AMBIGUOUS_COMPONENT`, or `TYPE_MISMATCH` if named component is not a `UWidgetComponent`).
3. Require `Space == EWidgetSpace::World` (`INVALID_OPERATION` for screen-space components) and a valid `SlateWindow = WidgetComponent->GetVirtualWindow()` (`INVALID_OPERATION` if the virtual window is not built).
4. Determine `EffectiveDrawSize = WidgetComponent->GetCurrentDrawSize()` (falling back to `GetDrawSize()` if `CurrentDrawSize` is zero). Resolve `TargetCoord` in `SVirtualWindow` local space:
   - If `widget_name` is set: locate the `UWidget` (`WIDGET_NOT_FOUND` if missing), require `GetCachedWidget().IsValid()` and positive `GetCachedGeometry().GetAbsoluteSize()` (`INTERACTION_FAILED` if unbuilt/collapsed), and convert its center into virtual-window space via `SlateWindow->GetCachedGeometry().AbsoluteToLocal(ChildGeom.GetAbsolutePositionAtCoordinates(FVector2D(0.5, 0.5)))`.
   - Otherwise validate `(x, y)` lies within `[0, EffectiveDrawSize.X) x [0, EffectiveDrawSize.Y)` (`INVALID_FIELD` if negative/non-finite; `INTERACTION_FAILED` if outside `EffectiveDrawSize`).
5. Query `WidgetComponent->GetHitWidgetPath(TargetCoord, /*bIgnoreEnabledStatus=*/false)` to build `FWidgetPath HitPath`.
   - Maintain a dedicated virtual Slate user (`TSharedPtr<FSlateVirtualUserHandle>`, `VirtualUserIndex = 99`, `PointerIndex = 0`) and `TSet<FKey> PressedKeys`, bound to `FEditorDelegates::EndPIE` and `FCortexQAModule::ShutdownModule()` so any held capture/focus/pressed state is released and the virtual user is unregistered when PIE ends or the module unloads.
   - For `release`: if `HitPath` is empty AND the virtual user currently holds mouse capture (`SlateUser->HasCapture(0)`), still route `RoutePointerUpEvent(FWidgetPath(), PointerEvent)` so capture is cleanly released; otherwise an empty `HitPath` returns `INTERACTION_FAILED` with `draw_size` and `coordinates`.
6. Dispatch `FPointerEvent` (resolved `InputDeviceId` via `IPlatformInputDeviceMapper`, `LastLocalHitLocation` from `WidgetComponent->GetLastLocalHitLocation()`):
   - `hover`: `RoutePointerMoveEvent(HitPath, PointerEvent, false)` (`hit` can be `true` while `handled` is `false` for passive hoverable widgets; Slate updates `IsHovered()`).
   - `press`: refuse duplicate press on an already-pressed key (`INVALID_OPERATION`); dispatch `RoutePointerMoveEvent` (so `SButton::IsHovered()` is `true`), then `RoutePointerDownEvent`, recording `Key` in `PressedKeys`.
   - `release`: dispatch `RoutePointerUpEvent` and remove `Key` from `PressedKeys`.
   - `click`: refuse if `Key` is already pressed (`INVALID_OPERATION`); dispatch `RoutePointerMoveEvent` -> `RoutePointerDownEvent` -> `RoutePointerUpEvent` cleanly without leaving `Key` pressed.
   - `scroll`: dispatch `RouteMouseWheelOrGestureEvent(HitPath, WheelEvent, nullptr)` using `EKeys::MouseWheelAxis` and `scroll_delta`.

### Readback

Returns `actor`, `component`, `action`, `coordinates` (`{x, y}`), `draw_size` (`{x, y}`), `hit` (bool), `handled` (bool), `hit_widget` (deepest matched `UWidget` name or `null`), `hit_widget_class` (class name or `null`), `hit_slate_widget` (leaf `SWidget` type string or `null`), and `hit_path` (ordered array of `{widget, class, slate_type}` along the hit path).

## 2. Non-default widget properties (`umg.get_widget` and `umg.get_tree`)

Add a shared helper `BuildNonDefaultPropertiesJson(const UWidget* Widget, bool bCompactForTree)` in `CortexUMGWidgetTreeOps.cpp` comparing `Widget` against `Widget->GetClass()->GetDefaultObject()`:

- **Typed allowlist:** `CPF_Edit` properties excluding `CPF_Transient`, `CPF_DuplicateTransient`, `CPF_NonPIEDuplicateTransient`, `CPF_Deprecated`, `CPF_DisableEditOnInstance`, and already-emitted structural fields (`bIsVariable`, `Slot`, `Slots`):
  - Always admitted (`get_tree` and `get_widget`): `FBoolProperty`, `FNumericProperty` (incl. `FByteProperty`/`FEnumProperty`), `FStrProperty`, `FNameProperty`, `FTextProperty`, and compact value `FStructProperty` (`Vector2D`, `Vector2f`, `Margin`, `LinearColor`, `SlateColor`, `Anchors`).
  - `get_widget` only (`bCompactForTree = false`): also admits other `FStructProperty` types (excluding `PointerToUberGraphFrame` and structs containing `UObject` widget references). Object references, interfaces, delegates, arrays, sets, and maps are excluded in both modes.
- **`bOverride_*` edit-condition pairs (`USizeBox`, `USpinBox`, `UWidget::bOverride_Cursor`, etc.):** a property `<Name>` is paired with a sibling `FBoolProperty` named `bOverride_<Name>` only when both are `CPF_Edit` and share the exact same `UStruct*` owner (`BoolProp->GetOwnerStruct() == TargetProp->GetOwnerStruct()`):
  - Emit `<Name>` iff `bOverride_<Name>` is `true` on `Widget` (even when `<Name>` equals `0.0`), and omit `<Name>` when `bOverride_<Name>` is `false` (ignoring stale unapplied values).
  - Omit the redundant `bOverride_<Name>` boolean itself when paired.
- **Emission:** sorted keys; `get_tree` omits `non_default_properties` when empty and when `names_only=true`; `get_widget` always includes `non_default_properties` (empty `{}` when none).

## 3. CommonUI transitions and render scale (`umg.get_live_widgets`, `umg.snapshot_live_widgets`, `umg.diff_live_widgets`)

Keeping `CortexUMG`'s zero link dependency on the optional `CommonUI` plugin:

1. **Render scale in `BuildGeometryJson`:** add `render_scale` (`{x, y}`) from `Geometry.GetAccumulatedRenderTransform().GetMatrix().GetScale().GetVector()` (non-negative scale decomposition of the 2x2 accumulated render-transform matrix; `(1, 1)` unscaled, `(1.25, 1.25)` at peak CommonUI Zoom transition, `(0, 0)` zero-scaled, invariant to rotation).
2. **Mid-transition detection (`CollectActiveTransitions`):** dynamically resolve `/Script/CommonUI.CommonAnimatedSwitcher` and `/Script/CommonUI.CommonActivatableWidgetContainerBase` via `FindObject<UClass>` (safe no-op returning idle when CommonUI is absent):
   - `UCommonAnimatedSwitcher` (includes `UCommonActivatableWidgetSwitcher`): locate `IsTransitionPlaying` `UFunction`, verify zero input params and boolean `ReturnValue` property, and invoke via `ProcessEvent`.
   - `UCommonActivatableWidgetContainerBase` (includes `UCommonActivatableWidgetStack`, `UCommonActivatableWidgetQueue`): UE 5.8 exposes no `IsTransitionPlaying` `UFunction` on container base, so perform a best-effort structural check on its `SOverlay` root (`GetChildren()->Num() >= 2`, slot 0 `SCommonAnimatedSwitcher`, slot 1 `SSpacer` input guard with `GetVisibility() == EVisibility::Visible`).
   - Walk `Instance->WidgetTree`, nested `UUserWidget` trees, and container active widgets (cycle-guarded by visited `UWidgetTree*` set).
   - Emit `transition_active` (`bool`) and `active_transitions` (`[{widget_name, class}]`) per instance, plus `transition_active` (`bool`) at the top level of `get_live_widgets` and `snapshot_live_widgets` (file and response).
   - **Snapshot/diff compatibility:** keep `FindMissingInstanceField` unchanged for existing format-v2 snapshots, and skip `transition_active` / `active_transitions` in `FlattenInstance` so capture-time transition metadata does not cause false diffs on older baselines (while `geometry.render_scale` participates in geometry diffs).
3. **`wait_for_transitions` option:** optional `wait_for_transitions` (bool, default `false`) and `transition_timeout` (number in `(0, 30]`, default `5.0`) on `get_live_widgets` and `snapshot_live_widgets` (`StrictParams`):
   - When `false` or when no transitions are active: synchronous return as before.
   - When `true` and transitions are active: defer via `FCortexPIEUtils::StartDeferredPIEPoll` (`bPollWhilePaused = false`, since transitions advance on unpaused PIE ticks) using a shared capture/write completion callback until transitions clear, returning `CONDITION_TIMEOUT` with active transition details on timeout or `PIE_TERMINATED` if PIE ends.
   - Update `_dispatch_timeout` in `MCP/src/cortex_mcp/tools/routers.py`: for `umg.get_live_widgets` and `umg.snapshot_live_widgets` when `params.get("wait_for_transitions") is True`, return `_requested_seconds(params.get("transition_timeout"), 5.0) + _DEFERRED_TIMEOUT_MARGIN`.

## 4. `blueprint.set_component_defaults` native/inherited component guidance

Share a helper `BuildComponentNotFoundErrorMessage(UBlueprint* Blueprint, const FString& ComponentName)` between `PreflightSetComponentDefaults` and `SetComponentDefaults` in `CortexBPComponentOps.cpp` with deterministic precedence:

1. Exact `FObjectProperty` name match on `Blueprint->GeneratedClass` (fallback `ParentClass`) whose `PropertyClass->IsChildOf(UActorComponent::StaticClass())`: name the native component, its parent class, and `blueprint.set_class_defaults` with `{"<PropName>.<Field>": ...}`.
2. CDO subobject `GetName() == ComponentName` matched to `FObjectProperty` values on `GeneratedClass` (sorted deterministically if multiple properties alias the component): point to `blueprint.set_class_defaults` with `{"<PropName>.<Field>": ...}`.
3. CDO `GetComponents()` native component match without an exposed `FObjectProperty`: explain it is a native component without an exposed component property.
4. Walk `ParentClass` `UBlueprintGeneratedClass` super chain for an inherited `USCS_Node` matching `ComponentName` and resolve `Cast<UBlueprint>(ParentBPGC->ClassGeneratedBy)` to point to `blueprint.set_component_defaults` on the owning parent Blueprint path.
5. Fallback: preserve the existing `"Owned SCS component template not found"` and `"only mutates components owned by this Blueprint's SimpleConstructionScript"` wording across all branches.

## Non-goals

- Do not add a `CommonUI` module dependency to `CortexUMG.Build.cs`.
- Do not cross-couple `CortexQA` and `CortexUMG`.
- Do not mutate native components through `set_component_defaults`; keep `set_class_defaults` as the single mutation owner.

## Acceptance

| Criterion | Proof |
|---|---|
| `qa.interact_widget` clicks/presses/releases/hovers/scrolls world-space `UWidgetComponent` by coords or `widget_name`, manages virtual user/capture cleanly, and rejects invalid inputs | `Cortex.QA.InteractWidget.*` (native `UButton::OnClicked`, `press`+`release` capture & off-widget release, `hover` incl. unhandled passive `IsHovered()`, `scroll` on `UScrollBox`, nested widget & custom DrawSize, EndPIE cleanup, negative/param validation) |
| `umg.get_widget` and `umg.get_tree` report `USizeBox` overrides and allowed non-default properties compactly, respecting same-owner `bOverride_*` toggles | `Cortex.UMG.NonDefaultProperties.*` (SizeBox overrides, cleared stale override excluded, zero-valued active override included, TextBlock `WrapTextAt`/`AutoWrapText`, unsupported types/arrays excluded, `names_only` & default omission in `get_tree`) |
| `get_live_widgets` / `snapshot_live_widgets` report `render_scale`, CommonUI `transition_active`/`active_transitions`, support `wait_for_transitions` + MCP timeout, and preserve old v2 snapshot diff compatibility | `Cortex.UMG.LiveWidgets.*` + `MCP/tests/test_routers.py` (`render_scale` with scale+rotation+zero, dynamic CommonUI switcher/stack transition flag + wait + `CONDITION_TIMEOUT` + `PIE_TERMINATED`, old v2 snapshot diff, router timeout unit tests) |
| `blueprint.set_component_defaults` points to `set_class_defaults` (`<Prop>.<Field>`) for native components and owning parent BP for inherited SCS | `Cortex.Blueprint.SetComponentDefaults.*` (native subobject name, native prop name, inherited SCS, unexposed native subobject, fingerprint preflight, unknown fallback) |
| Build, UE suites, Python pytest suite, Clang syntax gate, docs/toolkit sync | `RunTests.ps1`, `uv run pytest`, `clang-syntax-check.py` |
