# Issue 382: Cortex CustomizableObject — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/382 (plugin 0.4.101, origin/main 85a5f4ce).

## Problem and acceptance

Customizable Objects (Mutable) have no Cortex surface. The asset has two halves: the **graph**
(nodes, groups, parameters, links; expensive to get wrong) and the **instance** (parameter values
→ generated skeletal meshes; cheap and safe).

Acceptance (each row maps to a test in the implementation guide):

1. `get_instance` lists parameters with their types, allowed options and current values.
2. Setting an invalid option is reported (not silently ignored) on update.
3. `get_graph` on a two-node object returns the Object node and its linked child with pin names.
4. `compile` returns immediately with a handle that can be polled, and reports diagnostics on
   failure.

Constraints carried into every contract: compile never blocks the MCP call; values are not
validated by the engine until update/compile, so Cortex reports what was ignored; bake writes real
assets and needs an explicit `save`; node/pin addresses use one spelling for reads and writes.

## Accepted scope

New editor module `CortexCustomizableObject`, namespace `customizable_object`, display
`Cortex CustomizableObject`, version `1.0.0`. Eleven commands: the ten from the issue plus
`get_job`, the poll command the issue's "handle that can be polled" requires. The issue spelling
`customizable_object` is kept (router `customizable_object_cmd`).

| Command | Mutates | Async | Purpose |
|---|---|---|---|
| `list_instances` | no | no | Instance assets from the Asset Registry; native `limit`/`offset` page. |
| `get_instance` | no | no | Owning object, compile state, parameters (type, options, default, stored/effective value), components; native `limit`/`offset` page over parameters. |
| `set_parameter` | instance | no | Strict single-parameter write with readback. |
| `update_instance` | instance (optional values) | job | Apply optional values (invalid ones reported, never applied), validate stored values, regenerate. |
| `bake` | writes packages | job | Bake an instance to assets; requires `save:true`. |
| `get_graph` | no | no | Native `limit`/`offset` page of nodes with pins, links, groups, graph parameters, fingerprint. |
| `add_node` | graph | no | Add one self-initializing node by class; optional `group` wires it into an Object Group. |
| `link` | graph | no | Link one output pin to one input pin; refuses silent rewiring. |
| `set_node_props` | graph | no | Edit safe reflected editable properties and editable pin names of one node. |
| `compile` | compiled data | job | Enqueue an async compile; returns a job handle at once. |
| `get_job` | no | no | Poll a compile/update/bake job; terminal jobs carry a bounded result. |

Excluded (non-goals): node/link removal (core `undo` reverts a Cortex mutation; `link` accepts an
explicit `replace_existing`), Customizable Object / instance asset creation (tests create fixtures
directly; core owns asset lifecycle), macro libraries and macro instances as targets, node
positions/comments styling, projector/transform/instanced-struct parameter writes, multidimensional
(layered) parameter writes, static-mesh bake, compile option overrides, job cancellation, a
`list_jobs` command. Node classes whose menu template needs manual configuration (for example
`CONodeSwitch`) are refused with `CLASS_REQUIRES_CONFIGURATION`; cross-asset group renames and
property paths through UObject references are refused (see `set_node_props`). Deferred items go to
`docs/tech-debt/cortex-customizable-object-tech-debt.md`.

## Engine API decisions (UE 5.8, verified in engine source)

### Plugin, module visibility and include paths

- `Mutable.uplugin` is Beta and `EnabledByDefault:false`; `UnrealCortex.uplugin` adds
  `{"Name":"Mutable","Enabled":true}` (same precedent as `ModelViewViewModel`) and the module
  `{"Name":"CortexCustomizableObject","Type":"Editor","LoadingPhase":"PostEngineInit"}`
  (`CustomizableObjectEditor` loads at `Default`). The domain is therefore always registered:
  `customizable_object` goes in `CORE_DOMAINS`. Because any node API header pulls Mutable
  `Internal` headers and UBT exposes a dependency's `Internal` folder only to modules in the same
  scope or engine modules (`UEBuildModule.cs:736-739`), `CortexCustomizableObject.Build.cs` adds
  the four Mutable `Internal` folders as `PrivateIncludePaths`
  (`MutableRuntime`, `MutableTools`, `CustomizableObject`, `CustomizableObjectEditor`), following
  the `CortexAnimation` precedent. `MutableTools` is a private dependency (also for
  `MuT/UnrealPixelFormatOverride.h`). `Private/MuCOE/Nodes/*` concrete node headers are never
  included.
- **Correction to the brief:** UBT exposes a dependency's `Internal` folder only when both modules
  share a rules scope or the dependent is an engine module
  (`UEBuildModule.cs:736-739`). `MutableValidation` sees Mutable `Internal` headers because it is an
  engine module; a project plugin does not. Even the public node base
  (`Public/MuCOE/Nodes/CustomizableObjectNode.h`) includes `MuCO/CustomizableObjectPrivate.h`, which
  includes `MuR/ResourceID.h`, so any node API needs `Internal` paths. Decision: follow the
  existing `CortexAnimation.Build.cs` precedent and add three `PrivateIncludePaths` under
  `EngineDirectory/Plugins/Mutable/Source/{MutableRuntime,CustomizableObject,CustomizableObjectEditor}/Internal`.
  `Private/MuCOE/Nodes/*` headers (concrete node classes) are never included; concrete node data is
  reached by reflection and by the exported virtuals of `UCustomizableObjectNode`.
- Internal APIs used (all exported with `*_API`): `UCustomizableObjectPrivate::GetSource()`,
  `FindParameter`, `FindIntParameterValueName`; `FCompilationRequest` (`MuCOE/CompileRequest.h`);
  `GetCompilationOptions` (`MuCOE/CompilationOptions.h`); `ICustomizableObjectEditorModule` (`MuCO/ICustomizableObjectEditorModule.h`: `GetRootObject`,
  `IsCompiling`) and `ICustomizableObjectEditorModulePrivate::EnqueueCompileRequest`; for bake,
  `FUpdateContextPrivate`, `UCustomizableObjectSystemPrivate::EnqueueUpdateSkeletalMesh`,
  `BakeCustomizableObjectInstance` (`CustomizableObjectInstanceBakingUtils.h`) and
  `PrepareUnrealCompression`/`UnrealPixelFormatFunc` (`MuT/UnrealPixelFormatOverride.h`). These are
  the same calls `MutableValidation`/the engine baker make; the risk is churn across engine
  versions (see Risks).

### Graph

- Graph: `CO->GetPrivate()->GetSource()` (`UEdGraph`, class `CustomizableObjectGraph`); nodes are
  `UCustomizableObjectNode : UEdGraphNode` in `Source->Nodes`. A CO without a graph is
  `GRAPH_NOT_FOUND`.
- Node creation mirrors `FCustomizableObjectSchemaAction_NewNode::CreateNode`
  (`EdGraphSchema_CustomizableObject.cpp:228-259`): template
  `NewObject<UCustomizableObjectNode>(GetTransientPackage(), Class)`,
  `DuplicateObject<UEdGraphNode>(Template, Graph)`, `SetFlags(RF_Transactional)`,
  `Graph->AddNode(Node, true, false)`, `CreateNewGuid()`, `PostPlacedNewNode()`, `BeginConstruct()`,
  `PostBackwardsCompatibleFixup()`, `ReconstructNode()`, position. `Graph->Modify()` precedes
  `AddNode` inside the Cortex transaction so undo removes the node.
