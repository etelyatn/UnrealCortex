# Issue 354: overridable functions with a return value need a function graph override — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/354 (enhancement, priority: medium; UE 5.8).

## Problem

A parent class or implemented interface can declare an overridable function with a return value
(for example `BlueprintImplementableEvent AActor* ReceiveGetSomething(AActor* Input)`). Such a
function must be implemented as a function graph, not as an event node. Cortex had no route for
that:

- `graph.add_node` with `K2Node_Event` is only valid for overridable events without a return value.
- `blueprint.add_function` creates a user-defined function graph with the requested name, but it
  binds the entry/result terminators to no signature. When the name matches an inherited
  overridable function, the result is a shadowing function graph with no parameters, no result
  node, and no link to the parent declaration. The command succeeds, so the mistake only shows on
  readback.

The engine exposes the correct primitive: `UBlueprintEditorLibrary::AddFunctionOverride` resolves the
declaration with `FBlueprintEditorUtils::GetOverrideFunctionClass`, then calls
`FBlueprintEditorUtils::AddFunctionGraph<UClass>(Blueprint, Graph, /*bIsUserCreated=*/false,
SignatureClass)`. Passing the declaring class as `SignatureFromObject` makes the K2 schema create
entry/result terminators from the parent `UFunction` (and a call-parent node where the parent is
callable). Cortex must expose this route and stop `add_function` from shadowing an inherited
function.

## Decisions

1. **New command `blueprint.add_function_override`** with `asset_path` and `name`. It is a separate
   command rather than an `override:true` flag on `add_function`: its inputs/outputs are owned by
   the parent signature, so allowing `inputs`/`outputs` on the same command would create an
   ambiguous contract. The command does not run a full compile or save; like `add_function`, it
   only triggers the engine's skeleton-only update through `AddFunctionGraph`, and the caller owns
   the full compile/save lifecycle.
2. **Declaration resolution and refusal.** Run
   `FBlueprintEditorUtils::ConformImplementedInterfaces` first, as the engine primitive and the
   editor's Implement Function path do: conformance is what attaches Blueprint-interface function
   graphs to `ImplementedInterfaces[].Graphs`. Then resolve the declaration with
   `FBlueprintEditorUtils::GetOverrideFunctionClass` (implemented interfaces first, then the parent
   class chain). Require `UEdGraphSchema_K2::CanKismetOverrideFunction`,
   `UBlueprint->AllowFunctionOverride`, and a declaring class that is not the Blueprint's own
   skeleton class. Refuse `BPTYPE_MacroLibrary` (`CreateFunctionGraphTerminators` asserts on it).
   Refuse `INVALID_OPERATION` when the resolved function's name differs from the requested name (a
   redirect); the caller must use the current declaration name. Otherwise refuse
   `INVALID_OPERATION` and name the function. The same resolution works for parent-class and
   interface functions because the engine's K2 terminator creation handles both.
3. **No silent duplicate or shadow outcome.** After conformance, conflict checks run **before**
   declaration resolution: once an override exists, the Blueprint's own skeleton class declares the
   function too, so resolving by name would return the Blueprint's function instead of the parent
   declaration. Refuse with `FUNCTION_EXISTS` when any graph in the Blueprint already uses the
   name:
   - a proper override graph (entry `FunctionReference` names the declaring class and function) is
     reported as already overridden;
   - an event-node override of the same function is reported separately; event and function-graph
     forms are mutually exclusive in the engine;
   - a same-named non-override graph (the shadow the bug produced) is reported with the
     `blueprint.remove_graph` route.
   Error details carry `function`, `existing_graph`, `override` (boolean), and `suggested_command`
   where a removal is required.
4. **`blueprint.add_function` refuses an overridable inherited name** with `FUNCTION_EXISTS` and
   error details naming the declaring class and `blueprint.add_function_override`. This check runs
   after the existing local-function duplicate check and before any transaction or graph creation.
   It resolves the declaration from the implemented interfaces and the parent class chain, **not**
   through `GetOverrideFunctionClass`: that helper checks the Blueprint's own skeleton class first,
   and a compiled event override puts its generated function there, so the parent declaration would
   be missed and a shadow graph created next to the event. It requires
   `CanKismetOverrideFunction`; `AllowFunctionOverride` gates only `add_function_override`, because
   a restrictive AnimBlueprint must still not get a shadow graph. Names that are not overridable
   are unaffected.
