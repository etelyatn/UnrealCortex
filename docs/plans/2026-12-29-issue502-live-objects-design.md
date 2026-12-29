# Find and call live objects without run_python (issue 502)

Issue: https://github.com/etelyatn/UnrealCortex/issues/502
Owner: `CortexCore`, `object` domain. No new module; `CortexCore` gains the engine's
`EditorSubsystem` module as a private dependency (editor subsystem selector).

## Commands

### `object.find`

```
object.find {class, world?, name_contains?, outer?, properties?, limit?}
  -> {class, class_path, world, count, total, truncated,
      objects: [{object_path, name, class, label?, properties?, errors?}]}
```

- `class`: short name (`CharacterMovementComponent`, `BP_Door`), `/Script/Module.Class`, or a
  Blueprint asset or generated-class path. Subclasses match. `class_path` shows what a short name
  resolved to.
- `world`: `pie` (default) or `editor`. `pie` without a play session is `PIE_NOT_ACTIVE`. With
  several PIE worlds, the one `GEditor->PlayWorld` names is searched.
- Matches are objects whose `GetWorld()` is that world. CDOs, archetypes and garbage are excluded.
- `name_contains`: case-insensitive substring of the object name or actor label.
- `outer`: object path or selector; only objects inside it match.
- `properties`: up to 20 property paths read on every returned object. A path that does not
  resolve on an object is listed in that object's `errors`.
- `limit`: 1..200 (the MCP router's page ceiling), default 50. `total` counts all matches; rows are sorted by path.

### `object.call`

```
object.call {object_path, function, args?}
  -> {object_path, class, function, outputs: {ReturnValue?, <out param>...}}
```

- The target must belong to the running play session (`PIE_NOT_ACTIVE` / `INVALID_OPERATION`).
- `function` is a `BlueprintCallable` or `BlueprintPure` UFUNCTION; `GetActorLocation` also finds
  `K2_GetActorLocation`. Unknown names are `FUNCTION_NOT_FOUND` and list up to 40 callable ones with the total.
  Other functions are `FUNCTION_NOT_CALLABLE`. BlueprintCallable or BlueprintPure latent and
  custom-thunk functions are
  `UNSUPPORTED_OPERATION`.
- The call frame reports the target, the function and every reference it holds to the garbage
  collector, so code that collects during the call cannot free them.
- A destroyed object is `OBJECT_NOT_FOUND` for every `object` command, also before it is collected.
- `args` maps parameter names to values, in the forms `object.set` accepts. A missing input takes
  its C++ default, read with the Blueprint default parser (math types are stored as `1,2,3`);
  without one the call is refused. Unknown names are refused. Nothing runs unless every argument
  imports.
- Not undoable and no transaction: it acts on the play session. A batch refuses it (a batch can be
  resent after a lost reply and is one undo entry); `run_steps`, which is sent once and has no
  transaction, accepts it.

## Selectors

Every `object_path` of the `object` commands, and `outer`, also accept `player_controller`, `pawn`,
`game_instance`, `game_state` and `subsystem:<Class>`. They resolve in the play session
(`PIE_NOT_ACTIVE` otherwise); engine and editor subsystems need none. An absent root (for example no
possessed pawn) is `OBJECT_NOT_FOUND`; a class that is no subsystem is `INVALID_FIELD`.

## MCP server

- `object.call` is sent once and never replayed: a lost reply is `UNKNOWN_OUTCOME`. An oversized
  result keeps the executed outcome and names the dropped values in `outputs_omitted` (a `run_steps`
  step that is too large gets the chain's usual "already executed" refusal instead).
- `object.find` owns its `limit`: an oversized page is refused, not shortened.

## Value form

`find` and `call` report a single object reference as its plain object path (or `None`), so it can
be passed to the next `object.*` call. Everything else is engine export text, as in `object.get`.
JSON serialization was rejected: it expands instanced components and can return very large replies.

Value import is shared with `object.set`, which gains two fixes: the string being imported is kept
alive while the importer's end pointer is read, and a word given to an integer is refused (the engine
reads it as the name of an entry of any loaded enum).

## Refused alternatives

- A separate `runtime` domain: `object` already owns reflected access to any loaded object.
- Calls in the editor world: they would mutate assets and levels outside the guarded writers.
- Switching `GWorld` for a call: the engine helper tears down the editor scene. Only the PIE
  instance id is set for the duration of a call.

## Excluded

- Calling static library functions on CDOs, and latent functions.
- The UI/world text snapshot of issue 530.
- Cortex Toolkit sync: the toolkit is being retired (issue 528).