- Links: `Graph->GetSchema()` (`UEdGraphSchema_CustomizableObject`, public header)
  `CanCreateConnection` then `TryCreateConnection`. The schema answers `CONNECT_RESPONSE_DISALLOW`
  (same node, not connectable, direction, type/blocklist), `BREAK_OTHERS_A/B/AB` (single input
  already linked, or single-output node), or `MAKE`. `TryCreateConnection` may reconstruct a node,
  so pins are re-resolved by address after the call.
- Names on Mutable nodes are mostly **editable pin names**, not editable properties: the Object
  name (`ObjectName`), component name and mesh names are `UPROPERTY()` without `Edit` and are set
  through `CanRenamePin`/`GetPinEditableName`/`SetPinEditableName` on the `Name` pin (exported
  virtuals of the node base). Parameter and group names are both (`ParameterName`, `GroupName` are
  `EditAnywhere`, and the `Name` pin is renameable). `set_node_props` therefore edits both
  reflected properties and pin editable names; `get_graph` reports both. A `Name` pin linked to a
  StaticString is a second source of truth: name writes refuse it (`NAME_DRIVEN_BY_PIN`) rather
  than silently having no effect. Renaming an Object Group's `GroupName` (property or `Name` pin)
  also rewrites `RuntimeParameters`/`ForcedParameterValues` on linked root Object nodes
  (`CustomizableObjectNodeObjectGroup.cpp:44-88`), potentially in another CO asset; Cortex applies
  it only when every affected root node is in the same CO asset, `Modify()`s those roots, snapshots
  their `States` for rollback/undo, and otherwise refuses with `CROSS_ASSET_EDIT`.
- Object group nodes generate Mutable parameters: `COGT_ONE`/`COGT_ONE_OR_NONE` an enum parameter
  whose options are the child object names, `COGT_TOGGLE` a bool per child
  (`GenerateMutableSource.cpp:981-1227`). Parameter nodes (`CustomizableObjectNodeParameter`
  subclasses) generate typed parameters.

### Compile

- Public `UCustomizableObject::Compile` returns no diagnostics. Cortex uses the path
  `MutableValidation` uses: `MakeShared<FCompilationRequest>(*Root)`, `Options =
  GetCompilationOptions(*Root)`, `bAsync=true`, `bSkipIfCompiled=false`,
  `bSkipIfNotOutOfDate=false`, `bSilentCompilation=true`, `CallbackNative` bound, then
  `ICustomizableObjectEditorModulePrivate::GetChecked().EnqueueCompileRequest(Request, false)`.
  The default DDC policy (`None`) always compiles fresh.
- Root resolution never calls `ICustomizableObjectEditorModule::GetRootObject` on an unvalidated
  chain: `GraphTraversal.cpp:345-355` dereferences a missing parent base node. Cortex walks the
  reflected `ParentObject` of each CO's base Object node itself, checking each CO has a base node
  and detecting cycles; a valid chain resolves the owning root for admission/compile/bake, while a
  corrupt parent chain returns `PARENT_GRAPH_INVALID` before any engine call. A root CO with no base
  node is still compiled so the compiler reports its normal "No base object node found" diagnostics
  (acceptance 4); a child whose parent has no base node is refused without traversal. The guarded
  walk is shared by compile, update, bake and group-rename root resolution.
- Completion: `CompleteRequest` copies messages into `Request->Warnings/Errors`, calls
  `GEngine->ForceGarbageCollection()`, then fires `CallbackNative` on the game thread. Early exits
  (object gone, duplicate request) fire the callback with `bRequestFailed` and never reach
  `Completed`, so the job ends on the callback, not on `GetCompilationState()`. The job is
  registered before `EnqueueCompileRequest` so an inline early callback cannot be lost; admission is
  keyed by the resolved owning/root CO and checks cross-kind conflicts before enqueue.
- **Failure may carry only warning-severity text.** `GenerationContext.Log` defaults to
  `EMessageSeverity::Warning`; "No base object node found. Object not built." and "Failed to generate
  the mutable node graph. Object not built." arrive in `Warnings` while the result is `Errors`
  (`CustomizableObjectCompiler.cpp:669,931-934`). Status is derived from
  `GetCompilationResult()`/`bRequestFailed`, and diagnostics include both lists.
- Messages lose their node context in `FCompilationMessageCache::GetMessages`; diagnostics are
  `{severity, message}` text only.
- Progress is driven by `UCustomizableObjectSystemPrivate::MainTick`, which the engine ticks as an
  `IStreamingManager`; latent automation frames advance it.

### Instances

- Class `/Script/CustomizableObject.CustomizableObjectInstance`; discovery uses the Asset Registry
  class filter (no custom tags). `GetCustomizableObject()`.
- Parameter metadata needs a compiled object (`IsCompiled()`): `GetParameterCount`,
  `GetParameterName`, `GetParameterTypeByName`, `IsParameterMultidimensional`,
  `GetEnumParameterNumValues/GetEnumParameterValue/ContainsEnumParameterValue`, typed default
  getters. `GetEnumParameterDefaultValue` returns the option **value**, mapped to a name with
  `GetPrivate()->FindIntParameterValueName(FindParameter(Name), Value)`.
- Engine setters return void and on bad input log `LogMutable` Warning/Error, or `ensureMsgf` when
  the object is uncompiled (`CustomizableObjectInstanceDescriptor.cpp:1603-1735`).
  `ReloadParameters` silently replaces options that no longer exist with defaults. Cortex
  pre-validates every value and never calls a setter or getter that would log or ensure.
- Update: build `FUpdateContextPrivate` with `Instance`, `bIsHighPriority=true`, `bForce=true`
  and `UpdateNativeCallback` bound to the job, then call
  `UCustomizableObjectSystem::GetInstance()->GetPrivate()->EnqueueUpdateSkeletalMesh`.
  `bForce=true` ensures an explicit `update_instance` regenerates rather than returning
  `ErrorOptimized` for an identical descriptor; the callback carries `EUpdateResult`. Generated
  meshes: `GetSkeletalMeshComponentSkeletalMesh(ComponentName)` over `CO->GetComponentName(i)`.
  In editor outside PIE, parameter relevancy is built by default; `IsParameterRelevant` is only
  reported when `GetBuildParameterRelevancy()` is true. `CommittedDescriptor` holds the effective
  descriptor after state-forced values were applied.
