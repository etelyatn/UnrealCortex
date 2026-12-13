# Issue 333: call watch (record UFunction calls on live objects)

[UnrealCortex#333](https://github.com/etelyatn/UnrealCortex/issues/333): a Blueprint-to-C++ parity check must prove that
a call happens with the same arguments at the same frames, but some calls leave no state a readback can see (the
callee's own tick overwrites the written parameter by the next frame).

## Decisions

### 1. Mechanism: replace `UFunction::Func` with a recording thunk

`UFunction::Invoke` is the single door for `ProcessEvent` and for script-VM calls to native functions; both call
`(*Func)(Context, Stack, Result)` and set `Stack.CurrentNativeFunction`. `qa.start_call_watch` stores each watched
function's original `Func` and installs `FCortexQACallWatcher::RecordingThunk`; `qa.stop_call_watch` restores it.
The thunk finds its function through `Stack.CurrentNativeFunction`, records, then forwards to the original.

- **Where the arguments live.** `Stack.Node == Function` means the callee frame (ProcessEvent): `Stack.Locals` already
  holds the evaluated parameters, so they are read in place and the original runs untouched. Otherwise `Stack` is the
  *calling* script frame and the arguments are still bytecode. The thunk evaluates them exactly once into a parameter
  buffer (`Stack.Step`, bool bitfields through the property), steps over `EX_EndFunctionParms` as `P_FINISH` would,
  and runs the original thunk against a synthetic locals frame as `ProcessEvent` does. Evaluating twice (record, then
  original) would re-run argument expressions with side effects, so the recorded value could differ from the real one.
- **Target.** Callee frame: `Stack.Object`. Calling frame: `Context`. The caller is the calling frame's object and
  function, or for ProcessEvent the innermost live script frame (`FBlueprintContextTracker`) when there is one.
- **Blueprint events.** `ProcessEvent` skips a stub event's entry point and jumps into the ubergraph
  (`UFunction::EventGraphFunction`). The watch clears that field on the watched stub for the window (restored on
  stop) so the call goes through the stub's `Func`.
- **Subclass overrides.** A subclass override is a separate `UFunction`. A class watch also hooks same-named functions
  declared on derived classes (skeleton and superseded reinstanced classes excluded). An object watch resolves the
  function through the object's own class.

### 2. Refusals (all-or-nothing before the first patch)

Output and non-const reference parameters (their write-back goes through the caller's bytecode), interface-owned
functions (`Context` is an interface address), delegate signatures, and `CustomThunk` functions (wildcard parameters
read from the bytecode) are refused with `UNSUPPORTED_OPERATION` naming the function. An unknown class, object or
function is `OBJECT_NOT_FOUND`; shape errors are `INVALID_FIELD`.

### 3. Shape and limits

Start/stop pair like sound recording. `start_call_watch` takes exactly one of `class` / `object`, `functions`,
optional `duration` (0, 600] and `max_events` (1-10000, default 1000; overflow counted in `dropped_count`). It returns
`watching` (each resolved function, `native`) and `limitations`. `stop_call_watch` returns ordered `calls`: `order`,
`function`, `target`, `target_class`, `time_seconds` (real, since start), `frame` (relative to `start_frame`),
`world_time_seconds` (null without a world), `caller`, `args` (`FCortexSerializer::PropertyToJson`, as the readbacks).
One watch at a time. Does not require PIE.

Not visible, and stated in the response: a Blueprint function called from Blueprint script (script-to-script calls
dispatch without `Func`), direct C++-to-C++ calls, calls off the game thread (forwarded, unrecorded), and subclasses
compiled or loaded after the watch started.

## Non-goals

Return values and output parameters, call stacks beyond one caller, conditions on argument values, call counting
without recording.
