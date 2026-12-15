# Issue 376: inspect and drive live PIE UMG — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/376 (reported against 0.4.76).

## Problem

Cortex can author a Widget Blueprint but cannot observe or drive the screen a player
actually sees. `umg.get_live_widgets` reads selected classes and named children, but it
requires a `widget_class`, does not report keyboard focus or focusability, has no stable
widget handle, and has no input path. `qa.interact_widget` only drives world-space
`UWidgetComponent` virtual windows. The acceptance questions in the issue — geometry,
focus, occlusion, enabled state, rendered text, and safe typing — are therefore
unanswerable through the public surface.

## Accepted scope

Three new UMG commands, all PIE-only, all on the Game Thread and behind the existing
domain router:

| Command | Mutates | Purpose |
|---|---|---|
| `umg.get_live_tree` | no | Full live screen tree rooted at viewport-managed `UUserWidget`s: geometry, visibility, effective enabled, focusability, focus, text, stable refs. |
| `umg.find_live` | no | Filter the same live population by name, class, text and rendered visibility; returns refs. |
| `umg.act` | PIE input | Hit-tested click/double_click/right_click/type/scroll/focus and a `release_held` escape; refuses before sending when the pointer would not reach the widget. |

Acceptance mapping:

1. Button under a modal overlay: `umg.act` returns `refused: true` with
   `refused_reason: "occluded"` and `refused_by` naming the overlay widget; the button's
   handler does not fire.
2. `umg.get_live_tree` reports the focused widget (`focused: true` and the keyboard focus
   target is that node's Slate widget) and absolute geometry (`geometry.absolute_position`,
   `geometry.absolute_size`, `geometry.viewport_position`).
3. Typing into an `EditableText` then reading the tree shows the new text.
4. A stale or unknown `ref` returns the `WIDGET_REF_STALE` error with a re-query hint and
   never dispatches input to another widget.

## Current state (source evidence)

- `CortexUMG/Private/Operations/CortexUMGLiveWidgetOps.cpp` already owns live instance
  enumeration, `FLiveWidgetGeometryContext`, `BuildGeometryJson` (screen position and
  size, `render_scale`, PIE viewport pixels), `TryGetWidgetText`, visibility naming and
  CommonUI transition detection. These are reused; the new commands extend the same class
  and file family rather than duplicating geometry or text logic.
- `CortexQA::InteractWidget` is world-space only: it requires an actor and a `UWidgetComponent`
  and refuses screen-space widgets. It cannot become the screen-space path without changing
  its contract.
- Slate exposes the needed primitives: `FSlateApplication::FindOrCreateVirtualUser`,
  `SWindow::GetHittestGrid().GetBubblePath`, `RoutePointerMove/Down/Up/DoubleClick`,
  `RouteMouseWheelOrGestureEvent`, `FSlateUser::SetFocus`, `ProcessKeyCharEvent`,
  `EVisibility::IsHitTestVisible`, `SWidget::IsEnabled/SupportsKeyboardFocus/IsHovered`,
  `UGameViewportSubsystem::GetWidgetSlot`, and `FGeometry::GetAbsolutePosition/Size`.
  `LocateWidgetInWindow` is not used (protected in the installed 5.8 tree); the window's
  hit-test grid with an explicit Slate user index is the public route.

## Decisions

1. **Same domain and owner.** New commands live in CortexUMG, next to the live-readback
   commands, because the population, geometry and text builders are already there and the
   issue names `umg.*`. CortexUMG already privately depends on CortexEditor; this feature adds
   only `InputCore`/`ApplicationCore` privately for `FKey` and the Slate virtual user API.
2. **PIE viewport resolution.** Resolve the active PIE world through `FCortexPIEUtils`, then
   the selected local player (`player`, default 0) and its `UGameViewportClient`. Refuse
   `PIE_NOT_ACTIVE` without a play world, `VIEWPORT_NOT_FOUND` when the player index does not
   resolve a game viewport. The Slate window is `FindWidgetWindow(viewportWidget)`; the
   viewport widget is `ViewportClient->GetGameViewportWidget()` with the scene viewport's
   widget as fallback. This mirrors the proven readback/cursor resolution without
   duplicating the cursor module's private header.