- Bake: stock `UCustomizableObjectInstance::Bake` is **not** used. Its orchestration
  (`ScheduleCOCompilationForBaking`, `CustomizableObjectInstanceBakingUtils.cpp:354-410`) sets a
  process-wide `bIsBakeOperationAlreadyScheduled` latch cleared only by the instance-update finish
  callback (`OnInstanceUpdateFinish`); `UCustomizableObjectInstanceBaker::OnCompilationEnd`
  (`CustomizableObjectInstanceBaker.cpp:61-73`) exits on compile failure before scheduling that
  update, so one failed bake compile disables all later bakes in the editor. Cortex instead owns
  the same phases with the exported pieces:
  1. validate `save:true`/paths/names/preconditions, clone the instance (`Instance->Clone()`, rooted
     for the job);
  2. compile the owning root object with `Options.TextureCompression = HighQuality` through the
     same `FCompilationRequest` path as `compile` (skip only when the model resources report
     `bCompiledWithHDTextureCompression` and the request is up to date); a compile failure fails
     the bake job with compile diagnostics and leaks no engine latch;
  3. call `PrepareUnrealCompression()` once on the game thread, build `FUpdateContextPrivate`
     with `Instance=clone`, `bForce=true`, `bBake=true`, `bIsHighPriority=true`,
     `PixelFormatOverride=UnrealPixelFormatFunc`, bind `UpdateNativeCallback` to the job weakly,
     and call `UCustomizableObjectSystem::GetInstance()->GetPrivate()->EnqueueUpdateSkeletalMesh`;
  4. on a valid update with `SkeletalMeshStatus == Success`, call the exported lower-level
     `BakeCustomizableObjectInstance(*Clone, Config, /*bIsUnattendedExecution*/true, SavedPackages)`
     synchronously from the callback, report every entry in `SavedPackages` (including packages
     already written when the save returns false), and mark the clone garbage.
  One Cortex bake job may be active at a time globally (in addition to the per-root/instance
  admission checks), matching Mutable's single bake path; a second bake is refused with
  `JOB_IN_PROGRESS` and `details.job_id`. `SaveType` is reported as `new_file` or `reused_file`;
  `reused_file` means an existing package (in memory or on disk) at that path was reused, not proof
  that an on-disk file was overwritten. The engine validation (`ValidateProvidedFileName`,
  `ValidateProvidedAssetPath`, `HasAnySkeletalMesh`, `ModelResources`) runs only after compile and
  update (`CustomizableObjectInstanceBakingUtils.cpp:501-556`), so Cortex pre-validates output path,
  base name (default instance name), filesystem-invalid characters, parent-CO overwrite and
  compiled model resources before starting the job; an invalid request returns `INVALID_FIELD`
  without logging Mutable errors. Partial `saved_packages` from a failed save are retained on the
  failed job result.

## Node and pin addressing (load-bearing)

The engine has no `NodeName.PinName` helper. Cortex defines one spelling and uses it for every read
and write:

- **Node name** = `Node->GetName()` (the UObject name, unique under the graph, stable across
  save/load, never containing `.`), e.g. `CustomizableObjectNodeObject_0`. Matching is exact
  (case-sensitive); a miss is `NODE_NOT_FOUND` with case-insensitive near matches in
  `details.candidates`. (Root resolution for a graph's ordering/parameters uses the base Object
  node found by reflected `bIsBase`; missing base is an error for reads/mutations.)
- **Identity across reconstruction**: Mutable's `ReconstructNode` replaces pins and gives new pins
  new `PinId`s (the old→new map is broadcast through the public `RemapPinsDelegate`, with pins
  possibly orphaned and moved to the end; `CustomizableObjectNode.cpp:139-252,496-519`). Addresses
  are not identities across snapshots. Every write that can reconstruct (the link target, the
  edited node) registers a temporary `RemapPinsDelegate` capture on the affected node(s) before the
  engine call, maps the pre-call endpoints through the captured old→new pairs (including
  transitive remaps if a handler reconstructs more than once), and refuses to guess if an endpoint
  was orphaned/removed. Responses report the current addresses of the mapped endpoints and
  `broken_links`; a readback failure restores the graph via transaction undo + restored dirty
  flags.
- **Pin name** = `Pin->PinName.ToString()`. When a node has several pins with the same `PinName`
  (FName equality, case-insensitive, direction ignored), pins are walked in `Node->Pins` order: the
  first keeps the bare name, the k-th further occurrence becomes `Name#k` (`Mesh`, `Mesh#1`,
  `Mesh#2`). If a generated name collides with a literal pin name, `k` is incremented until it is
  unique. Hidden and orphaned pins are included (and flagged), so numbering never depends on
  visibility.
- **Pin address** = `NodeName.PinName[#k]`, split at the first `.`. Writes match the exposed pin
  name exactly; a miss is `PIN_NOT_FOUND` listing the node's exposed pin names.
- `#k` reflects current pin order. A node reconstructed with a different pin set can renumber;
  `get_graph` is the authority and every write resolves against the current state.

## Command contracts

Conventions: graph mutators (`add_node`, `link`, `set_node_props`) require
`expected_fingerprint` as a required schema parameter (missing is the router's `INVALID_FIELD`,
consistent with MetaSound/Niagara; a supplied fingerprint missing `compiled_signature_crc` or
mismatching is `STALE_PRECONDITION` with `current_fingerprint`), accept `dry_run` (default false;
full validation, no mutation/dirty/save) and `save` (default false, `SAVE_NoError`). Each runs in
one `FScopedTransaction` (`Cortex: ...`) with `Modify()` on the graph and every affected node
(captured by the transaction), ends with `Graph->NotifyGraphChanged()`, and returns `changed`,
`dry_run`, `saved_packages` when saved and the new `fingerprint`. Because `FScopedTransaction::Cancel()`
drops the undo record without restoring object state (`EditorTransaction.cpp:1411-1456`), a refusal
**after** mutation begins (readback mismatch, group-link failure, save failure, pin-remap failure)
does not call `Cancel()`: it snapshots package dirty flags, lets the transaction end and calls
`GEditor->UndoTransaction(false)` (`EditorTransaction.cpp:1615-1660` applies the undo and discards
the redo record), which restores serialized UObject state including full `UEdGraphNode` pin
topology (`UEdGraphNode::Serialize` serializes `Pins`, `EdGraphNode.cpp:212-263`), then restores the
saved dirty flags via `UPackage::SetDirtyFlag`. Pre-mutation validation refusals cancel without any
mutation. A test-only fault point exercises a post-mutation failure after a real reconstruction and
proves the full graph (pins, order, links, editable names, properties) and dirty state are restored.
Instance writes are transactional and dirty the instance package; readback/save failures use the
same transaction-undo rollback; they take `save` (default false) and no fingerprint (the issue's
"cheap and safe" half). Reads never dirty, compile or load beyond the target asset. Optional JSON
fields are read with `TryGet*Field`.

### list_instances

```
{ path_filter?="/Game", limit?=200 (1..200), offset?=0 }
→ { instances:[{asset_path, name}], total, count, offset, limit, returned_count, has_more,
    next_offset }
```

Recursive Asset Registry query (in-memory assets included), sorted by `asset_path`.
`path_filter` must be a mounted content path (`/Game`, `/Plugin...`), else `INVALID_FIELD`.
`list_instances` is added to the MCP `NATIVE_LIMIT_COMMANDS` set so the native `limit`/`offset`
window is authoritative and `format_native_page` refuses rather than silently truncating oversize
pages.

### get_instance

