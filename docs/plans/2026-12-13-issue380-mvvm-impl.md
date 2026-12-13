# Issue 380 implementation plan

1. `Source/CortexMVVM` module (Build.cs, module, handler, error codes). `UnrealCortex.uplugin`: module entry and the
   `ModelViewViewModel` plugin dependency.
2. `Operations/CortexMVVMCommon` (params, guarded asset loads, viewmodel/widget field resolution, paths, compile+save),
   `CortexMVVMViewModelOps` (create_viewmodel, add_property), `CortexMVVMBindingOps` (attach, bind_property, bind_event,
   add_list_extension, add_condition), `CortexMVVMReadOps` (list_bindings, repair, describe helpers).
3. `Tests/` (`Cortex.MVVM.*`, 8 tests): surface; viewmodel authoring (field-notify registered, refusals); runtime update of a
   bound TextBlock when the property changes (the acceptance behaviour); conversion refusal/acceptance; event and condition;
   orphan + repair; compile state; list extension with the items binding.
4. Python: `mvvm` in `CORE_DOMAINS` + router hint, fallback regenerated from the editor capabilities cache, `test_mvvm_domain.py`.
5. Toolkit: `resources/mcp-tool-reference.md`, `skills/cortex-umg`, surface fixture re-pin; patch bumps.

## Constraints

- Test helpers use the `MVVMTest` / `MVVMBind*` prefixes (unity builds merge anonymous namespaces).
- Test fixtures create `/Game/Temp/CortexMVVMTest/...` assets in memory only (`save=false`); a widget removed in a test goes
  through `WidgetTree::RemoveWidget` + `OnVariableRemoved` like the designer, otherwise the UMG compiler ensures.
- A widget instance in the editor world runs `NativeOnInitialized` only when the Blueprint allows it without a player context
  (`bCanCallInitializedWithoutPlayerContext`), and `NativeConstruct` is protected: the runtime test runs the class-extension
  construct hook, which constructs the view.
