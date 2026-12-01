# Issue 299 design: UMG widget replacement and slot layout continuity

**Request:** [UnrealCortex#299](https://github.com/etelyatn/UnrealCortex/issues/299), feedback from a Widget
Blueprint-to-C++ migration on 0.4.33. Replacing a child widget (`add_widget slot_index: 0` then
`remove_widget`) silently reset the panel slot to engine defaults (`HAlign_Left`/`VAlign_Top`), and a PIE
screenshot was the only evidence. Three requests plus two ergonomics items:

1. A `replace_widget` command that puts the new widget at the old one's index and preserves the slot layout
   (padding, alignment, size rule, z-order and so on), keeping the variable flag when asked.
2. `add_widget` accepts slot properties in the same call (`slot: {"HorizontalAlignment": "Fill", ...}`).
3. `remove_widget` returns the removed widget's slot properties and index so a caller can restore them.
4. `list_animation_bindings` can report every animation in one call instead of requiring `animation_name`.
5. Accept the common aliases `variable_name` (`blueprint.find_variable_references`) and `max_depth`
   (`umg.get_tree`).

## Current behavior (source audit)

| Area | Current source | Gap |
|---|---|---|
| Replace | No command. Callers combine `add_widget` + `remove_widget`; the new slot is created by `UPanelWidget::AddChild`/`InsertChildAt` with class defaults. | Silent layout loss; no in-place primitive. |
| `add_widget` | `CortexUMGWidgetTreeOps::AddWidget` constructs, attaches, registers the variable identity. `slot_index` only selects the child index. | No slot layout input; `set_alignment`/`set_padding` are extra calls. |
| `remove_widget` | Removes and renames the subtree, returns `removed`, `widget_name`, `children_removed`. | The slot (and its index/parent) is not reported. |
| Slot summary | `BuildSlotSummaryJson` reports `type`, canvas anchors/offsets/alignment/z-order/auto-size, and padding for box/overlay slots. | No horizontal/vertical alignment or size rule, so the drift is invisible to `get_tree`/`get_widget`. |
| Generic slot writes | `set_property` / `get_property` already resolve `slot.<Property>` through `CortexUMGUtils::ResolvePropertyPath` and `FCortexSerializer`. | The capability exists but is not reachable from `add_widget`. |
| Bindings read | `ListAnimationBindings` requires `animation_name` and pages one animation's bindings. | One call per animation when checking what an edit can break. |

## Decisions

### `replace_widget` preserves the slot object, not a copy

`UPanelWidget::ReplaceChildAt(Index, NewWidget)` swaps the slot's `Content` and keeps the **existing**
`UPanelSlot`. Every slot property therefore survives by identity (padding, alignment, size rule, canvas
anchors/offsets/z-order, and future engine properties), with no property enumeration in Cortex. This is the
simplest sufficient primitive and avoids drifting copies.

Contract:

- `asset_path`, `widget_name` (existing), `widget_class` required; `name` optional (default: the old name),
  `keep_variable` optional (default: the old widget's flag).
- Leaf replacement only: refusing a widget with children avoids silently deleting a subtree; the error names
  the child count.
- Names: when `name` differs, the old widget is renamed to the transient package and the new widget takes the
  requested name, mirroring `remove_widget`'s name release. Variable identity moves with
  `OnVariableRenamed` (same GUID when the name changes) or is removed/added when `keep_variable` flips.
- Response: `replaced`, `widget_name` (old), `name`, `actual_name`, `class`, `parent`, `slot_index`,
  `children_removed`, `is_variable`, `slot` (summary), `slot_properties` (full editable snapshot).
- Warnings name any animation bindings that still target the old name when `name` changes.
- One `FScopedTransaction`; the old widget, new widget, slot, parent, tree and Blueprint are journaled.

### `add_widget` takes the same slot property map `remove_widget` returns

New optional `slot` object. Its keys are the slot class's editable `UPROPERTY` names
(`Padding`, `HorizontalAlignment`, `VerticalAlignment`, `Size`, `LayoutData`, `ZOrder`, `bAutoSize`, ...),
using the existing `FCortexSerializer::JsonToProperty` vocabulary. Enum strings accept either the declared
name (`HAlign_Fill`) or the unprefixed form the issue used (`Fill`). The whole map is validated against the
parent panel's `GetSlotClass()` on a temporary slot **before** the widget is constructed, so a typo cannot
leave a half-added widget. Unknown keys are refused with the accepted property names.

### `remove_widget` reports the slot before removal

The response adds `parent`, `slot_index`, `slot` (the curated summary, now including
`horizontal_alignment`, `vertical_alignment`, `size`) and `slot_properties` (the full editable snapshot).
`slot_properties` can be passed straight back to `add_widget.slot` or `replace_widget`.

### Bindings all-animations mode

`animation_name` becomes optional. Without it the command returns a compact per-animation index over the
Widget Blueprint's animations: `animation_count`, `animations: [{animation_name, umg_binding_count,
movie_scene_binding_count, track_count, widgets[]}]`, and a `pagination` object over the animations list
(same `offset`/`limit` bounds; no per-animation fingerprint is applicable). The named-animation response is
unchanged. `include_track_content` and `expected_fingerprint` require `animation_name` and are refused
otherwise.

### Aliases

- `umg.get_tree`: `max_depth` is an alias of `depth` (used only when `depth` is absent).
- `blueprint.find_variable_references`: `variable_name` is an alias of `variable`; exactly one must be
  supplied. Both are declared optional.

## Non-goals

- Replacing a panel together with its children (the engine's Designer fill path); refused explicitly.
- Rewriting animation bindings to a new name; the default keeps the name, and an explicit rename returns a
  warning.
- Full binding records in the all-animations mode; the compact index is the breakage check.

## Verification

- `Cortex.UMG.ReplaceWidget.*`: in-place replacement, slot identity/properties, default and explicit names,
  variable identity/flag, panel-with-children refusal, undo/redo.
- `Cortex.UMG.AddWidget.Slot*`: friendly enum aliases, full property application, refused typo/value with no
  widget left behind, `slot` without a parent.
- `Cortex.UMG.RemoveWidget.SlotReport`: index/parent/summary/full snapshot and a round-trip into
  `add_widget.slot`.
- `Cortex.UMG.AnimationBinding.InspectAll`: both fixture animations, pagination, named mode unchanged,
  unsupported detail/guard parameters.
- `Cortex.UMG.GetTree.MaxDepthAlias`, `Cortex.Blueprint.FindVariableReferences.Errors` alias coverage.