```
{ asset_path, limit?=100 (1..200), offset?=0, parameter?, option_offset?=0,
  option_limit?=200 (1..200) }
→ { asset_path, customizable_object, compiled, compiling,
    state:{current, available[]},
    parameter_count, parameters:[{name, type, value, effective_value?, default,
      options?, options_total, options_truncated?, options_next_offset?,
      allowed_class?, multidimensional, range_values?}],
    components:[{name, skeletal_mesh}], offset, limit, returned_count, has_more, next_offset }
```

- `type`: `bool`, `enum` (Mutable "Int"), `float`, `color`, `transform`, `projector`, `texture`,
  `skeletal_mesh`, `material`, `instanced_struct`.
- Values: bool → boolean; enum → option name; float → number; color → `{r,g,b,a}`; transform →
  `{location:[x,y,z], rotation:[pitch,yaw,roll], scale:[x,y,z]}`; texture/skeletal_mesh/material →
  object path or null; projector → `{position, direction, up, scale, angle, type}` (read-only);
  instanced_struct → type only, `value` omitted.
- `value` is the stored descriptor value (the parameter as set/saved). `effective_value` is present
  only when the instance has a committed update (`GetPrivate()->CommittedDescriptorHash` valid):
  it is the value in `CommittedDescriptor`, which is the descriptor Mutable actually used after
  applying current-state `ForcedParameterValues` (`CustomizableObjectSystem.cpp:242-253`,
  `CustomizableObject.cpp:1765-1802`). Array order is parameter index order; the response page
  slices `parameters` with `offset`/`limit` and reports `parameter_count` as the full count.
  Enum `options` are sliced per parameter by `option_offset`/`option_limit` with
  `options_total`/`options_truncated`/`options_next_offset`; when a single parameter/option list
  cannot fit a page, `parameter:"<name>"` selects that one parameter and `option_offset`/`option_limit`
  page its options. `get_instance` is added to MCP `NATIVE_LIMIT_COMMANDS` so pages are
  complete-or-refuse rather than silently sliced.
- Allowed values: enum `options` = every option name in model order; bool implies `[true,false]`;
  asset types report `allowed_class`; float ranges are not exposed by the engine and are omitted,
  never invented.
- Multidimensional parameters report `multidimensional:true` and `range_values` (one value per
  range index); they are read-only (`UNSUPPORTED_OPERATION` on write).
- `compiled:false` (or still loading) returns `parameters:[]` with `parameter_count:0`; it is not an
  error. `components[].skeletal_mesh` is the last generated mesh path or null.
- A missing instance is `INSTANCE_NOT_FOUND`; an instance with no object is reported with
  `customizable_object:null`.

### set_parameter

```
{ instance, name, value, save?=false }
→ { instance, name, type, previous, value, applied:true, needs_update:true, saved_packages? }
```

Strict: validation order is object set (`INVALID_OPERATION`), compiled (`OBJECT_NOT_COMPILED`, hint:
`compile` then `get_job`), parameter exists (`PARAMETER_NOT_FOUND`, `details.available`), not
multidimensional and writable type (`UNSUPPORTED_OPERATION`), JSON shape for the type
(`INVALID_VALUE`, `details.expected`), enum option exists (`INVALID_OPTION`, `details.allowed`),
asset value loads as `allowed_class` and exists (`ASSET_NOT_FOUND`/`INVALID_VALUE`). Only then the
engine setter runs inside a transaction; the typed getter reads back and any difference is
`READBACK_MISMATCH` via transaction-undo rollback restoring the pre-set descriptor and package
dirty state.
The generated mesh is not regenerated until `update_instance`. Invalid enum options are refused
here without calling the engine setter, so no `LogMutable` error or `ensure` fires. To preserve the
issue's set-then-update flow, a rejected `set_parameter` attempt (type/option/asset validation
failure on an existing parameter) is also recorded in a small transient per-instance rejection map
(one latest attempt per parameter name, weak-keyed, cleared on a valid set of that name, consumed
and cleared by the next `update_instance`); `update_instance {instance}` reports that attempt in
`ignored` with the same reason/allowed fields while still running the update against the unchanged
valid stored descriptor. This is game-thread memory only (not serialized; cleared on module
shutdown/instance GC); stale stored descriptor values (for example after a recompile changed
options) are detected and reported by `update_instance` as below.

### update_instance

```
{ instance, parameters?:{name: value}, save?=false }
→ { job_id, kind:"update", status:<job status>, instance,
    applied:[{name, value}], ignored:[{name, value, reason, allowed?, expected?}],
    saved_packages?, result? (only when already terminal) }
```

The two-phase answer satisfies "not validated until update; report what was ignored":

1. Preconditions refuse the whole call before any applied write: missing instance, uncompiled
   object (`OBJECT_NOT_COMPILED`), Mutable inactive (`NOT_AVAILABLE`), an active Cortex
   compile/bake job for the owning root CO or an active update/bake job for the instance
   (`JOB_IN_PROGRESS` with `details.job_id`), and `ICustomizableObjectEditorModule::IsCompiling`
   true for the root (`COMPILE_IN_PROGRESS`; Mutable cannot lock a CO used by an update and
   `IsCompiling` does not cover updates, so admission is tracked by owning/root CO).
2. Take recorded per-instance `set_parameter` rejections for this instance (consumed and cleared) and
   validate supplied `parameters` entries through the same validator as `set_parameter`. Invalid
   supplied entries and recorded rejections are **not applied and not dropped**: they are stored in
   `ignored` with `reason` `unknown_parameter`, `invalid_option` (+ `allowed`), `type_mismatch`
   (+ `expected`), `unsupported_type` or `asset_not_found`. **Stage before mutating:** copy the
   stored descriptor, apply the valid supplied entries to the copy (re-validating with the same
   typed rules), and validate the whole staged descriptor against the compiled object (unknown
   parameter, stale enum option, wrong type, asset missing/wrong class). If any stored invalid
   entry remains in the staged descriptor, **refuse before any live mutation or save** with the
   first entry's error code (`INVALID_OPTION`/`INVALID_VALUE`/`PARAMETER_NOT_FOUND`/
   `UNSUPPORTED_OPERATION`), `details.ignored` with every row, and no job created — the engine never
   captures an invalid descriptor and Mutable's update does not silently normalize it. Only after
   the staged descriptor is valid, apply the valid supplied entries to the live instance in one
   transaction (saved when `save:true`, with transaction-undo rollback on save failure), then
   schedule the update. Thus the issue's `set_parameter` then plain `update_instance {instance}`
   flow reports the invalid option on update (`ignored` row from the recorded rejection, update
   still succeeds), `set_parameter` reports it immediately as `INVALID_OPTION`, and a stale stored
   value refuses update with `details.ignored` without applying any other supplied change.
   `ReloadParameters` normalizes stale enum values on compile, so the stale-descriptor test seeds
   one after compilation directly (see implementation guide).
3. For a valid staged descriptor, compute the expected captured descriptor hash the engine will use:
   copy the descriptor, call `UCustomizableObjectPrivate::ApplyStateForcedValuesToParameters` on
   the copy, hash it with `FDescriptorHash`; also record the pre-update `CommittedDescriptorHash`.
   Insert the job and publish its inputs **before** calling `EnqueueUpdateSkeletalMesh` (the engine
   can complete inline on refusal/replacement and broadcast callbacks synchronously). The response
   reads the actual job status after the call; when the job is already terminal it includes
   `result` too.