3. **Roots and player filter.** Roots are PIE-world `UUserWidget`s managed by
   `UGameViewportSubsystem` (`IsInViewport()`), sorted by their **effective viewport layer**
   then the widget's creation-number/name. Effective layer is the declared slot `ZOrder`, plus 10 for a
   shared-slot widget (the engine's `AddToScreen` rule) and unchanged for a player-screen
   widget, so sorting matches actual stacking even when a shared widget's declared ZOrder is
   lower than a player widget's. Root nodes report both `z_order` (declared slot value) and
   `layer` (effective stacking value). A widget with an owning local player is included only
   for that player index; widgets without an owning player are shared and included for every
   player (the game viewport is shared). Nested user widgets are children of their parent
   node, not extra roots.
4. **Tree shape and direct children.** A node is `{name, class, visibility, enabled, focusable,
   focused, geometry, text?, ref, z_order?, layer?, child_count?, children?, incomplete?}`.
   `children` contains **direct children only**: panel children and a `UUserWidget`'s own tree
   root. (`UWidgetTree::GetChildWidgets` is a descendant walk; using it duplicated every nested
   widget under each ancestor and re-expanded it per level.) A UserWidget's named-slot bindings
   are re-parented into their `UNamedSlot` at runtime, so they appear under the slot container;
   enumerating the bindings as an extra child would emit the content twice and record the
   UserWidget as its parent, skipping the real ancestor chain for hidden/disabled refusals.
   `enabled` is effective: a disabled ancestor disables the subtree, so the value is inherited
   down the walk, not read from the widget's own Slate attribute. `visibility` is the widget's
   declared visibility; effective rendering is inherited and used for pruning and `visible_only`.
   `focusable` uses the built Slate widget (`SupportsKeyboardFocus`), and the node is named
   `enabled` (not `is_enabled`) to distinguish it from `get_live_widgets`' UMG-property `is_enabled`.
   `focused` attributes focus with the same path rule used for `handler`: for each Slate user
   (virtual users included), walk its focus path and map the deepest Slate widget that belongs
   to a live UWidget; that UWidget is the focused node. This reports `UEditableTextBox`
   correctly even though it forwards focus to its inner `SEditableText`, and it does not mark
   every ancestor on the focus path. Build state is the existing `geometry.slate_built`; it is
   not duplicated at node level. `z_order` and `layer` are emitted on root nodes only (from
   `UGameViewportSubsystem::GetWidgetSlot`), because each viewport root has its own stacking
   values and a single envelope value cannot represent a multi-root screen. `child_count` is
   emitted only when non-zero and `children` only when non-empty, matching the bounded
   `umg.get_tree` contract. `incomplete: true` marks a node cut by `depth` or `max_nodes`.
5. **Tree bounds and complete-tree output.** Optional `depth` (root 0, integer 0-64) and
   `max_nodes` (integer 1-5000) bound the traversal; omitted `max_nodes` uses the 5000-node
   editor-safety cap, and a cut is always reported through `tree_complete`/`reasons`/`incomplete`.
   The response is `{player, viewport_width, viewport_height, root_count, returned_roots,
   total_widgets, returned_widgets, tree_complete, reasons, roots}` (or `{roots: []}` when no
   viewport roots). `root_count` is every viewport root, including one pruned by visibility;
   `returned_roots` and `total_widgets` describe only what the tree emitted. `tree_complete` is false exactly when a bound cut the tree, with one reason
   per cut kind. `include_hidden` (default false) skips nodes whose effective visibility is
   `Collapsed` or `Hidden` (an ancestor hides the subtree) and their subtrees. The 40k MCP
   response budget holds roughly 90 full nodes, so a real screen cannot be returned inline:
   optional `out_path` writes the same payload (roots included, up to the 5000-node cap) to a
   JSON file atomically and the response becomes the same envelope without `roots`, plus
   `out_path`/`bytes`. `depth` still applies; `max_nodes` is forced to the safety cap
   so the file is complete.
6. **Refs.** Refs are opaque, short, process-local strings (`uw-<counter>`) held by a
   registry that maps ref -> `TWeakObjectPtr<UWidget>` and the inverse weak map, so repeated
   trees reuse one ref per widget. The counter is monotonic for the process lifetime and is
   never reset by a PIE transition, so a ref from an earlier session can never address a new
   widget even after the registry clears. Unknown, garbage-collected, or cross-PIE refs return
   `WIDGET_REF_STALE` with the re-query hint. The registry is cleared at `EndPIE` and on
   module shutdown, and is re-based (cleared, counter untouched) if the PIE world changes
   between calls. Refs never identify a widget by name, so a stale ref cannot silently
   retarget a same-named widget.
7. **Act route.** Resolve the ref to a live `UWidget`, require its cached Slate widget and
   geometry, compute its center in screen space, and walk the collected parent map to the root.
   Refuse before input when:
   - the widget or an ancestor is `Collapsed`/`Hidden` (`hidden`, `refused_by` = the nearest
     hidden ancestor), or the widget or an ancestor is disabled (`disabled`, `refused_by` = the
     nearest disabled ancestor). Slate truncates its hit path at the first disabled widget, so
     checking the widget alone would misreport a child of a disabled container as occluded;
   - the widget is not built (`not_built`), not hit-test visible for another reason
     (`not_hit_test_visible`), zero/degenerate size (`zero_size`), the center is outside the PIE
     viewport pixels (`offscreen`), or the viewport widget is not on the hit path
     (`not_in_viewport`);
   - the hit path does not contain the target's Slate widget; `refused_reason` is `occluded`
     and `refused_by` carries the deepest `UWidget` on the path (name, class, slate type),
     falling back to the deepest Slate type when no UMG widget is on the path.
   This chain gates `focus` and `type` as well, because they focus and route keyboard input
   through the same visible window path. Pointer events are dispatched along the hit path
   truncated at the target (rebuilt from `FWidgetAndPointer` so Slate's virtual pointer
   positions stay valid): the chosen widget is the consumer and the event bubbles to its
   ancestors, instead of a deeper child under the same point silently consuming it.
   `dry_run` performs the same resolution, refusal checks, hit test and type/focusability
   validation and returns the same reachable/refused payload without sending anything.
8. **Dedicated virtual user.** Act uses one exclusively-owned `FSlateVirtualUserHandle`
   (`FindOrCreateVirtualUser`, adopted only when the handle is unique) so it does not steal
   the real mouse/keyboard user, focus or capture. The pointer index is
   `FSlateApplicationBase::CursorPointerIndex`; events carry the device from the same
   `IPlatformInputDeviceMapper::Get().GetPrimaryInputDeviceForUser` /
   `GetDefaultInputDevice` resolution the QA virtual pointer uses.
   Hover is established with `RoutePointerMoveEvent(..., synthetic)` before the press so
   `SButton::OnMouseButtonUp` sees `IsHovered()` (the same ordering the QA virtual window
   path uses). Press and release are **not** dispatched in the same frame: the release is
   scheduled on the next core-ticker tick (minimum 1 ms), because capture-timing widgets such
   as `STableRow` run their selection only from an up while they still hold the capture (the
   same lesson `CortexEditorInputOps.cpp` documents). `click` is move + down now + deferred up
   and completes after the up, still within one command call; the command is a deferred
   response for pointer actions and refuses inside `core.batch_query` like
   `editor.inject_mouse`. `right_click` is the same with the right button. `double_click` is
   move + down + up + one double-click delivery + up: the second press is delivered to the
   target's **current** Slate widget's `OnMouseButtonDoubleClick` and its reply is processed
   (capture/focus), instead of routing the second press along the stored path; a rebuilt path
   must never redirect the second press, and falling back to a route after an unhandled direct
   call would invoke a side-effecting handler twice. An extra plain down is not sent.
   `scroll` is move + wheel (`amount`, finite non-zero, default 1.0) and answers synchronously.
   Any button pressed by the subsystem is tracked; `release_held` releases every tracked button
   against the captor path (or the last hit path), cancels a pending deferred release, and
   clears the tracking; with `dry_run` it releases nothing and reports `held_count`. `EndPIE`
   clears the tracking without dispatching to a teardown world. Overlapping pointer acts are
   refused with `INVALID_OPERATION` while a press awaits its release; the pending release and
   captured path are shared state, so a second act would corrupt the first caller's completion.
   `handled` is Slate's aggregate reply after both halves.
9. **Focus and typing.** `focus` requires the target Slate widget to support keyboard focus
   (`not_focusable` otherwise), then calls `FSlateUser::SetFocus(target)` and verifies the
   user's focus path resolves back to the target (`focus_failed` otherwise; a silent
   `SetFocus` failure must never leave a later `type` sending characters into the previously
   focused widget). `type` requires `text` (non-empty), the same focusability and the same
   post-focus verification; it sends one `FCharacterEvent` per UTF-16 code unit with the
   virtual user's index, then reports `text_applied`/`text_total`. Zero applied characters
   returns `refused_reason: "text_not_consumed"` with the applied count; a partial send stops
   at the first unhandled character, stays a success (`refused: false`), and reports
   `handled: false` with the counts. A non-text target is refused (`not_text_entry`) before
   focus/input instead of typing into the void; `UEditableText` and `UEditableTextBox` are
   the accepted text-entry widgets.
