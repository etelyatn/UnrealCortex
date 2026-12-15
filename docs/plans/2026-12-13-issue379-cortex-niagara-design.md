# Issue 379: Cortex Niagara — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/379 (reported against 0.4.90).

## Problem and acceptance

Niagara is entirely absent from Cortex: an agent can spawn an actor and set a property but cannot
inspect an effect, add an emitter, wire a module, drive a user parameter, or read compile
diagnostics. Acceptance:

1. `get_system` on an existing effect lists its emitters and their modules with values.
2. Create a system from a template, set one user parameter, compile, and spawn it with a visible result.
3. Compile errors come back with the module and input that caused them.
4. `set_component_var` changes a running instance without recompiling.

## Accepted scope

New editor domain module `CortexNiagara` (namespace `niagara`, display `Cortex Niagara`, version
`1.0.0`), twelve commands. The proposal lists eleven; acceptance 2 needs a system **user parameter**
write, so `set_user_parameter` is added.

| Command | Mutates | Purpose |
|---|---|---|
| `list_systems` | no | Asset Registry inventory of `UNiagaraSystem` assets. |
| `get_system` | no | Summary: emitter identity (version, sim target, renderers), user parameters with defaults, bounds, last compile state, fingerprint; `include: ["stacks"]` adds the four stacks with modules and input values. |
| `get_emitter` | no | One emitter's stacks: modules, inputs, modes and values. |
| `get_compile_state` | no | Per-script last compile status and events with module/pin attribution. |
| `list_component_vars` | no | A `UNiagaraComponent`'s user parameters, declared defaults and authored overrides. |
| `create_system` | yes | New empty system or a copy of a system template. |
| `add_emitter` | yes | Add an emitter from a template (default `Minimal`). |
| `add_module` | yes | Add a module to one of the four emitter stacks and apply optional inputs. |
| `set_module_input` | yes | Write one local module input value through Niagara's own writer. |
| `set_user_parameter` | yes | Write a user parameter default. |
| `compile` | compile only | Request a compile and optionally wait (deferred, non-blocking) for diagnostics. |
| `set_component_var` | runtime | Set a user parameter on a live component; never recompiles. |

Excluded: stateless emitter stacks (read reports `mode:"stateless"` and no stacks), renderer
authoring, emitter version creation/merge, simulation-stage/event stack authoring (their compile
status is still reported), data-interface/object/dynamic module input writes (refused with a named
error), and spawning (Level owns actor placement).

## Engine API decisions (UE 5.8, verified in engine source)

### Reads are view-model-free

`FNiagaraExternalEditContext(UNiagaraSystem*)` builds a `FNiagaraSystemViewModel`; its
`Initialize` → `RefreshAll()` calls `CompileSystem(false)` when no compile is outstanding and
`ResetSystem(AllowResetAllInstances, ReinitializeSystem)` over every loaded component
(`NiagaraSystemViewModel.cpp:2039-2060`, `2684-2743`). Constructing that context on a read would
request compiles and restart live PIE instances. Therefore **read commands never construct a system
context and never call stack APIs that need one**.

VM-free reads:

- Asset Registry for `list_systems`; direct `UNiagaraSystem`/`FNiagaraEmitterHandle` access for
  identity, version, mode, sim target, bounds, warmup, effect type and renderers.
- `UNiagaraExternalEditUtilities::GetUserVariables`, `GetSystemSummary`, `GetSystemCompileState`
  accept a **default-constructed** `FNiagaraExternalEditContext`; they only call
  `Context.CheckSystem` (`NiagaraExternalSystemEditorUtilities.cpp:1550-1585,1935-1964,3259-3310`).
  They are used for user parameter defaults and the last compile state.