4. Terminal result: `{update_result, committed_changed, already_current?, superseded?,
   components:[{name, skeletal_mesh}],
   applied:[{name, value, effective_value?, relevant?}], ignored:[...]}`.
   `update_result` is the snake-case `EUpdateResult`. `success`/`warning` are `succeeded`;
   `committed_changed` is true only when the post-update `CommittedDescriptorHash` differs from the
   recorded pre-update hash (so an optimized attachment `Success` is not reported as regeneration);
   `effective_value` is read from `CommittedDescriptor` (state-forced values therefore differ
   visibly from stored `value`). Even with `bForce=true`, Mutable re-checks the captured/committed
   hashes when starting the update (`CustomizableObjectSystem.cpp:3562-3579`), so
   `error_optimized` can mean either an already-current committed match or a newer request replacing
   this pending one (`CustomizableObjectSystem.cpp:1301-1309,1370-1403`): with
   `expected_captured_hash == CommittedDescriptorHash` it is `succeeded` with
   `already_current:true, committed_changed:false`; otherwise it is `failed` with
   `superseded:true`. Every other result is `failed` (`ErrorUncompiled`, `Error`, `ErrorDiscarded`,
   ...). `relevant` is included only when `GetBuildParameterRelevancy()` is true for the instance
   (editor non-PIE default; absent/null in PIE); it is never fabricated. `ignored` is repeated on
   the terminal result. The state-forced fixture test requires stored and effective values to
   differ in both the terminal update result and `get_instance`.

### bake

```
{ instance, output_path, save?, base_name?=<instance name>, export_all_resources?=false, dry_run?=false }
→ { job_id, kind:"bake", status:<job status>, instance, output_path,
    saved_packages?/result? (only when already terminal) }
    (dry_run: { dry_run:true, instance, output_path, base_name })
```

- **Explicit save rule:** the engine bake always writes packages, so `save` must be the literal
  `true`; absent or `false` is `SAVE_REQUIRED` and nothing runs. `dry_run:true` validates only and
  does not require `save`. `save` is declared optional in the command schema (with that rule in its
  description) so the handler, not router required-param validation, returns `SAVE_REQUIRED`.
- `output_path` is a long package folder (`FPackageName::IsValidLongPackageName`) under a writable
  mount (`FCortexEditorUtils::IsWritableMountedContentPath`), else `INVALID_FIELD`. `base_name` is
  non-empty, contains none of `FPaths::GetInvalidFileSystemChars()`, fits FName/asset-name limits,
  and `output_path/base_name.base_name` must not equal the owning CO asset path, else
  `INVALID_FIELD`. Preconditions: compiled object, Mutable active, no active compile/update/bake
  job for the owning root CO or instance and no other active bake (`JOB_IN_PROGRESS`/
  `COMPILE_IN_PROGRESS` with `details.job_id`).
- Bake runs Cortex's own compile → bake-update → `BakeCustomizableObjectInstance` orchestration
  described above (never stock `UCustomizableObjectInstance::Bake`, whose global latch leaks on
  compile failure). The job result is `{bake_succeeded, saved_packages:[{asset_path,
  save_type:"new_file"|"reused_file", resource, prefix, unique_suffix}], saved_packages_total,
  saved_packages_truncated, error_count, warning_count}`. `saved_packages_total` and the
  `field="saved_packages"` page cover every written package (`saved_packages_truncated` is false;
  the page is complete-or-refuse via the MCP response guard). `error_count`/`warning_count` carry
  the compile diagnostics from the bake's compile phase. On a failed save, `saved_packages`
  carries every package Mutable reports as written; `reused_file` means an existing package (in
  memory or on disk) at that path was reused, not proof of an on-disk overwrite. `component` and
  `user_given_name` are omitted because the engine accessors are not exported (TD-CO-003).

### get_graph

```
{ asset_path, include_properties?=false, include_pins?=true, limit?=50 (1..200), offset?=0,
  node?, pin_offset?=0, pin_limit?=100 (1..200),
  link_offset?=0, link_limit?=100 (1..200) }
→ { asset_path, is_child_object, compiled, compiling,
    nodes:[{name, class, title, guid, position:[x,y], is_base?, pins:[{name, address, pin_name,
      direction, category, sub_category?, is_array, hidden, orphaned, connectable, editable_name?,
      links:[address]}], pins_total, pins_offset, pins_limit, pins_truncated?,
      pins_next_offset?, properties?}],
    links:[{from, to}], links_total, links_offset, links_limit, links_truncated?,
    links_next_offset?, groups:[{node, name, group_type, objects:[node]}],
    parameters:[{name, node, kind:"parameter"|"group", type, group?, child?}],
    total, offset, limit, returned_count, has_more, next_offset, fingerprint }
```

- Nodes in `Source->Nodes` order, sliced to the native `offset`/`limit` page (added to MCP
  `NATIVE_LIMIT_COMMANDS`; oversize pages are refused by `format_native_page`, never silently
  cut). `node` selects one node by NodeName (ignores `offset`/`limit` but still returns a complete
  native page shape); its pins are sliced by `pin_offset`/`pin_limit` with
  `pins_total`/`pins_truncated`/`pins_next_offset`, the escape hatch when one node has too many
  pins for a page. Without `node`, each node's pins are similarly capped by `pin_limit` (default
  100) with per-node `pins_total`/`pins_truncated`; `include_pins:false` omits pins entirely.
  `links` lists links whose output (`from`) node is in the returned node page, in that same
  deterministic order, then sliced independently by `link_offset`/`link_limit` with
  `links_total`/`links_truncated`/`links_next_offset`; `links` entries inside a pin's `links`
  list are the pin's own connected addresses (bounded by pin paging, not link paging). Thus a
  high-fan-out node or many links never forces an oversize page: use `node:"<Name>"` with
  `link_offset`/`link_limit` and `include_pins:false` to page its outgoing links, or page node
  pages and then links. `pin_offset` without `node` is `INVALID_FIELD`; `pin_limit` still caps
  every node's pins in a page. `groups` and `parameters` are scoped to nodes in the page.
  `fingerprint` always covers the whole graph. Pins in `Node->Pins` order; `links` once per output
  pin link in that order (`from` is always the output). `class` is the short UClass name
  (`add_node` accepts the same spelling). `title` is `GetNodeTitle(ENodeTitleType::ListView)` and is
  display-only.
- `is_base` is reported for Object nodes (reflected `bIsBase`). `editable_name` appears for pins
  where `CanRenamePin` is true (`GetPinEditableName`), e.g. the Object `Name` pin.
- `groups`: nodes of class `CustomizableObjectNodeObjectGroup`; `name` from the `Name` pin editable
  name, `group_type` the reflected `ECustomizableObjectGroupType` name (`COGT_ONE`, ...), `objects`
  the node names linked into `Objects`.
