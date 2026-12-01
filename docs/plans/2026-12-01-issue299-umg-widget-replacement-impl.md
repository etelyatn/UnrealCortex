# Issue 299 implementation plan

**Goal:** deliver every item of [UnrealCortex#299](https://github.com/etelyatn/UnrealCortex/issues/299) per
`2026-12-01-issue299-umg-widget-replacement-design.md` (the spec; read it first).

**Execution:** inline TDD on branch `fix/299-umg-widget-replacement`; tests are written and observed RED first,
then the implementation lands, then evidence, docs, version bump, review and PR.

## Global constraints

- UE 5.8, Epic coding standard, game thread only; every mutation gets one `FScopedTransaction`.
- New params/commands are declared in `CortexUMGCommandHandler::ExplainCommand`'s table; the router rejects
  undeclared params.
- Tests drive the public command route (handler/router JSON). New test paths are siblings, never children of an
  existing leaf test. Helpers are unity-build safe.
- Slot layout is preserved by keeping the existing `UPanelSlot` object (`UPanelWidget::ReplaceChildAt`), never
  by copying property values.

## Tasks and tests

| Task | Files | Test |
|---|---|---|
| 1. Slot JSON helpers (editable-property snapshot + validated apply + friendly enum alias) | `CortexUMGWidgetTreeOps.cpp` (file-local) | covered by 2/3 |
| 2. `add_widget.slot` | `CortexUMGWidgetTreeOps.cpp` (`AddWidget`), `CortexUMGCommandHandler.cpp` | `Cortex.UMG.AddWidget.Slot` |
| 3. `remove_widget` slot report | `CortexUMGWidgetTreeOps.cpp` (`RemoveWidget`), `CortexUMGCommandHandler.cpp` | `Cortex.UMG.RemoveWidget.SlotReport` |
| 4. Slot summary alignment/size | `CortexUMGWidgetTreeOps.cpp` (`BuildSlotSummaryJson`) | `Cortex.UMG.GetTreeVariableAndSlot` (existing, extended) |
| 5. `replace_widget` | `CortexUMGWidgetTreeOps.{h,cpp}`, `CortexUMGCommandHandler.cpp` | `Cortex.UMG.ReplaceWidget.*` |
| 6. All-animations bindings read | `CortexUMGWidgetAnimationOps.cpp`, `CortexUMGCommandHandler.cpp`, `MCP/src/cortex_mcp/tools/routers.py` if the page shape needs it | `Cortex.UMG.AnimationBinding.InspectAll` |
| 7. Aliases | `CortexUMGWidgetTreeOps.cpp` (`GetTree`), `CortexBPVariableReferencesOps.cpp`, both command tables | `Cortex.UMG.GetTree.MaxDepthAlias`, `Cortex.Blueprint.FindVariableReferences.Errors` |
| 8. Capability surface | `MCP/tests/fixtures/mcp_tool_signature_snapshot.json`, `capabilities_cache_full.json`, `_fallback_generated.py`, `MCP/tests/conftest.py` | `Cortex.Core.Capabilities.Snapshot`, Python tests |

## Task details

### 1. Slot JSON helpers

- `IsEditableSlotProperty` keeps `CPF_Edit` properties without `Transient`/`DuplicateTransient`/`Deprecated`.
- `SlotPropertiesToJson(UPanelSlot*)` maps property name -> `FCortexSerializer::PropertyToJson`.
- `ApplySlotProperties(UPanelSlot*, JsonObject, OutWarnings, OutError)` resolves each key with
  `FCortexPropertyUtils::ResolvePropertyPath` and writes through `FCortexSerializer::JsonToProperty`; a string
  that is not a declared enum entry is retried with the enum's common entry prefix (`Fill` -> `HAlign_Fill`).
  Unknown keys refuse with the accepted names.
- `BuildSlotSummaryJson` appends `horizontal_alignment`, `vertical_alignment` and `size` when the slot class
  declares them.

### 2. `add_widget.slot`

- Parse `slot` as an object. Without `parent_name` it is refused (root widgets have no slot).
- Validate every key/value against `ParentPanel->GetSlotClass()` on a throwaway slot before the transaction and
  before constructing the widget; apply the same map to the real slot after attachment.
- Response adds `slot` and `slot_properties` for child widgets (null for a root).

### 3. `remove_widget`

- Capture `parent`, `slot_index`, `slot` and `slot_properties` before `WidgetTree->RemoveWidget`.
- Response adds those four fields; a root removal reports an empty parent, null index and null slot.

### 4. `replace_widget`

- Validate: old widget exists; `UWidgetTree::GetChildWidgets` returns nothing (panels and named-slot content);
  class resolves.
- `InitializeLegacyIdentityMap` first. Construct the replacement on a unique temporary name (the old widget
  still holds the inherited one), journal tree/parent/old widget/slot/new widget, then
  `Parent->ReplaceChildAt(Index, NewWidget)` or move `RootWidget`. Clear the old widget's `Slot` pointer,
  rename the old widget into the transient package, rename the new widget to the old widget's exact name.
- Identity map: retain the inherited name's GUID; `keep_variable` only sets `bIsVariable` (the compiler needs a
  map entry for every source widget).
- Renaming is not part of this command; use `rename_widget` afterwards so references are rewritten.
- Response: `replaced`, names, class, parent, slot index, `children_removed` (0), `is_variable`, `slot`,
  `slot_properties`.

### 5. All-animations bindings

- `animation_name` optional. Without it: reject `include_track_content` and `expected_fingerprint`, page the
  animation list with the existing `offset`/`limit` bounds, and emit the compact per-animation index.
- With it: the existing response and fingerprint/offset rules are unchanged.

### 6. Aliases

- `GetTree` reads `max_depth` only when `depth` is absent.
- `FindVariableReferences` accepts `variable` or `variable_name`; both declared optional; neither -> the same
  `INVALID_FIELD` refusal.

## Integration (controller)

1. RED build + run the task tests; GREEN build + run `Cortex.UMG+`, `Cortex.Blueprint+`, `Cortex.Core+`.
2. Update capability fixture/fallback and signature snapshot; regenerate the fallback with
   `uv run python scripts/sync_fallback.py --from-fixture`; run the Python non-e2e suite.
3. Docs (design, impl, verification, system docs), patch version bump to 0.4.40, Clang syntax gate, live MCP
   smoke on an owned copy.
4. Independent review, fixes, PR. `cortex-toolkit` surface sync is part of delivery when the command surface is
   published.