10. **Response shape.** `umg.act` returns
    `{action, dry_run, ref, target: {name, class, slate_type}, refused, refused_reason?,
    refused_detail?, refused_by?, handled?, handler?, hit_path?,
    text_applied?, text_total?, released?, held_count?, interrupted?}`. `handler` is the deepest UWidget on the hit path with its class and Slate
    type; it is the dispatch target, not a claim about which internal handler consumed the
    event. `hit_path` is omitted by default; `include_hit_path: true` returns the complete
    Slate path (window root to leaf) whenever the hit test ran. A dry run performs the same
    resolution and hit test and returns
    `{dry_run: true, refused, target, refused_reason?, refused_by?}`; `handled` is absent and
    nothing is sent. No response echoes `amount` or `text` unnecessarily.
11. **`umg.act` parameters.** Required `ref` (except `release_held`, where it is optional and
    ignored) and `action` (one of `click`, `double_click`, `right_click`, `type`, `scroll`,
    `focus`, `release_held`). Optional `player` (default 0) selects the PIE viewport exactly
    as in the read commands. Optional `include_hit_path` (boolean, default **false**, ignored
    for `release_held`) includes the diagnostic `hit_path`; a non-boolean is `INVALID_FIELD`.
    `text` is required and non-empty for `type` and forbidden for
    every other action. `amount` (finite non-zero, default 1.0) is the wheel delta for
    `scroll` and forbidden otherwise. `dry_run` is a boolean defaulting to **false**, because
    the command's purpose is to act; a preview is always explicit. `release_held` ignores
    `ref`/`player` and reports `released` (the tracked button count); no public action leaves a
    button held, so it normally reports 0 and exists for aborted sequences and symmetry with
    the EndPIE cleanup.