- `parameters` are graph-declared and match Mutable's code generator
  (`MutableTools/Private/MuT/CodeGenerator_FirstPass.cpp:885-976`): parameter nodes give one
  `kind:"parameter"` row (`type` = output pin category, name from `Name` pin); a group emits **no
  row for `COGT_ALL`**, one `kind:"group"` enum row named after the group for
  `COGT_ONE`/`COGT_ONE_OR_NONE`, and one `kind:"group"` bool row **per child object name** for
  `COGT_TOGGLE` (`group` = group node name, `child` = child node name). The compiled, authoritative
  parameter list (after Mutable optimisation) is `get_instance`.
- `include_properties` adds per node the top-level editable properties (CPF_Edit, not
  EditConst/Deprecated/Transient) as JSON via `FCortexSerializer::PropertyToJson`.

Acceptance 3: a factory-created object plus one `CustomizableObjectNodeObjectChild` linked
`<Child>.Object → <Base>.Children` reads back as two nodes, the base with `Children` linked to
`<Child>.Object`, pins named `Name`, `Components`, `Modifiers`, `Children`, `Object`.

### add_node

```
{ asset_path, class, group?, position?:[x,y], expected_fingerprint, dry_run?, save? }
→ { node:{...get_graph node}, grouped_into?:"<Group>.Objects", changed, fingerprint }
```

- `class`: short class name or `/Script/Module.Class`. Candidates are non-abstract subclasses of
  `UCustomizableObjectNode` without `CLASS_Deprecated|CLASS_NewerVersionExists` whose CDO answers
  `IsCompatibleWithGraph(Graph)` and `!IsDeprecated()`. Unknown is `CLASS_NOT_FOUND` with up to 50
  case-insensitive substring candidates; a short name matching several classes is
  `AMBIGUOUS_CLASS` with full paths. Template configuration is part of the contract: a node class
  whose menu creation configures template fields before construction (for example `CONodeSwitch`,
  whose `PinType` is assigned by the editor menu and is unset on a fresh object) is refused with
  `CLASS_REQUIRES_CONFIGURATION` before graph mutation; a class is accepted only when a fresh
  template passes a pin sanity check (every generated pin has a non-empty category) and all
  required initialization is default-constructible. The supported self-initializing classes are
  covered by tests (child Object, Object Group, parameter nodes, StaticString, component skeletal
  mesh, mesh section/make nodes). Dry-run performs the same template validation without touching
  the graph.
- A second base Object node (`CustomizableObjectNodeObject` when the graph already has one with
  `bIsBase`) is refused with `INVALID_OPERATION` (use `CustomizableObjectNodeObjectChild`).
- `group`: name of a `CustomizableObjectNodeObjectGroup` node (`NODE_NOT_FOUND`, or
  `INVALID_FIELD` when it is not a group). The new node must have exactly one output pin of category
  `object`, else `INVALID_OPERATION`; it is linked into the group's `Objects` array pin in the same
  transaction (the schema must answer `MAKE`). Dry-run validates against a constructed transient
  template.
- Default position: left of the leftmost node (`min X - 400`, `Y = 0`).

### link

```
{ asset_path, from, to, replace_existing?=false, expected_fingerprint, dry_run?, save? }
→ { from, to, changed, broken_links:[{from,to}], fingerprint }
```

`from` must resolve to an output pin and `to` to an input pin (`PIN_DIRECTION`, never swapped);
hidden, orphaned or `bNotConnectable` pins are `PIN_NOT_CONNECTABLE`. An existing identical link is
a no-op (`changed:0`, nothing dirtied). `DISALLOW` is `INVALID_CONNECTION` with the schema message.
`BREAK_OTHERS_*` without `replace_existing:true` is `LINK_WOULD_REPLACE` with the links that would
break; with it, those links are broken by the schema and returned in `broken_links`. Before
`TryCreateConnection`, `RemapPinsDelegate` captures old→new pin pairs on both nodes and package
dirty flags are snapshotted; after the call the mapped endpoints are verified connected and
reported at their current addresses. Any reconstruction/removal mismatch restores the full graph
via the transaction-undo rollback (`GEditor->UndoTransaction(false)` + dirty flags), restoring pin
topology/order/data as well as links (`READBACK_MISMATCH`). A test-only fault point triggers after
an actual reconstruction (a test-side configured `CONodeSwitch` connection) and proves the full
graph and dirty state are restored. The rewiring regression uses a real scalar input
(`Overlay Material` on a component) or a single-output node; the array `Components` pin does not
exercise replacement.

### set_node_props

```
{ asset_path, node, props?:{path: value}, pin_names?:{pin: text}, expected_fingerprint, dry_run?, save? }
→ { node, props:[{path, value, adjusted}], pin_names:[{pin, editable_name}], changed, fingerprint }
```

- At least one of `props`/`pin_names` (`INVALID_FIELD`). Caps: 50 props, 20 pin names
  (`LIMIT_EXCEEDED`).
- `props` paths resolve on the node's own struct/array/object members and **stop at UObject
  reference boundaries** (local restricted resolver; no `ParentObject.Something` cross-asset hop).
  Every property in the chain must be `CPF_Edit` and not `EditConst/Deprecated/Transient`, and
  `Node->CanEditChange(Root)` must allow it (`PROPERTY_NOT_EDITABLE`); unknown is
  `PROPERTY_NOT_FOUND`. Structural fields `ParentObject`, `ParentObjectGroupId`, `bIsBase`,
  `Identifier` are refused (`PROPERTY_NOT_EDITABLE`) even when flagged EditAnywhere. Every
  `FProperty` chain link is validated before any write.
- Safe-type predicate before staging: refuse `CPF_InstancedReference` object properties, weak /
  interface / delegate / class properties, and any struct/array/map that recursively reaches them
  (they create/retire UObjects or are not importable). Non-instanced `FObjectProperty` and
  `FSoftObjectProperty` leaves are allowed only after the exact target object/package is resolved
  quietly and its class checked against the declared property class (`ASSET_NOT_FOUND`/
  `INVALID_VALUE` before any handler runs; soft reference validation may load an existing package
  but never mutates). Values parse with `FCortexSerializer::JsonToProperty` into an
  `InitializeValue`-ed, properly destroyed scratch buffer (any warning is `INVALID_PROPERTY_VALUE`);
  numeric values outside `ClampMin`/`ClampMax` metadata are refused before any write.
- `pin_names` keys are exposed pin names of that node; the pin must answer `CanRenamePin`
  (`PIN_NOT_RENAMEABLE`); text length must be below `NAME_SIZE` (`INVALID_VALUE`), and a `Name` pin
  linked to a StaticString is refused (`NAME_DRIVEN_BY_PIN`). Applied with `SetPinEditableName`.
  Group `GroupName`/`Name` pin changes follow the canonical group-rename path above (same-CO
  affected roots `Modify()`+snapshot for undo/readback, cross-asset refused `CROSS_ASSET_EDIT`);
  affected root node names are returned (`affected_nodes`).