5. **Response readback.** The override command reports `added`, `name`, `graph_name`, `override`
   (boolean), `parent_class` (full class path of the declaration), `parent_function`,
   `is_interface`, `entry_pins`, and `result_pins`. Pins are read from `EntryNode->Pins` and
   `ResultNode->Pins`; override terminators have no `UserDefinedPins`. Exec, self and hidden pins
   (for example a static function's `__WorldContext`) are excluded. Each entry carries `name`,
   `type` (`FriendlyTypeName`), and the semantic direction: `input` for entry parameters and
   `output` for result parameters. The request carries no pins to echo.
6. **One transaction, engine parity, explicit cleanup.** Call `Blueprint->Modify()` before creating
   the graph and `NewGraph->Modify()` afterwards, as the engine's own `AddFunctionOverride` does.
   `AddFunctionGraph` appends the graph and runs a skeleton-only compile via
   `MarkBlueprintAsStructurallyModified`; a full compile and save remain caller-owned.
   `FScopedTransaction::Cancel()` does not restore object state, so on a failed readback the command
   must explicitly remove the graph, mark the Blueprint structurally modified again so the skeleton
   drops the function, and then cancel the transaction before returning `VERIFICATION_FAILED`.
   Readback requires the entry's `FunctionReference` to name the resolved function and declaring
   class; a declaration with output parameters also requires a function result node.

## Error contract

| Case | Code | Notes |
|---|---|---|
| Missing `asset_path`/`name` | `INVALID_FIELD` | Same shape as `add_function` |
| Unwritable asset path / asset not found | `INVALID_FIELD` / `BLUEPRINT_NOT_FOUND` | Reuses `ValidateWritableBlueprintAssetPath` + `LoadBlueprint` |
| Macro-library Blueprint | `INVALID_OPERATION` | `CreateFunctionGraphTerminators` asserts on macro libraries |
| Resolved name differs from the request (redirect) | `INVALID_OPERATION` | Message names the current declaration |
| Not an overridable declaration | `INVALID_OPERATION` | Includes the function name; message says parent class or implemented interface |
| Already overridden as a function graph | `FUNCTION_EXISTS` | Details: `function`, `existing_graph`, `override:true` |
| Already overridden as an event node | `FUNCTION_EXISTS` | Details: `function`, `existing_graph`, `form:"event"`, `override:true` |
| Same-named non-override graph | `FUNCTION_EXISTS` | Details: `function`, `existing_graph`, `override:false`, `suggested_command:"blueprint.remove_graph"` |
| `add_function` on an overridable inherited name | `FUNCTION_EXISTS` | Details: `function`, `declaring_class`, `suggested_command:"blueprint.add_function_override"` |
| Created terminator readback mismatched | `VERIFICATION_FAILED` | Graph removed, Blueprint re-marked structurally modified, transaction cancelled |

## Non-goals

- No `owner_class` disambiguation. The engine resolves interface-first, then the parent chain; a
  name collision across two implemented interfaces is not disambiguated by this command.
- No automatic removal or conversion of a pre-existing shadow graph; the caller removes it with
  `blueprint.remove_graph` after reading the error.
- No change to `get_info`/migration pin serialization. Those paths report `UserDefinedPins`, so an
  override function still appears parameterless there; override signatures are reported by
  `add_function_override` and `graph.get_subgraph`. The system doc records this limitation.
- No event-node route for returning functions; the existing `graph.add_node` event route is
  unchanged.
- No compile/save flags; full compile and save stay explicit commands.
- No fix for the same latent macro-library assertion in `add_function`; issue 354's `add_function`
  change is limited to the inherited overridable name refusal.

## Tests

Two automation tests under `Cortex.Blueprint`, using a test-only native parent with
`AActor* ReceiveGetSomething(AActor*)`, a non-overridable `PlainCallable`, and a void overridable
`ReceiveNotify`, plus the existing native Blueprint interface.

`Cortex.Blueprint.AddFunctionOverride` (positive route and the reported bug):

1. `add_function` with an overridable inherited name is refused (`FUNCTION_EXISTS`), reports
   `declaring_class`/`suggested_command`, and creates no graph.
2. `add_function_override` succeeds and reports the declaring class, function name, entry pin
   `Input` (Actor), and result pin `ReturnValue` (Actor) read from the created nodes; the entry
   references the declaring class and a function result node exists.
3. The Blueprint compiles and the generated function carries the parent return property.
4. A normal user function with a unique name still succeeds through `add_function`.

`Cortex.Blueprint.AddFunctionOverrideGuards` (refusals):

5. A second `add_function_override` is refused (`FUNCTION_EXISTS`).
6. A non-overridable name and an unknown name are refused (`INVALID_OPERATION`).
7. A pre-existing shadow graph is refused and reported as `override:false` with the
   `blueprint.remove_graph` route.
8. An existing event-node override is refused (`FUNCTION_EXISTS`, event form).
9. An implemented interface's returning function is refused by `add_function` (inherited guard)
   and its existing interface graph is refused by `add_function_override`; conformance does not
   create a second graph.

## Risks

- `GetOverrideFunctionClass` requires a skeleton class; a Blueprint without one is refused rather
  than compiled implicitly.
- `ConformImplementedInterfaces` runs before the transaction and can repair interface graphs before
  the command refuses. This mirrors the engine primitive and the editor; it is not rolled back.
- Interface functions that require a function graph are auto-created by `ImplementNewInterface` or
  conformance; the duplicate check reports that graph instead of creating a second one.
- `FriendlyTypeName` has no dedicated class/enum formatting; class pins report the class name and
  enum pins their raw category. The acceptance fixture uses `AActor*`.
- The engine's `AddFunctionGraph` is a UE5 editor API; the plugin floor is UE 5.6 and this was
  exercised on UE 5.8 only.