12. **Response budget.** `umg.get_live_tree` and `umg.find_live` join the MCP
    complete-or-refuse policy set, each with its own narrowing hint: tree → lower
    `depth`/`max_nodes` or `include_hidden=false`; find → `name`/`class`/`text`,
    `visible_only=true`, or lower `limit`. An oversized response is `RESPONSE_TOO_LARGE`
    rather than a silently shortened tree or match list.
13. **`find_live` contract.** Optional `player` (default 0, same viewport/filter semantics
    as the tree), `name` (case-insensitive exact UObject name), `class` (resolved class or
    subclass, same accepted forms as `widget_class`), `text` (case-insensitive substring of
    the rendered text), `visible_only` (default false; true keeps only `EVisibility::IsVisible()`
    widgets — `Visible`, `HitTestInvisible`, and `SelfHitTestInvisible` — and excludes
    `Collapsed`/`Hidden`), and `limit` (1..200, default 100; 200 matches the MCP router's
    existing `_MAX_LIMIT`, so a native-valid value is never refused in Python). Matches are
    emitted in tree order (roots by z-order/creation, then depth-first) with
    `{ref, name, class, path, visibility, enabled, focused, geometry}`, where `path` is the
    root-to-node array of UObject names including the root. The response is
    `{count, total, truncated, matches}` with `count` = returned matches (the existing
    `get_live_widgets` `count` meaning) and `total` = matches before `limit`. A class filter
    that resolves to nothing is `INVALID_FIELD`, never an empty success.
14. **Refusal reasons.** Pointer and keyboard actions share the pre-input refusals:
    `hidden`, `not_built`, `not_hit_test_visible`, `disabled`, `zero_size`, `offscreen`,
    `not_in_viewport`, `occluded`. `focus` and `type` add `not_focusable` / `focus_failed` /
    `not_text_entry` / `text_not_consumed`. `hidden` and `disabled` carry `refused_by` with the
    nearest blocking ancestor; `occluded` carries the deepest UWidget on the hit path (or the
    deepest Slate type when no UMG widget is on the path). The opt-in `hit_path` is the complete
    Slate path (window root to leaf) and is not truncated, so the consumer/blocker is never
    silently dropped; `refused_by`/`handler` carry it even when the path is omitted.