- Apply mirrors the Details panel: snapshot package dirty state, `PreEditChange(...)`, copy,
  `FPropertyChangedChainEvent(ValueSet)` + `PostEditChangeChainProperty` per entry; the node's own
  handler decides whether to reconstruct, and `RemapPinsDelegate` captures pin identity so
  `pin_names` response addresses are current. Cortex never forces `ReconstructNode`. Readback
  reports each final value; `adjusted:true` marks a value the node changed in its edit handler.
  Any readback, pin-remap or save failure restores the full graph via transaction undo
  (`GEditor->UndoTransaction(false)` + restored dirty flags) before returning `READBACK_MISMATCH`/
  `SAVE_FAILED`; an `EnumParameter.Values` edit that reconstructs pins is covered by the fault
  regression.

### compile

```
{ asset_path }
→ { job_id, kind:"compile", status:"queued"|"running"|"succeeded"|"failed",
    object, root_object, reused?, result? (only when already terminal) }
```

Returns before the compile finishes. Refusals: Mutable inactive (`NOT_AVAILABLE`); a cycle or
invalid parent chain (null root) is `PARENT_GRAPH_INVALID`; the root is already compiling
(`IsCompiling`): if a Cortex compile
job owns it, the existing `job_id` is returned with `reused:true`, otherwise
`COMPILE_IN_PROGRESS`; an active update/bake on the root or its instances is `JOB_IN_PROGRESS`
with `details.job_id`. The job is registered before `EnqueueCompileRequest`; the response reports
the post-call status (and `result` when already terminal).

`get_job` result for compile:

```
{ compile_result:"success"|"warnings"|"errors"|"request_failed", compiled,
  error_count, warning_count, diagnostics:[{severity:"error"|"warning", message}],
  diagnostics_total, diagnostics_preview_truncated }
```

`succeeded` for `success`/`warnings`; `failed` for `errors`/`request_failed`. All compile
diagnostics are stored on the job; the summary embeds a preview capped at 20 entries × 400 chars
with `diagnostics_total`/`diagnostics_preview_truncated`, and the complete list is retrieved with
`field="diagnostics"` paging. Acceptance 4 is a
graph without a base Object node: `compile` answers `queued`/`running` in the same frame, and
polling ends `failed` with diagnostics containing "No base object node found".

### get_job

```
{ job_id, field?, offset?=0, limit?=50 (1..200) }
→ summary: { job_id, kind, status:"queued"|"running"|"succeeded"|"failed", target,
    elapsed_seconds, result? (scalar fields + counts + a bounded compile diagnostics preview),
    fields?: {diagnostics?:n, saved_packages?:n, applied?:n, ignored?:n, components?:n} }
→ field page: { job_id, kind, status, field, items:[...], total, offset, limit,
    returned_count, has_more, next_offset }
```

Without `field`, `get_job` returns the scalar result and counts only, plus the first compile
diagnostics page (capped so the object always fits MCP's 40,000-char formatter limit, which cannot
trim nested arrays). Any terminal list (`diagnostics`, `saved_packages`, `applied`, `ignored`,
`components`) is retrieved completely by paging with `field`, `offset`, `limit`; the native page
schema (`items`, totals, continuation) is complete-or-refuse via `NATIVE_LIMIT_COMMANDS`, so no list
is silently truncated and every written package remains discoverable. A Python unit test asserts
summary bounds and field-paging continuation for oversized jobs. Unknown ids (including after an
editor restart) are `JOB_NOT_FOUND`.

## Job registry

- Owned by the command handler (module lifetime), game thread only. Job id
  `FGuid::NewGuid()` as lowercase hyphenated text.
- Admission is coordinated by the resolved owning/root CO from Cortex's guarded parent walk
  (`ParentObject` reflection + base-node check + cycle detection; never `GetRootObject` on an
  unvalidated chain; corrupt chain → `PARENT_GRAPH_INVALID`):
  - `compile`: one active Cortex compile per root; a second compile returns the active `job_id`
    with `reused:true`; an active update/bake on the root or any of its instances, or engine
    `IsCompiling(root)`, returns `COMPILE_IN_PROGRESS` or `JOB_IN_PROGRESS`.
  - `update_instance`: rejects an active compile/bake on the owning root (`JOB_IN_PROGRESS`/
    `COMPILE_IN_PROGRESS`) and an active update/bake on the same instance; updates of different
    instances of the same root may run concurrently. Checks happen before any `parameters` write.
  - `bake`: one active bake globally; rejects any active compile/update/bake for its root or
    instance (`JOB_IN_PROGRESS`, `details.job_id`).
  Admission inserts the job **before** invoking the engine API (callbacks can fire inline) and the
  first response reports the post-call status, including `result` if already terminal.
- Each job holds `TStrongObjectPtr` to its rooted targets (root object; instance; bake clone) while
  active, because `FCompilationRequest` and update contexts hold weak pointers and `CompleteRequest`
  forces GC. Compile jobs also hold the `TSharedRef<FCompilationRequest>`; bake jobs hold the
  `FUpdateContextPrivate`/clone and compile request through their phases.
- Engine callbacks bind weakly (`CreateSP` on the shared job for compile; `AddSP` for the update
  multicast delegate). No new `UCLASS`/dynamic delegate listener is created: bake calls the exported
  lower-level `BakeCustomizableObjectInstance` synchronously inside the update callback it already
  owns. On completion the job stores the bounded result JSON and releases all strong references.
- The registry keeps the 32 most recent terminal jobs (oldest evicted). The command handler
  destructor clears the registry, releasing strong references; weak callbacks become inert. The
  Core command registry retains the handler shared pointer and exposes no unregister
  (`ICortexCommandRegistry.h:12-29`; `CortexCommandRouter.cpp:504-511`), so `ShutdownModule` cannot
  drop the handler or clear the registry; like other Cortex domain modules this editor module is
  not independently unloadable during a live editor. This lifecycle limit is recorded as TD-CO-010
  rather than claiming unload safety. No deferred transport responses exist, so `routers.py`
  `_dispatch_timeout` needs no entry.

## Fingerprint

`MakeObjectAssetFingerprint(CO, ContentCrc)`; `ContentCrc` = `FCrc::StrCrc32` of a canonical text
of the graph: per node in order its name, class path, GUID, node position (`NodePosX`,
`NodePosY`), exposed pins (name, direction, category, subcategory, container, hidden, orphaned,
not-connectable, editable name, linked addresses) and the export text of every top-level editable
property. The fingerprint covers exactly what reads report and mutators change.

## Error codes

Shared (`CortexErrorCodes`): `ASSET_NOT_FOUND`, `INSTANCE_NOT_FOUND`, `GRAPH_NOT_FOUND`,
`NODE_NOT_FOUND`, `PIN_NOT_FOUND`, `PARAMETER_NOT_FOUND`, `PROPERTY_NOT_FOUND`,
`PROPERTY_NOT_EDITABLE`, `INVALID_PROPERTY_VALUE`, `INVALID_FIELD`, `INVALID_VALUE`,
`INVALID_OPERATION`, `UNSUPPORTED_OPERATION`, `INVALID_CONNECTION`, `CLASS_NOT_FOUND`,
`AMBIGUOUS_CLASS`, `STALE_PRECONDITION`, `READBACK_MISMATCH`, `SAVE_FAILED`, `LIMIT_EXCEEDED`,
`NOT_AVAILABLE`, `JOB_NOT_FOUND`.
Domain (`CortexCustomizableObjectErrorCodes`): `OBJECT_NOT_COMPILED`, `INVALID_OPTION`,
`COMPILE_IN_PROGRESS`, `JOB_IN_PROGRESS`, `PIN_DIRECTION`, `PIN_NOT_CONNECTABLE`,
`PIN_NOT_RENAMEABLE`, `LINK_WOULD_REPLACE`, `SAVE_REQUIRED`, `CLASS_REQUIRES_CONFIGURATION`,
`NAME_DRIVEN_BY_PIN`, `CROSS_ASSET_EDIT`, `PARENT_GRAPH_INVALID`.

