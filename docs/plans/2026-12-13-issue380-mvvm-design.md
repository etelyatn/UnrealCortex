# Issue 380: MVVM authoring for Widget Blueprints

[UnrealCortex#380](https://github.com/etelyatn/UnrealCortex/issues/380): Cortex authors Widget Blueprints in the
event-driven style only. The engine's ModelViewViewModel (MVVM) plugin is the supported data-driven alternative and had no
Cortex surface.

## Decisions

### 1. A new editor module, `CortexMVVM`, domain `mvvm`

Own module (leaf, depends on CortexCore only; never on CortexUMG/CortexBlueprint) because it links the optional
`ModelViewViewModel{,Blueprint,Editor}` modules. `UnrealCortex.uplugin` lists the `ModelViewViewModel` plugin as enabled so the
module loads. Registered like the other domains (`FCortexMVVMModule` -> `RegisterDomain("mvvm")`); the Python router
`mvvm_cmd` follows from `CORE_DOMAINS`.

### 2. Author through the engine's own editor model, never by hand-built graphs

Every mutation goes through `UMVVMEditorSubsystem` (`RequestView`, `AddViewModel`, `AddBinding`, `SetSourcePathForBinding`,
`SetDestinationPathForBinding`, `SetBindingTypeForBinding`, `SetSourceToDestinationConversionFunction`,
`SetPathForConversionFunctionArgument`, `AddEvent`/`SetEventPath`/`SetEventDestinationPath`, `AddCondition`/`SetCondition*`),
the code the MVVM panel runs. Paths are built with `FMVVMBlueprintPropertyPath` (`SetViewModelId` / `SetWidgetName` +
`SetPropertyPath`). A binding with a conversion function stores its *source* in the conversion's first compatible
argument pin, not in `SourcePath` (the engine clears `SourcePath`); `EffectiveSourcePath` and the dedupe check read it from there.

### 3. Commands

| Command | Engine mapping |
|---|---|
| `create_viewmodel {asset_path, parent?, save?}` | `FKismetEditorUtilities::CreateBlueprint` with parent `UMVVMViewModelBase` (a viewmodel is a plain Blueprint of that class) |
| `add_property {viewmodel, name, type, notify=true, save?}` | `AddMemberVariable` + the `FieldNotify` variable metadata the details panel writes; verified against the compiled class's field-notification descriptor |
| `attach {widget_blueprint, viewmodel, name?, creation_type?, ...}` | `RequestView` + `AddViewModel` (+ `RenameViewModel`, creation type) |
| `bind_property {widget_blueprint, widget, widget_property, viewmodel, vm_property, conversion?, mode?}` | `AddBinding` + paths; destination may be a property or a one-argument function (`BP_SetListItems` for list views) |
| `bind_event {widget_blueprint, widget, event, viewmodel, handler}` | `AddEvent` + `SetEventPath` / `SetEventDestinationPath` |
| `add_list_extension {widget_blueprint, list_widget, entry_widget, entry_viewmodel?}` | sets `EntryWidgetClass`, adds `IUserObjectListEntry` to the entry widget when missing, creates `UMVVMBlueprintViewExtension_ListViewBase` and writes its `EntryViewModelId` (private, by reflection) |
| `add_condition {widget_blueprint, viewmodel, vm_property, op, value, max_value?, widget, widget_property}` | `AddCondition` + `SetCondition*`; the engine condition compares a viewmodel number/bool with a constant and drives a destination field, so the issue's `binding`/`source` parameters became `viewmodel`/`vm_property` + `widget`/`widget_property` |
| `repair {widget_blueprint}` | recreates wrapper graphs of healthy bindings/events/conditions, reports orphans, compiles |
| `list_bindings {widget_blueprint, compile?}` | viewmodels, bindings, events, conditions, list extensions with state and compile state |

### 4. Safety contract

- **Refuse before writing.** Every refusal is decided before `AddBinding`/`AddEvent`/`AddCondition`: unknown viewmodel or
  widget (`VIEWMODEL_NOT_FOUND`, `WIDGET_NOT_FOUND`), missing field (`PROPERTY_NOT_FOUND`), a field that is not a valid
  source/destination (`INVALID_BINDING`), a type mismatch without a conversion (`CONVERSION_REQUIRED`, listing candidate
  `Class:Function` names), a conversion that does not fit (`INVALID_CONVERSION`), a duplicate (`BINDING_EXISTS`). A widget
  Blueprint is never accepted as a viewmodel.
- **Compile state is part of the answer.** Mutators compile by default (`compile=false` opts out, `save=true` implies compile) and
  return `compile` {status, compiled, error_count, warning_count, messages}; `compile=false` reports `compiled:false` and
  says the bindings are inactive. `list_bindings` reports `blueprint_status`, `compiled`, and `messages_current` (false while the
  blueprint is dirty).
- **Orphans are reported, not removed.** `PathOrphanReason` names a missing widget, detached viewmodel or missing field
  (including conversion functions); `repair` leaves orphaned entries untouched (regenerating a wrapper from a dead path is what
  corrupts the blueprint) and the compile then reports the engine's own error for each.
- **Validated up front.** Viewmodel names must be identifiers that no widget, variable or function already uses (the engine's
  rename accepts collisions that then break the compile); `create_instance` of an abstract class and an empty global
  identifier are refused; a conversion is only accepted on `one_time`/`one_way` bindings (the engine clears the destination of a
  reverse conversion and rejects conversions on two-way bindings); a continuous mode needs a Field Notify source
  (`one_time` is the escape hatch); list entries must be attached `manual` (the list sets each entry's viewmodel at runtime)
  and non-abstract; condition bindings must be enabled in the project settings; a duplicate binding, event or condition is
  `BINDING_EXISTS`. Post-mutation failures cancel the transaction.
- Compiles pass `SkipSave`, so the project's Save on Compile setting never writes behind a `saved:false` answer.
- A viewmodel member added since the viewmodel Blueprint last compiled is compiled on demand before it is looked up.

### 5. Not in scope

Instanced (Blueprint-defined) viewmodels, resolvers, execution-mode overrides, pin splitting, removing bindings. These are
engine features reachable later through the same subsystem.