15. **Error codes.** `PIE_NOT_ACTIVE` and `VIEWPORT_NOT_FOUND` for the PIE gate, a new
    `WIDGET_REF_STALE` for expired/unknown refs, and `INVALID_FIELD` for malformed params
    (unknown action, missing text/amount, bad bounds, a class filter that does not resolve).
    `INVALID_OPERATION` covers a pointer act inside `core.batch_query` and a second overlapping
    pointer act. Refusals caused by the live screen are successes with `refused: true`, not
    errors, so a refusal can carry the blocker identity.

## Limitations

- Popup contents (combo boxes, menu anchors, tooltips) live in separate Slate windows, not the
  PIE window's viewport tree or hit grid; `get_live_tree`/`find_live`/`act` cannot see or drive
  them. This is a limitation of the "live screen" surface, not of ref addressing.
- Roots at the same effective layer are ordered by creation number then name. Slate stacking
  among equal `ZOrder` slots follows insertion order, which the viewport subsystem does not
  expose; the tree order is deterministic but is not a paint-order guarantee for ties.
- `text_applied` is Slate's routed-handled character count. A custom ancestor key handler can
  consume a character without inserting it; the authoritative check is the `text` field in a
  subsequent `umg.get_live_tree`/`find_live` read.
- `geometry.viewport_position` is relative to the selected `player`'s scene viewport (the same
  viewport `act` hit-tests). `umg.get_live_widgets` remains on the world/primary viewport.
- Cross-PIE stale refs are not reachable through `umg.act`: outside PIE the command returns
  `PIE_NOT_ACTIVE` before ref resolution. Refs are still cleared at `EndPIE`, and an in-session
  removed/GC'd widget returns `WIDGET_REF_STALE` (covered by the stale-ref test).

## Alternatives considered

- **Extend `qa.interact_widget`** to screen-space UMG: rejected. Its actor/component
  contract and world-space hit grid are load-bearing; adding a second targeting mode would
  make one command mean two unrelated coordinate spaces, and QA cannot own live UMG reads.
- **Real mouse/keyboard user** (`GetUserIndexForMouse`/`ForKeyboard`): rejected for act.
  It would move focus, hover and capture away from the developer's editor session and is
  the failure class issue #305 already had to fix for injection.
- **New ops file with duplicated geometry/text builders**: rejected; the existing builders
  are the verified readback contract (render scale, viewport pixels, bound text) and a second
  copy would drift.
- **Name-based addressing instead of refs**: rejected by acceptance criterion 4; names are
  not unique across nested user-widget trees and can be recreated.

## Non-goals

- No packaged-game/standalone support; the commands require an Editor PIE session.
- No world-space `UWidgetComponent` interaction in UMG; `qa.interact_widget` stays the owner.
- No coordinate-targeted click (`umg.act` targets a ref, not an arbitrary screen point).
- No press/hold API beyond the `release_held` escape; `click` is complete in one call.
- No CommonUI navigation simulation, multi-touch, gamepad, or drag/drop.
- No new snapshot/diff surface; `get_live_widgets`/`snapshot_live_widgets` stay unchanged.
- No pagination cursors; tree/find use native bounds and the response-budget refusal.

## Risks

- Slate hover/down/up ordering for synthetic events: mitigated by following the existing
  QA virtual-pointer ordering (move before press) and the editor's deferred-release rule
  (release on the next tick), and asserting a real `UButton` click plus a deferred-release
  capture sequence in automation.
- `UEditableTextBox` forwards focus inward: mitigated by attributing focus through the
  deepest-UWidget-on-focus-path rule, not terminal-pointer equality.
- Headless PIE with zero viewport size: the live hit test needs a laid-out viewport, and
  `Cortex.UMG.LiveWidgets.RenderScaleAndOldDiff` already fails under `-NullRHI` in the
  current tree (render scale is 1.0). `cli/Testing/RunTests.ps1` therefore treats `Cortex.UMG`
  like `Cortex.Editor`/`Cortex.QA`/`Cortex.Replay` and runs it with `UnrealEditor.exe` (no
  `-NullRHI`); the new tests additionally `AddInfo`-skip their geometry assertions when the
  PIE scene viewport has no size, so a direct headless invocation stays green.
- Focus across users: `focused` scans every user's focus path because act uses a virtual
  user; `GetKeyboardFocusedWidget` alone would miss the act user.
- Editor chrome covering the PIE window: act routes inside the PIE window's own hit-test
  grid (the same deliberate route as `editor.inject_mouse target=pie_window`) and therefore
  does not depend on the OS window being frontmost; it does not bypass in-game occlusion.