- Stacks/modules/inputs are read directly from the emitter graph:
  - `UNiagaraScriptSource::NodeGraph` (`Cast<UNiagaraScriptSource>(Script->GetLatestSource())`).
  - `UNiagaraGraph::BuildTraversal(Nodes, Usage, UsageId, false)` (exported) gives the ordered stack
    chain; `UNiagaraNodeFunctionCall` nodes are the modules (dynamic-input calls are excluded by
    `FunctionScript->GetUsage()==Module` or a null script for Set-Parameters modules).
  - `FNiagaraStackGraphUtilities::GetStackFunctionInputs(Node, Inputs, Hidden, Resolver, ModuleInputsOnly)`
    (exported resolver overload) gives input names/types; `FCompileConstantResolver(VersionedEmitter, Usage)`
    is constructed inline.
  - Values: rapid-iteration parameters are read from the source script's
    `RapidIterationParameters` using `FNiagaraParameterUtilities::ConvertVariableToRapidIterationConstantName`
    (exported) with the aliased name from
    `FNiagaraParameterHandle::{CreateModuleParameterHandle,CreateAliasedModuleParameterHandle}`
    (exported). Otherwise the static-switch pin or the override pin on the function's parameter-map
    set node is located by its aliased name (a graph-wide scan of the script graph, matching the
    editor-private node class by name; the unexported `GetStackFunctionInputOverridePin` cannot be
    linked); the pin's `DefaultValue`/links give the local/linked/data/object mode. Stacks are
    traversed through the script's equivalent output node, so an interpolated spawn script reports
    as the particle spawn stack. Unresolved inputs report mode `default` with no value.
  - Compile attribution: `FNiagaraExt_CompileEvent.NodeGuid` matches `UEdGraphNode::NodeGuid`;
    `PinGuid` matches `UEdGraphPin::PersistentGuid` (falling back to `PinId`). Searches run over the
    system graph, every emitter graph and the called graphs reachable through
    `UNiagaraNodeFunctionCall::GetCalledGraph()` (depth 4). A node inside a called graph reports the
    calling module chain (`module` = innermost caller, `stack_path` = chain); a pin reports
    `pin_name`, and `input` only when the pin belongs to the module node itself.

Compile liveness uses `NeedsRequestCompile`, `HasActiveCompilations` and
`HasOutstandingCompilationRequests(true)`; `PollForCompilationComplete(true)` applies finished
results and flushes a pending request, but its return value is "just completed", not "is complete".

### Writes use the engine's external edit utilities

`UNiagaraExternalEditUtilities` owns the editor-native writers and their transactions (only the
functions used here are exported; the override-pin helpers are not, so the read model scans the
parameter-map set node itself). A system context is created **only for actual mutations**
(`add_emitter`, `add_module`, `set_module_input`). Their context construction asks for a compile and
reinitializes live instances of that system — exactly what an editor edit does; the engine can skip
a request while another compile is outstanding, which the command descriptions state. `create_system`, `set_user_parameter` and `set_component_var` use a default context
(VM-free) because their entry points do not need the view model.

| Need | Call |
|---|---|
| Create system | `CreateNiagaraSystem(AssetName, PackagePath, TemplateSystem, Context)` — package, flags, template copy, default effect type, `AssetCreated`, dirty, one compile request. |
| Add emitter | `AddEmitter(TemplateEmitter, Name, OutTopology, Context)` — transaction, inner copy, name, overview node. |
| Add module | `AddModule(LocationRef, ModuleAsset, OutTopology, Context)` — appends or inserts after a resolved module. The `after` anchor is validated first through the read model because an unresolved anchor appends instead of failing. |
| Set module input | `SetStackInputData(InputRef, FNiagaraExt_StackInputValue, Context)` → `UNiagaraStackFunctionInput::SetLocalValue` (RI/pin selection, editability/visibility refusals in `Context.Errors`). The instanced struct must use the input's exact declared script struct; enums go through `FNiagaraExt_StackInputData_Enum` with a resolved entry. |
| Set module enabled | `SetModuleEnabled`. |
| Set user parameter | `AddUserVariable(System, FNiagaraExt_UserVariable{Name,Type,DefaultValue,Description}, Context)` with the existing description preserved; it updates an existing default and writes through the exposed store, which is serialized. |
| Component | `HasParameterOverride` / `FindParameterOverride` / `GetCurrentParameterValue`, `SetVariable_InternalUseOnly` (queues to the live instance). |

Risk: the external header is marked experimental. It is the only engine surface exposing resolved
stack values and native writes; recorded in `docs/tech-debt/cortex-niagara-tech-debt.md`.

## Command contracts

Conventions: required `asset_path`; asset mutations require `expected_fingerprint` (shared
fingerprint + Niagara content CRC), `dry_run` default false, `save` default false. There is no
`compile` flag: creating a system and the three structural stack edits construct the engine context,
which requests a compile; the engine can skip a second request while one is outstanding, so callers
run `compile {wait:true}` after a structural batch. `set_user_parameter` requests none.