## Risks and limitations

- **Internal API stability.** `Internal` headers are not a stable API; `FCompilationRequest`,
  `GetCompilationOptions` and the private-module interface can change between engine versions.
  Only UE 5.8 is verified. The include-path approach follows the `CortexAnimation` precedent.
- **Reflection on private node classes.** `bIsBase`, `GroupName`, `GroupType`, `ParameterName`
  are read by name; a rename surfaces as a test failure, not silent wrong data (lookups fail loudly).
- **Text-only diagnostics.** The compiler drops node context when copying messages; diagnostics
  name no node. Documented, not implied.
- **Engine log output in tests.** Without an open CO editor, compile messages mirror to the output
  log at Warning/Error (`FMessageLog` → `FMsg::Logf`), including the summary "finished compiling with
  N warnings and M errors". Failure tests declare them with `AddExpectedMessage(..., Warning)` /
  `AddExpectedError`; nothing is suppressed globally.
- **Headless execution.** Mutable has no NullRHI checks in source, but generated meshes and bake
  are unverified under `-NullRHI`. If update/bake fail only for rendering reasons, `RunTests.ps1`
  adds `CustomizableObject` to the rendering-required suites (parent repo), as for UMG/Replay.
- **Fixture shape.** No Mutable content ships with the engine or project. The fixture is built by
  the domain's own commands from `/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple`; the exact
  mesh wiring is confirmed in the first instance red step (see implementation guide).
- **Bake orchestration.** Stock `UCustomizableObjectInstance::Bake` has an engine-wide latch that is
  never cleared after a failed compile (`CustomizableObjectInstanceBakingUtils.cpp:354-410`,
  `CustomizableObjectInstanceBaker.cpp:61-73`), so Cortex owns the compile → bake-update →
  `BakeCustomizableObjectInstance` phases. `MutableTools/Internal` `PrepareUnrealCompression` /
  `UnrealPixelFormatFunc` are internal APIs; only UE 5.8 verified. A bake failure preserves any
  packages Mutable already wrote, reported in `saved_packages`. Existing packages at the target
  path are reused/rewritten; `reused_file` is reported rather than adding an overwrite guard the
  engine does not support.
- **Module lifecycle.** Domain modules share one Core router/registry without an unregister API;
  module shutdown clears jobs but cannot remove the registered handler. This matches existing
  modules; no independent module unload while the editor runs.
- **Headless test fixture.** The fixture's component uses `ReferenceSkeletalMesh` and group
  parameters; an update can resolve to Mutable's passthrough reference mesh, so the update test
  asserts a successful update and non-null component mesh without claiming new mesh synthesis.
  Whether update/bake compile/resources work under `-NullRHI` is confirmed by the red/green tests;
  if only rendering causes failure, `RunTests.ps1` gains a rendering-required entry.
- **Compile artefacts.** Compiles write Mutable derived data under `Saved/`; tests leave those files
  (temp assets are garbage-collected, the folder is engine-managed).
- **Toolkit lint.** `cortex-toolkit/tests/test_cortex_tool_names.py` matches
  `([a-z][a-z0-9]*)_cmd` and qualified names with the same single-token domain group, so
  `customizable_object_cmd` and `customizable_object.<command>` would be silently unchecked; the
  toolkit PR widens every domain-token regex (`ROUTER_OPEN`, `ROUTER_NAME`, `ROUTED_PROSE`,
  `SPLIT_BACKTICK`, `QUALIFIED`, `OLD_DOMAIN_PREFIX`) to `[a-z][a-z0-9_]*` and adds tests for valid
  and invalid commands/params in both router and qualified forms, running with
  `CORTEX_PLUGIN_REF` set to the pinned plugin SHA.
- Jobs are in-memory; an editor restart loses them (`JOB_NOT_FOUND`). Auto-compile features may
  start a compile first; `compile` then answers `COMPILE_IN_PROGRESS` honestly.

## Verification plan

- `Cortex.CustomizableObject.Registration.*`: module loads, eleven commands with exact params.
- Graph: acceptance 3 two-node read; `#k` numbering; add/link/set_node_props with guards, dry-run,
  undo and save; rewiring refusal; template-configuration refusal (`CONodeSwitch`); post-mutation
  transaction-undo rollback including after a real reconstruction (pin topology/order/data/links and
  dirty state restored); pin-remap identity; group rename same-CO state updates/undo and cross-asset
  refusal; soft/object reference validation; restricted property paths; corrupt parent chain
  refusal (`PARENT_GRAPH_INVALID`) without traversal crash.
- Compile: acceptance 4 handle-then-poll failure with diagnostics; success on the fixture;
  duplicate compile; root-level admission conflict.
- Instances: acceptance 1 parameter listing on the compiled fixture; acceptance 2 invalid option
  reported by `set_parameter` refusal and by `update_instance` (supplied-map `ignored`; stale stored
  descriptor refuses with `details.ignored`; seeded after compile); state-forced fixture requires
  stored vs effective values differ in terminal update and `get_instance`; update job/result
  semantics (`committed_changed`, optimized committed match vs superseded, relevancy availability);
  inline-completion response; admission conflicts; parameter/option paging.
- Bake: `SAVE_REQUIRED` (absent/false) and dry-run without save; invalid `base_name`/path upfront;
  real bake via Cortex orchestration reporting written packages and cleanup; failed compile bake
  followed by a successful bake on another instance (proves no latch leak); concurrent bake refusal.
- MCP: native pagination for `list_instances`/`get_instance`/`get_graph`/`get_job` field pages with
  complete-or-refuse escape hatches; Python domain registration/fallback/docstring tests including
  `--from-fixture --check` generated from the fixture.
- Docs: plugin README; parent `docs/systems/cortex-customizable-object.md`, `INDEX.md`,
  `python-mcp.md`, `CLAUDE.md`, `TESTING.md`, `.cortex/domains/customizable-object.md`,
  tech-debt, `docs/verification/...` report; toolkit skill/resources/template/setup/README/lint/
  manifests/surface fixture (same candidate `CORTEX_PLUGIN_REF`, later merge SHA).
- Live editor check through `customizable_object_cmd`: build fixture → two-node `get_graph`
  round trip → failed compile poll → fixture compile → `get_instance` → `update_instance` with
  invalid option → bake with `save:true`; zero warnings; Clang gate on new `.cpp` files; separate
  plugin/toolkit patch release commits and issue-label cleanup.