### list_systems

```
{ path_filter?, query?, limit?=50 (max 200) }
→ { systems:[{asset_path, num_emitters?}], count, total, truncated }
```

### get_system

```
{ asset_path, include?: ["emitters","stacks","user_params","bounds","compile"],
  emitter_limit?=50 (200), module_limit?=100 (300), input_limit?=64 (200), param_limit?=200 (500) }
→ { asset_path, package, fingerprint, num_emitters,
    emitters:[{id, name, enabled, mode, version:{major,minor,guid}, sim_target, renderers:[class],
               stacks:[{script, modules:[{name, enabled, script_path, set_parameters,
                        inputs:[{name,type,mode,value?,linked?,visible,editable,static_switch}]}]}]}],
    user_params:[{name, type, default?}],
    bounds:{enabled, center, extent}, warmup_time, effect_type,
    compile:{status, requested, is_compiling, has_errors, has_warnings, error_count, warning_count,
             scripts:[{emitter?, script, status}]},
    truncated }
```

Defaults to the summary sections (emitter identity, user parameters, bounds, compile); `stacks` is
what satisfies acceptance 1 and is opt-in via `include: ["stacks"]` (issue 429) to keep first-contact
reads inside the 40,000-character MCP budget. `get_emitter` remains the per-emitter detail read.
Values are produced while walking, so only the bounded entries are serialized.

### get_emitter

```
{ asset_path, emitter, usage?: "emitter_spawn|emitter_update|particle_spawn|particle_update",
  module_limit?=100, input_limit?=64 }
→ { asset_path, emitter:{...}, stacks:[{script, status, modules:[...]}] }
```

### get_compile_state

```
{ asset_path, severity?: "error"|"warning"|"all", event_limit?=100 (max 500) }
→ { asset_path, fingerprint, status, requested, is_compiling, is_stale, has_errors, has_warnings,
    error_count, warning_count,
    scripts:[{emitter?, script, status, events:[{severity, message, short_description,
              node_guid, pin_guid, from_script_dependency, module?, stack_path?, pin_name?, input?}]}],
    truncated }
```

`status` is the **last applied compile result**; `requested` reports
`UNiagaraSystem::NeedsRequestCompile()` so an edited-but-uncompiled system is distinguishable.
No compile is requested or flushed.

### list_component_vars

```
{ actor, component?, world?: "pie"|"editor" }
→ { actor, component, asset_path, world,
    user_params:[{name, type, default?, override_set, override_value?, current_value?}], count }
```

`override_set`/`override_value` use the editor override API (`HasParameterOverride` /
`FindParameterOverride`), which represents authored overrides, not the copied defaults in the
component store. `current_value` uses `GetCurrentParameterValue` when available.

### create_system

```
{ asset_path, template?, save?=true }
→ { asset_path, template?, saved_packages, fingerprint, num_emitters, compile_requested:true }
```

Refuses `ASSET_ALREADY_EXISTS`; validates the new package path. The builder creates the package,
publishes the asset, marks it dirty and requests one compile. `save=true` waits inside the engine's
`PreSave` (see Save policy).

### add_emitter

```
{ asset_path, template?="Minimal", name?, expected_fingerprint,
  dry_run?=false, save?=false }
→ { asset_path, operation:"add_emitter", changed, dry_run, dirty_before, dirty_after,
    saved_packages, emitter:{id,name,version,sim_target}, current_fingerprint }
```

`template` is an object path or a short name under `/Niagara/DefaultAssets/Templates/Emitters`.

### add_module

```
{ asset_path, emitter, source, usage?="emitter_update", after?, enabled?=true,
  inputs?:{input:value}, expected_fingerprint, dry_run?=false, save?=false }
→ { asset_path, operation:"add_module", changed, dry_run, ..., module:{name,script_path,enabled},
    applied_inputs:[{input,type}], current_fingerprint }
```

`source` is a module script object path or a unique short name under `/Niagara/Modules`. `after` is
validated against the target stack before the engine call; an unknown anchor is `MODULE_NOT_FOUND`
and nothing is written. `inputs` are applied through `SetStackInputData`; the first failing input
returns `INPUT_NOT_FOUND`/`UNSUPPORTED_VALUE_TYPE` with `applied_inputs` and the module left in
place (dirty).

### set_module_input

```
{ asset_path, emitter, module, input, value, expected_fingerprint,
  dry_run?=false, save?=false }
→ { asset_path, operation:"set_module_input", changed, dry_run, ...,
    module:{name}, input:{name,type,mode,value}, current_fingerprint }
```

Refuses `INPUT_NOT_LOCAL` for linked/expression/data/dynamic inputs and
`UNSUPPORTED_VALUE_TYPE` for types outside float/int/bool/enum/vec2/vec3/position/vec4/color/quat.
Readback through `GetStackInputData` must match the written value or the command answers
`VERIFICATION_FAILED`.

### set_user_parameter

```
{ asset_path, name, value, expected_fingerprint, dry_run?=false, save?=false }
→ { asset_path, operation:"set_user_parameter", changed, dry_run, ..., parameter:{name,type,value},
    current_fingerprint }
```

`name` accepts `User.Foo` or `Foo`. Uses a VM-free context and preserves the parameter description;
never requests a compile. Readback through `GetUserVariables`.

### compile

```
{ asset_path, wait?=true, force?=false, timeout_seconds?=60 (max 600),
  severity?="all", event_limit?=100 }
→ { asset_path, requested, completed, timed_out, waited_seconds, ...get_compile_state shape... }
```

`wait=true` answers through a core-ticker poll every 0.1 s: `PollForCompilationComplete(true)` then
`!HasOutstandingCompilationRequests(true)` decides completion. The transport deadline is the
validated operation deadline plus 5 s (native `DeferredTimeoutSeconds`; the Python router passes a
matching receive window). `wait=false` requests and answers with the current last-compile state.

### set_component_var

```
{ actor, component?, name, value, world?, restart?=false }
→ { actor, component, asset_path, world, name, type, previous_value?, value, override_set, restarted }
```

Resolves the declared type from the system's user parameters, builds a `FNiagaraVariant` and calls
`SetVariable_InternalUseOnly` for local types and enums; Position uses `SetVariablePosition` because
the engine stores its override as a 24-byte `FVector` (readback decodes Position at that width, while
stack data stays `FNiagaraPosition`). Never calls `RequestCompile`. `restart=true` calls
`ReinitializeSystem`. An editor-world write (no PIE) runs inside one `FScopedTransaction` with
`Component->Modify()` because it authors the level instance override; a PIE write drives the running
instance. Readback uses `FindParameterOverride`/`GetCurrentParameterValue`. Data-interface/object
parameters are `UNSUPPORTED_VALUE_TYPE`.

## Fingerprint

`expected_fingerprint` requires `compiled_signature_crc` = CRC over emitter handle identity/version,
system and emitter graph `GetChangeID()`, every script's rapid-iteration parameters (names, types,
bytes) and exposed user parameter names/types/values, combined with
`MakeObjectAssetFingerprint(System, Crc)`. A missing CRC or a mismatch is `STALE_PRECONDITION` with
`current_fingerprint`. This detects a second unsaved edit to an inner graph or RI store.

## Save policy

`save=true` first requires no pre-existing outstanding compile (`EDITOR_BUSY` + `pending_compile`
before the mutation). The write then saves; `UNiagaraSystem::PreSave` compiles and waits as the
editor does, so the write is persisted with its compiled data. The document states that engine wait.
`dry_run` never mutates, compiles, dirties or saves.

## Error codes

`CortexNiagaraErrorCodes`: `EMITTER_NOT_FOUND`, `MODULE_NOT_FOUND`, `INPUT_NOT_FOUND`,
`INPUT_NOT_LOCAL`, `UNSUPPORTED_VALUE_TYPE`. Reused: `ASSET_NOT_FOUND`, `ASSET_ALREADY_EXISTS`,
`INVALID_FIELD`, `INVALID_OPERATION`, `STALE_PRECONDITION`, `SAVE_FAILED`, `SERIALIZATION_ERROR`,
`VERIFICATION_FAILED`, `ACTOR_NOT_FOUND`, `COMPONENT_NOT_FOUND`, `AMBIGUOUS_COMPONENT`,
`EDITOR_BUSY`, `NOT_AVAILABLE`.
