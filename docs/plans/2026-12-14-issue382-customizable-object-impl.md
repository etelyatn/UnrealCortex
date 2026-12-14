# Issue 382: Cortex CustomizableObject — implementation

Design: `docs/plans/2026-12-14-issue382-customizable-object-design.md`.

## Engine path in one paragraph

Read the graph from `UCustomizableObject::GetPrivate()->GetSource()`; create nodes by replaying the
`FCustomizableObjectSchemaAction_NewNode` lifecycle on a reflected class whose fresh template passes
a pin sanity check (classes needing menu-supplied template configuration are refused); link through
the graph schema's `CanCreateConnection`/`TryCreateConnection`; edit nodes through a restricted
reflected property resolver and the node base's editable-pin-name virtuals; compile with an
`FCompilationRequest` enqueued on `ICustomizableObjectEditorModulePrivate` (the `MutableValidation`
path, which returns diagnostics); read and write instance parameters through the public
`UCustomizableObject` / `UCustomizableObjectInstance` API after Cortex-side validation; update by
building an `FUpdateContextPrivate` with `bForce=true` and `EnqueueUpdateSkeletalMesh` (the same
call the public `UpdateSkeletalMeshAsyncResult` makes, with forced regeneration); bake with Cortex's
own compile → bake-update → `BakeCustomizableObjectInstance` orchestration (never stock
`UCustomizableObjectInstance::Bake`, whose engine-wide latch leaks after a failed compile).
Compile, update and bake are jobs polled with `get_job`. No `Private/MuCOE/Nodes/*` header is
included; the four Mutable `Internal` folders are private include paths.

## Files

Paths are relative to `Plugins/UnrealCortex/` unless marked parent or toolkit.

| Area | Change |
|---|---|
| `Source/CortexCustomizableObject/CortexCustomizableObject.Build.cs` | Public `Core`, `CortexCore`; private `CoreUObject`, `Engine`, `UnrealEd`, `Json`, `JsonUtilities`, `AssetRegistry`, `AssetTools`, `DerivedDataCache`, `MutableRuntime`, `MutableTools`, `CustomizableObject`, `CustomizableObjectEditor`. `PrivateIncludePaths` for `EngineDirectory/Plugins/Mutable/Source/{MutableRuntime,MutableTools,CustomizableObject,CustomizableObjectEditor}/Internal` with a comment citing the UBT scope rule and the `CortexAnimation` precedent. |
| `Public/CortexCustomizableObjectModule.h`, `Private/CortexCustomizableObjectModule.cpp` | `LogCortexCustomizableObject`; `RegisterDomain(TEXT("customizable_object"), TEXT("Cortex CustomizableObject"), TEXT("1.0.0"), MakeShared<FCortexCustomizableObjectCommandHandler>())`; shutdown clears the job registry and releases strong references. |
| `Private/CortexCustomizableObjectErrorCodes.h` | Domain codes from the design (`OBJECT_NOT_COMPILED`, `INVALID_OPTION`, `COMPILE_IN_PROGRESS`, `JOB_IN_PROGRESS`, `PIN_DIRECTION`, `PIN_NOT_CONNECTABLE`, `PIN_NOT_RENAMEABLE`, `LINK_WOULD_REPLACE`, `SAVE_REQUIRED`, `CLASS_REQUIRES_CONFIGURATION`, `NAME_DRIVEN_BY_PIN`, `CROSS_ASSET_EDIT`, `PARENT_GRAPH_INVALID`). |
| `Private/CortexCustomizableObjectCommandHandler.h/.cpp` | Eleven commands, `FCortexCommandInfo` declarations (bake `save` optional with literal-true rule in its description; graph mutators require `expected_fingerprint`; native pagination params on list/get_instance/get_graph), if-chain dispatch, owns `FCortexCOJobRegistry`. |
| `Private/Operations/CortexCOAsset.h/.cpp` | Load CO/instance (`FCortexEditorUtils::FindAssetObject`, no load warnings), graph access, fingerprint + guard, save, `FScopedTransaction` helpers, transaction-undo rollback (`GEditor->UndoTransaction(false)` + saved package dirty flags via `UPackage::SetDirtyFlag`), guarded parent-chain walk (`ParentObject` reflection + base-node check + cycle detection → `PARENT_GRAPH_INVALID`). |
| `Private/Operations/CortexCOAddress.h/.cpp` | Exposed pin names (`#k`), node/pin/address resolution, near-match candidates, temporary `RemapPinsDelegate` capture and old→new pin mapping. Pure over `UEdGraph`. |
| `Private/Operations/CortexCOPropertyPath.h/.cpp` | Restricted node property path resolver (struct/array members only, stops at UObject references), structural-field denylist, safe-type predicate, exact object/soft-reference validation, clamp metadata check, scratch-value staging. |
| `Private/Operations/CortexCOGraphReadOps.h/.cpp` | `get_graph` (native `limit`/`offset` page, canonical content text for the CRC, node JSON shared with `add_node`). |
| `Private/Operations/CortexCOGraphAuthorOps.h/.cpp` | `add_node` (class resolution/template sanity, node lifecycle, group wiring, rollback), `link` (pin remap + readback, transaction-undo rollback including reconstructed pins), `set_node_props` (safe property/pin edits, canonical group rename, transaction-undo rollback, save). |
| `Private/Operations/CortexCOJobs.h/.cpp` | `FCortexCOJob`, `FCortexCOJobRegistry` (guarded root/instance/global bake admission, publish-before-engine, 32-job retention), scalar summary + `field` paged results for `get_job`. |
| `Private/Operations/CortexCOCompileOps.h/.cpp` | `compile` enqueue + completion mapping. |
| `Private/Operations/CortexCOInstanceOps.h/.cpp` | `list_instances`, `get_instance` (native parameter/option paging, stored/effective values), parameter codec/validator/applier shared by `set_parameter` and `update_instance`, stored-descriptor scan/refusal, update job (`FUpdateContextPrivate` forced context, expected/committed hash tracking). |
| `Private/Operations/CortexCOBakeOps.h/.cpp` | `bake` validation, own compose orchestration (`FCompilationRequest` with HighQuality texture compression, `PrepareUnrealCompression`, `FUpdateContextPrivate` with `bBake=true`, `BakeCustomizableObjectInstance`, partial package report, clone cleanup). No UCLASS listener. |
| `Private/Tests/CortexCOTestUtils.h` | Namespace `CortexCOTest`: temp folder `/Game/Temp/CortexCustomizableObjectTest_<guid12>`, CO creation through `UFactory*` virtual `FactoryCreateNew`, instance creation, handler `Run`, graph read/paging, pin lookup, fixture builder, latent job polling helper, full cleanup (unregister assets, mark garbage, delete saved files/folders). |
| `Private/Tests/CortexCO{Registration,Address,GraphRead,GraphAuthor,Compile,Instance,Update,Bake}Test.cpp` | `Cortex.CustomizableObject.*` suites. |
| `UnrealCortex.uplugin` | Module entry, `{"Name":"Mutable","Enabled":true}`; release bump in the last step. |
| `MCP/src/cortex_mcp/capabilities.py` | `customizable_object` in `CORE_DOMAINS`; `_COMPOSITE_HINTS` entry (read with get_graph, pass fingerprint, addresses are `Node.Pin[#k]`, compile/update/bake return `job_id` → poll `get_job`, bake needs `save:true`). |
| `MCP/src/cortex_mcp/tools/routers.py` | Add `("customizable_object", "list_instances")`, `("customizable_object", "get_instance")`, `("customizable_object", "get_graph")`, `("customizable_object", "get_job")` to `NATIVE_LIMIT_COMMANDS` (native pagination/page schema authoritative; `get_job` uses `field` + `offset`/`limit`). |
| `MCP/src/cortex_mcp/_fallback_generated.py`, `MCP/tests/fixtures/capabilities_cache_full.json` | Copy only the new domain entry from the live cache into the curated fixture, then regenerate the fallback **from the fixture** (`--from-fixture`). |
| `MCP/tests/test_customizable_object_domain.py` | Core domain, fallback command/params, router docstring, native pagination params (`get_graph` node/pin, `get_instance` parameter/option, `get_job` field pages), and an oversized job summary/field-page test (mirror `test_metasound_domain.py`). |
| `docs/plans/2026-12-14-issue382-customizable-object-{design,impl}.md` | This record. |
| `README.md` | Domain row/summary; status line on release. |
| Parent: `docs/systems/cortex-customizable-object.md`, `docs/systems/INDEX.md`, `docs/systems/python-mcp.md`, `docs/tech-debt/cortex-customizable-object-tech-debt.md`, `CLAUDE.md` (module list, `Cortex.CustomizableObject+`, routing row), `TESTING.md`, `.cortex/domains/customizable-object.md`, `docs/verification/cortex-customizable-object-verification.md`, `cli/Testing/RunTests.ps1` only if rendering is required | Separate parent commit. |
| Toolkit (separate PR) | `skills/cortex-customizable-object/SKILL.md`, `resources/customizable-object-development.md`, `resources/mcp-tool-reference.md`, `resources/mcp-architecture.md`, `templates/domains/customizable-object.md`, `templates/context-block.md`, `skills/cortex-setup/SKILL.md`, `README.md`, `tests/test-skill-taxonomy.sh`, `tests/test_cortex_tool_names.py` (all underscored domain-token regexes widened + valid/invalid router and qualified cases), `.codex-plugin/plugin.json` longDescription, identical version bump in `package.json`, `.claude-plugin/plugin.json`, `.claude-plugin/marketplace.json` (both fields), `.codex-plugin/plugin.json`, `.cursor-plugin/plugin.json`, re-pinned `tests/fixtures/cortex-mcp-surface.json`. |

## Global constraints

- Game thread only (the router already dispatches there); jobs and engine callbacks run there too.
- Never call an engine setter, getter or default getter with input that makes it log, `ensure` or
  `check`: validate existence, type, compile state, option, name length and references first (zero
  warnings).
- Reads never dirty, compile, reconstruct or create builders. `dry_run` performs full validation
  (including transient template sanity for `add_node`, scratch staging for `set_node_props`, and
  path/base-name validation for `bake`) without mutating, dirtying, saving or loading new assets into
  the graph.
- Graph mutators: required `expected_fingerprint` (missing is router `INVALID_FIELD`; stale/missing
  CRC is `STALE_PRECONDITION` with `current_fingerprint`), one `FScopedTransaction` with `Modify()`
  on graph and every affected node before the first change, transaction-undo rollback on any refusal
  after mutation begins (snapshot package dirty flags, let transaction end, `GEditor->UndoTransaction(false)`,
  restore dirty flags with `UPackage::SetDirtyFlag`; never rely on `Cancel()` to revert),
  `Graph->NotifyGraphChanged()`, `save` default false with `SAVE_NoError`, readback before answering.
- Pin identity: raw `UEdGraphPin*` are never held across a call that can reconstruct a node; register
  a temporary `RemapPinsDelegate` capture, map endpoints old→new (compose transitive maps), re-resolve
  current addresses, and use transaction-undo rollback if an endpoint is orphaned/removed.
- Node classes: only self-initializing classes are accepted; a fresh template must produce pins with
  non-empty categories. Classes requiring menu-supplied template configuration (`CONodeSwitch`) are
  refused `CLASS_REQUIRES_CONFIGURATION` before mutation (including dry-run).
- Property edits: restricted path resolver (no UObject hops), structural-field denylist, safe-type
  predicate, exact object/soft-reference validation, scratch import before live copy. Group rename
  is canonical across `props.GroupName` and `pin_names.Name`: same-CO affected roots are `Modify()`ed
  and snapshotted; cross-asset or StaticString-driven names are refused.
- Instance writes share one validator/applier (`FCortexCOParameterWriter`): `set_parameter` turns a
  validation failure into an error (and records the rejected attempt transiently for the next
  update), `update_instance` turns supplied-map failures and recorded rejections into `ignored`
  rows and validates a staged descriptor copy before any live mutation/save; any remaining stored
  invalid entry refuses the update with the error plus `details.ignored` and no job. Stored vs
  effective values come from `Descriptor` vs `CommittedDescriptor`.
- Jobs: admission keyed by guarded owning/root CO plus global bake exclusivity; job inserted and
  result inputs published before calling engine APIs; first response reports post-call status
  (including `result` if terminal); strong targets only while active; callbacks bind weakly
  (`CreateSP`/`AddSP`); 32 terminal jobs retained; `get_job` summary stays under MCP's 40k limit
  and every list is retrievable by `field` paging.
- Root lookup: never call `ICustomizableObjectEditorModule::GetRootObject` on an unvalidated
  parent chain (`GraphTraversal.cpp:345-355` dereferences a missing parent base node); use the
  guarded walk for admission, compile, update, bake and group rename. A root CO with no base node
  still reaches compile to produce its normal diagnostics; a child whose parent lacks a base node
  returns `PARENT_GRAPH_INVALID`.
- Bake runs only with literal `save:true` (unless `dry_run:true`), validates output path and
  `base_name` before compile, and reports partial written packages on failure.
- No `LogTemp`; no game headers; optional JSON via `TryGet*Field`; test helper names prefixed
  (`CortexCOTest::`) to avoid unity collisions; test paths are siblings, never nested under an
  existing leaf.

## Helper design (exact APIs)

- **Graph access:** `UEdGraph* Graph = CO->GetPrivate()->GetSource();` (null → `GRAPH_NOT_FOUND`).
- **Guarded root walk:** for a CO, find the base Object node via reflected `bIsBase`; if absent,
  treat the CO as its own root for compile only (compiler reports diagnostics) and return
  `PARENT_GRAPH_INVALID` for child traversal; read `ParentObject` via reflected `FObjectProperty`;
  walk until null, checking every CO has a base node and no cycle; return the root CO or
  `PARENT_GRAPH_INVALID`.
- **Reflected classes:** `FindObject<UClass>(nullptr, TEXT("/Script/CustomizableObjectEditor.CustomizableObjectNodeObject"))`,
  `...NodeObjectGroup`, `...NodeParameter`, `...NodeObjectChild`, `...NodeObject`; resolved per call,
  a null class is an internal error naming the path.
- **Reflected fields:** `FindFProperty<FBoolProperty>(ObjectClass, TEXT("bIsBase"))`,
  `FEnumProperty "GroupType"` (name via `UEnum::GetNameStringByValue`), `FStrProperty "GroupName"`.
- **Exposed pin names:** walk `Node->Pins`; literal name set (case-insensitive) of all pins; emit the
  bare `PinName` for the first occurrence of an FName; for later occurrences try `Name#1`, `Name#2`, …
  (with the original pin name's case) until unique against literals and already emitted names.
  Unit-testable over a hand-built `UEdGraphNode` with `Mesh`, `Mesh`, `mesh`, `Mesh#1`.
- **Pin remap capture:** for each affected node, bind `Node->RemapPinsDelegate.AddLambda` before the
  engine call to append old→new pairs; after the call compose pairs transitively and map the pre-call
  `UEdGraphPin*` endpoints; remove the lambda handle in a scope guard. On missing mapped endpoint
  return `READBACK_MISMATCH` and roll back via transaction undo + dirty-flag restore (restores
  full pin topology/order/data/links through `UEdGraphNode::Serialize`).
- **Node creation:** validate class is non-abstract/non-deprecated/newer-version and CDO
  `IsCompatibleWithGraph(Graph)`; instantiate a transient template, run the `CreateNode` lifecycle
  (`BeginConstruct`, `PostBackwardsCompatibleFixup`, `ReconstructNode`), and verify every pin has a
  non-empty category (otherwise `CLASS_REQUIRES_CONFIGURATION`); actual creation uses
  `DuplicateObject<UEdGraphNode>(Template, Graph)`, `SetFlags(RF_Transactional)`,
  `Graph->AddNode(Node, true, false)`,   `CreateNewGuid`, `PostPlacedNewNode`, lifecycle, position,
  template marked garbage. On a late failure roll back via transaction undo + dirty-flag restore
  (the added node and any reconstructions disappear with the undo).
- **Class resolution:** `GetDerivedClasses(UCustomizableObjectNode::StaticClass(), Classes, true)`,
  filter abstract/deprecated/newer-version, `GetDefault` CDO `IsCompatibleWithGraph(Graph)` and
  `!IsDeprecated()`; unknown `CLASS_NOT_FOUND` with candidates, ambiguous `AMBIGUOUS_CLASS`, template
  needing configuration `CLASS_REQUIRES_CONFIGURATION`.
- **Restricted property path:** walk `UStruct` properties by name (support `Member`, `Member[i]`,
  nested structs/arrays); never follow `FObjectProperty` hops; enforce `CPF_Edit` and not
  `EditConst|Deprecated|Transient` on every chain link; `Node->CanEditChange(Root)` must allow it;
  deny `ParentObject`, `ParentObjectGroupId`, `bIsBase`, `Identifier`.
- **Safe-type / reference predicate:** refuse `CPF_InstancedReference`, weak/interface/delegate/class
  properties and any struct/container reaching them recursively; for allowed non-instanced
  `FObjectProperty` / `FSoftObjectProperty` leaves, validate the JSON path resolves to an existing
  object under an existing package (guarded `FindPackage`/`StaticFindObject`/`LoadObject`, no
  SkipPackage warning) whose class `IsChildOf` the declared property class
  (`ASSET_NOT_FOUND`/`INVALID_VALUE`).
- **Property staging/apply:** `Property->InitializeValue(Scratch)` in a scope guard calling
  `DestroyValue`; `FCortexSerializer::JsonToProperty` into scratch (warnings →
  `INVALID_PROPERTY_VALUE`); clamp metadata check; snapshot live old values + package dirty flags;
  apply via `FEditPropertyChain` + `PreEditChange` + copy + `FPropertyChangedChainEvent` +
  `PostEditChangeChainProperty`; readback with `FCortexSerializer::PropertyToJson`; restore on late
  failure. `pin_names` use exposed pin lookup, `CanRenamePin`, `NAME_SIZE` bound, unlinked `Name`
  pin check, `SetPinEditableName`. Group `GroupName` canonical path resolves affected root nodes
  through the group's output pin chain (same package only), snapshots/`Modify()`s their `States`,
  calls the handler, and restores all on failure.
- **Compile:** design § Compile; `CallbackNative = FCompileNativeDelegate::CreateSP(Job, &FCortexCOJob::OnCompiled)`;
  job inserted before `EnqueueCompileRequest`; completion reads
  `Request->GetCompilationResult()`, `Request->Errors`, `Request->Warnings`, `Params.bRequestFailed`,
  `Params.bCompiled`.
- **Parameters:** type via `GetParameterTypeByName`; enum options via
  `GetEnumParameterNumValues/GetEnumParameterValue`; enum default via
  `FindIntParameterValueName(FindParameter(Name), GetEnumParameterDefaultValue(Name))`; setters
  `SetBoolParameterSelectedOption`, `SetEnumParameterSelectedOption`,
  `SetFloatParameterSelectedOption`, `SetColorParameterSelectedOption`,
  `SetTextureParameterSelectedOption`, `SetSkeletalMeshParameterSelectedOption`,
  `SetMaterialParameterSelectedOption` with matching getters for readback; asset values use the
  guarded existence/class check. Stored values from `Descriptor`; effective values from
  `GetPrivate()->CommittedDescriptor` when `CommittedDescriptorHash` is valid. Enum/bool state
  overrides therefore show `effective_value != value`.
- **Update:** stage on a descriptor copy first: validate supplied parameters, apply valid ones to the
  copy, validate the staged descriptor; any remaining stored invalid entry refuses with
  `details.ignored` and no live mutation/save/job. Recorded `set_parameter` rejections are reported
  in `ignored` and cleared. Only then apply valid supplied entries to the live instance in one
  transaction (with undo rollback on save failure). Copy the live descriptor (after staged apply),
  call
  `CO->GetPrivate()->ApplyStateForcedValuesToParameters(Copy)`, compute
  `FDescriptorHash ExpectedCapturedHash(Copy)` and record pre-update `CommittedDescriptorHash`.
  Build `TSharedRef<FUpdateContextPrivate> Context = MakeShared<FUpdateContextPrivate>();` with
  `Instance`, `bIsHighPriority=true`, `bForce=true`, `UpdateNativeCallback.AddSP(Job,
  &FCortexCOJob::OnUpdated)`; insert/publish job, then `EnqueueUpdateSkeletalMesh(Context)`.
  `bForce=true` bypasses enqueue-time optimization, but the engine rechecks captured vs committed
  hashes when starting the update (`CustomizableObjectSystem.cpp:3562-3579`): classify
  `Success`/`Warning` as succeeded with `committed_changed = (PreCommittedHash !=
  PostCommittedHash)`; classify `ErrorOptimized` as succeeded + `already_current:true` only when
  `ExpectedCapturedHash == CommittedDescriptorHash`, else failed + `superseded:true`. Read
  `CommittedDescriptor` for effective values and `IsParameterRelevant` only when
  `GetBuildParameterRelevancy()` is true.
- **Bake:** resolve root via guarded walk; `FCompilationRequest` with `Options = GetCompilationOptions(*Root)` and
  `Options.TextureCompression = HighQuality` (skip when `ModelResources->bCompiledWithHDTextureCompression`
  and out-of-date false), callback drives phase 2; `PrepareUnrealCompression()`;
  `TSharedRef<FUpdateContextPrivate> Context` with clone, `bForce=true`, `bBake=true`,
  `bIsHighPriority=true`, `PixelFormatOverride=UnrealPixelFormatFunc`, callback `AddSP(Job, ...)`,
  `EnqueueUpdateSkeletalMesh(Context)`; on valid update with `SkeletalMeshStatus == Success`, call
  `BakeCustomizableObjectInstance(*Clone, Config, true, SavedPackages)` synchronously and convert
  the map to `saved_packages` (including partial packages on failure). Clone marked garbage when
  done. No `UCustomizableObjectInstance::Bake`, no global latch, no new UCLASS.

## Test fixture

`CortexCOTest::CreateObject(Folder, Name)` creates the package and calls `FactoryCreateNew` through
a `UFactory*` base pointer (the concrete override is `MinimalAPI` and not exported);
`FAssetRegistryModule::AssetCreated`. `CreateInstance(CO)` creates
`NewObject<UCustomizableObjectInstance>(Pkg, Name, RF_Public | RF_Standalone)`, `SetObject(CO)`
after the CO compiled, and `AssetCreated`. Cleanup unregisters assets, marks every created object
garbage, removes packages, and deletes any saved files/folders on every exit path (pattern of
`CortexMetaSoundTestUtils.h:427-452`); saved-package tests reload after unloading first.

`BuildCharacterFixture` uses the handler's own `add_node` / `link` / `set_node_props` (dogfooding
the addressing) and resolves pins by direction + category from `get_graph`, failing the test if a
lookup is not unique:

- Base Object named `Character` (`pin_names:{Name:"Character"}`).
- `CONodeComponentSkeletalMesh` named `Body`, `ReferenceSkeletalMesh =
  /Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple` (validated object reference),
  `Component` → base `Components`.
- Mesh: `CustomizableObjectNodeSkeletalMeshParameter` `BodyMesh` (`DefaultValue` and
  `ReferenceValue` = SKM_Manny_Simple) `skeletalMesh` output → `CONodeSkeletalMeshObjectMake`
  `skeletalMesh` input; its `passThroughSkeletalMesh` output → the component's passthrough input.
  Contingency, decided in the compile fixture red step with the compile diagnostic recorded in the
  test comment: if this generated path does not compile, connect the parameter's
  `passThroughParameterSkeletalMesh` output directly to the component.
- `CustomizableObjectNodeObjectGroup` `Outfit` (`GroupType=COGT_ONE`) → base `Children`, with two
  `CustomizableObjectNodeObjectChild` `Casual` and `Formal` added with `group:"<Outfit node>"`.
- `CustomizableObjectNodeObjectGroup` `Extras` (`COGT_TOGGLE`) → base `Children`, child `Hat`.
  Mutable emits the toggle parameter as `Hat` (per child), not `Extras`; an `ALL` group emits none.

Expected compiled parameters (asserted in the compile fixture step): `Outfit` enum
`[Casual, Formal]`, `Hat` bool, `BodyMesh` skeletal_mesh. The fixture also adds a state
`FormalState` on the base Object node's `States` via `set_node_props` with
`ForcedParameterValues: {"Outfit":"Formal"}`; the state-forced test sets
`Instance->SetCurrentState("FormalState")` directly (no state-set command) and requires stored vs
effective values to differ in both the terminal update result and `get_instance`. Update may resolve
to Mutable's passthrough reference mesh for a component-only fixture; the update test asserts a
valid `update_result`, `components` non-empty with a non-null skeletal mesh, and that
`HasAnySkeletalMesh()` is true, without claiming a newly synthesized mesh unless the fixture
actually produces one (recorded in the test comment).

## Ordered steps (TDD)

Every step runs `powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.CustomizableObject+' }"`
after a UBT build; "red" means the named test fails for the stated reason, "green" that the whole
suite passes with zero warnings.

1. **Red registration.** `Cortex.CustomizableObject.Registration.ModuleLoad` (module loaded,
   domain `customizable_object` registered) and `...Registration.Surface` (eleven commands; exact
   required/optional params: bake `instance`/`output_path` required and `save` optional; graph
   mutators require `expected_fingerprint`; native pagination params where declared). Fails: module
   absent.
2. **Green skeleton.** Build.cs, module, `.uplugin` entries, handler declarations, dispatch
   returning `UNKNOWN_COMMAND`, error codes.
3. **Red addressing.** `...Address.DuplicatePinNames`: a transient `UEdGraphNode` subclass instance
   with pins `Mesh`, `Mesh`, `mesh`, `Mesh#1` exposes `Mesh`, `Mesh#2`, `mesh#3`, `Mesh#1`, all
   unique; resolution of `Node.Mesh#2` returns the second pin; `Node.Nope` is `PIN_NOT_FOUND` with
   the exposed list; `Nope.Mesh` is `NODE_NOT_FOUND`.
4. **Green addressing.** `CortexCOAddress`.
5. **Red read (acceptance 3).** `...GraphRead.TwoNodeObject`: factory CO; test-side node creation of
   one `CustomizableObjectNodeObjectChild` through the same lifecycle helper and
   `Schema->TryCreateConnection`; `get_graph` returns two nodes; the base has `is_base:true`, pins
   `Name`, `Components`, `Modifiers`, `Children` (input, array, category `object`) and hidden output
   `Object`; `links` = `[{from:"<Child>.Object", to:"<Base>.Children"}]`; the base `Children` pin
   lists `<Child>.Object`; `groups`/`parameters` empty; a second read has an equal fingerprint.
   `...GraphRead.Pagination`: page fields total/offset/limit/returned_count/has_more/next_offset;
   links scoped to output nodes in the page and paged independently with
   `link_offset`/`link_limit`/`links_total`/`links_next_offset`; `node` selector with
   `pin_offset`/`pin_limit`/`pins_total`/`pins_next_offset`; fingerprint equal across pages.
   `...GraphRead.MissingGraph`: CO created with `NewObject` and no source is `GRAPH_NOT_FOUND`.
6. **Green read.** Graph read ops, canonical text, fingerprint.
7. **Red add_node.** `...GraphAuthor.AddNode`: add `CustomizableObjectNodeObjectChild`; node JSON
   equals its `get_graph` entry; fingerprint changed; package dirty; `GEditor->UndoTransaction()`
   removes it. Refusals with no mutation (fingerprint unchanged): missing fingerprint router
   `INVALID_FIELD`; stale fingerprint `STALE_PRECONDITION`; `Nope` `CLASS_NOT_FOUND` with
   candidates; abstract `CustomizableObjectNodeParameter` `CLASS_NOT_FOUND`; second base
   `CustomizableObjectNodeObject` `INVALID_OPERATION`; `CONodeSwitch`
   `CLASS_REQUIRES_CONFIGURATION`; dry run reports the node class and leaves fingerprint and dirty
   state unchanged. `...GraphAuthor.AddNodeIntoGroup`: add a group, then a child with `group` →
   linked into `<Group>.Objects`; `group` naming a non-group `INVALID_FIELD`.
8. **Green add_node.**
9. **Red link.** `...GraphAuthor.Link`: link child `Object` → base `Children` (array, `MAKE`);
   repeat is `changed:0` and does not dirty; reversed direction `PIN_DIRECTION`; hidden base
   `Object` pin `PIN_NOT_CONNECTABLE`; `object` → `Components` `INVALID_CONNECTION`; linking a second
   component into the array `Components` pin is allowed; linking a second material output into the
   component's scalar `Overlay Material` input is `LINK_WOULD_REPLACE` listing the existing link and
   leaves it intact; with `replace_existing:true` it succeeds and returns `broken_links`. A test-only
   fault point after `TryCreateConnection` proves full graph restoration via transaction undo (old
   link restored, dirty state unchanged, no new link). A reconstruction rollback test creates a
   `CONodeSwitch` test-side with reflected `PinType = PC_Enum`, adds an enum parameter node, triggers
   a real `PinConnectionListChanged` reconstruction through `link`, injects the late fault after
   reconstruction, and asserts the complete graph (nodes, pin topology/order/data, links, editable
   names, fingerprint) and dirty state match the pre-call snapshot. An additional valid link to a
   reconstructing node proves the response reports current addresses and the link survives.
10. **Green link.**
11. **Red set_node_props.** `...GraphAuthor.SetNodeProps`: group `GroupType` to `COGT_TOGGLE` (enum
    by name) and `GroupName`; base `pin_names:{Name:"Character"}` reads back as `editable_name`;
    `ObjectName` (not `CPF_Edit`) `PROPERTY_NOT_EDITABLE`; `ParentObject` and `ParentObject.Something`
    refused; `Nope` `PROPERTY_NOT_FOUND`; wrong JSON type `INVALID_PROPERTY_VALUE`; invalid/missing
    skeletal-mesh reference rejected before handlers/logs (`ASSET_NOT_FOUND`/`INVALID_VALUE`);
    `pin_names` on `Components` `PIN_NOT_RENAMEABLE`; overlong pin name `INVALID_VALUE`; linked Name
    pin `NAME_DRIVEN_BY_PIN`; a batch with one bad entry changes nothing; dry run leaves the
    fingerprint; `save:true` persists and reload shows the value; a late fault after an
    `EnumParameter.Values` edit that reconstructs pins restores the complete pre-call topology and
    dirty flag via transaction undo. `...GraphAuthor.GroupRename`: renaming a group whose output
    reaches a same-CO root node with `RuntimeParameters`/`ForcedParameterValues` updates that root,
    is undone with the node, and reloads; a group linked to another CO asset is refused
    `CROSS_ASSET_EDIT` with no changes.
12. **Green set_node_props.**
13. **Red compile (acceptance 4) and fixture.** `...Compile.HandleThenDiagnostics` (latent): factory
    CO, base node removed in the test with `Graph->RemoveNode`; `compile` answers in the same frame
    with `job_id` and `status` `queued` or `running`, and `get_job` in that frame is not terminal;
    poll every frame up to 120 s; terminal `failed`, `compile_result:"errors"`, diagnostics contain
    "No base object node found"; expected engine messages declared with `AddExpectedMessage` for the
    exact warning/error lines observed in the red run (recorded from the first red run, not
    guessed).     `...Compile.FixtureSucceeds`: fixture compiles to `succeeded` with `compiled:true`; the
    compiled object reports the expected parameters (fixture contingency resolved here).
    `...Compile.Duplicate`: second `compile` while the first is active returns the same `job_id`
    with `reused:true`. `...Compile.Admission`: active update/bake blocks compile; `Compile.ParentChain`:
    a child CO whose parent CO has no base Object node returns `PARENT_GRAPH_INVALID` without
    traversal crash; `Compile.UnknownJob`: `get_job` random id `JOB_NOT_FOUND`.
14. **Green compile.** Job registry, compile ops, completion mapping.
15. **Red get_instance (acceptance 1).** `...Instance.ListsParameters` (latent, compiled fixture):
    `parameters` contains `Outfit` `type:"enum"` `options:["Casual","Formal"]` `default:"Casual"`
    `value:"Casual"`; `Hat` `type:"bool"` with a boolean value; `BodyMesh` `type:"skeletal_mesh"`
    `allowed_class:"/Script/Engine.SkeletalMesh"` and the Manny path as value/default; `components`
    lists `Body`; stored value equals effective value before/after an unforced update.
    `...Instance.Pagination`: `limit:1` returns one parameter
    with `parameter_count` total and `has_more`/`next_offset`; next page returns the rest;
    `parameter:"Outfit", option_offset:1, option_limit:1` selects that parameter and pages its
    options with `options_total`/`options_next_offset`. `...Instance.Uncompiled`: instance of a
    never-compiled CO gives `compiled:false`, `parameters:[]`, no warnings. `...Instance.List`: two
    instances under the temp folder listed sorted; `limit:1` page fields; non-mount `path_filter`
    `INVALID_FIELD`.
16. **Green instance reads.**
17. **Red set_parameter.** `...Instance.SetParameter`: `Outfit` → `Formal` applies, `previous`
    `Casual`, readback `Formal`, instance package dirty, undo restores `Casual`; `Outfit` → `Nope`
    `INVALID_OPTION` with `allowed`, value unchanged and **no `LogMutable` error emitted** (the test
    has no expected-error declaration, so any engine log fails it); `Missing` `PARAMETER_NOT_FOUND`;
    `Hat` with a string `INVALID_VALUE`; uncompiled CO `OBJECT_NOT_COMPILED`; `save:true` reload.
18. **Green set_parameter** (shared writer).
19. **Red update (acceptance 2).** `...Update.ReportsIgnoredOption` (latent): `update_instance`
    with `parameters:{Outfit:"Nope", Hat:true}` answers with `job_id`, actual `status`,
    `applied:[{Hat}]`, `ignored:[{name:"Outfit", value:"Nope", reason:"invalid_option",
    allowed:["Casual","Formal"]}]`; `Outfit` still `Casual`; poll → `succeeded`, `update_result`
    `success` or `warning`, `components` has `Body` with a non-null mesh, terminal result repeats
    `ignored`, and `applied` has stored `value`/`effective_value` (and `relevant` only when
    applicable). `...Update.ReportsStoredInvalidOption`: after compiling the fixture, seed a stale
    enum option directly into the instance descriptor via `GetPrivate()->GetDescriptor()` (because
    `OnPostCompile` → `ReloadParameters` normalizes stale options on recompile); `update_instance
    {instance, parameters:{Hat:true}}` refuses with `INVALID_OPTION`, `details.ignored` naming the
    stale option and allowed values, no job created, and neither descriptor nor saved package
    changed (`Hat` still unchanged — proves staging precedes mutation); supplying
    `parameters:{Outfit:"Casual"}` corrects it and allows the update.
    `...Update.SetThenUpdate`: call `set_parameter {Outfit:"Nope"}` (returns `INVALID_OPTION`), then
    plain `update_instance {instance}`; the update succeeds, returns an `ignored` row for the
    recorded attempt with `allowed`, value stays `Casual`, and a second update has no stale
    `ignored` row (recorded rejection consumed). `...Update.StateForced` (latent): set current state
    `FormalState`, update with `parameters:{Outfit:"Casual"}`; terminal result reports
    `committed_changed:true`, `applied[Outfit]` stored `Casual` and `effective_value` `Formal`, and
    `get_instance` agrees. `...Update.InlineCompletion`: an update the engine completes inline
    (refusal/replacement) returns a terminal `status` and `result` immediately and `get_job` agrees;
    `...Update.Refusals`: uncompiled `OBJECT_NOT_COMPILED`; active compile on root
    `JOB_IN_PROGRESS`/`COMPILE_IN_PROGRESS`; a second update on the same instance `JOB_IN_PROGRESS`
    with the active id; two updates on different instances of the same root allowed.
20. **Green update.**
21. **Red bake.** `...Bake.RequiresSave`: no `save` and `save:false` are `SAVE_REQUIRED`, no job
    created; `dry_run:true` validates without `save`; `/NotAMount/X` and invalid `base_name`
    (empty/invalid char/parent CO overwrite) `INVALID_FIELD`; compile/update active blocks
    `JOB_IN_PROGRESS`. `...Bake.WritesPackages` (latent, up to 300 s): `save:true` into the temp
    folder → terminal status matches `bake_succeeded:true`, non-empty `saved_packages` each with
    `asset_path` under the folder and `save_type` `new_file`; every listed package exists on disk;
    cleanup removes written files/folder and unregisters loaded assets. `...Bake.FailedCompileThenBake`:
    a bake whose object compile fails ends `failed` with compile diagnostics and does not block a
    following successful bake on another instance (proves no engine latch leak); a second bake while
    one is active is `JOB_IN_PROGRESS` (global bake lock). If `-NullRHI` breaks only these tests for
    rendering reasons, add `CustomizableObject` to `Test-RequiresRendering` in `RunTests.ps1` and
    record it in the system doc.
22. **Green bake** (own orchestration, no listener UCLASS/global latch).
23. **Wiring.** `customizable_object` in `CORE_DOMAINS` + hint; `NATIVE_LIMIT_COMMANDS` entries
    for `list_instances`, `get_instance`, `get_graph`, `get_job`; build and run the editor once to
    refresh `Saved/Cortex/capabilities-cache.json`; copy only the new domain entry from the live
    cache into `MCP/tests/fixtures/capabilities_cache_full.json`;
    `cd Plugins/UnrealCortex/MCP && uv run python scripts/sync_fallback.py --from-fixture`;
    `test_customizable_object_domain.py`: core domain, fallback exposes eleven commands, graph
    mutators require `expected_fingerprint`, bake declares `save` optional and requires literal
    true in description, native pagination params on `list_instances`/`get_instance`/`get_graph`/
    `get_job`, router docstring lists every command, oversized `get_job` summary stays within the
    formatter budget and field paging advances; `uv run pytest tests -m "not e2e and not scenario
    and not stress" --basetemp <tmp>`; `uv run python scripts/sync_fallback.py --from-fixture --check`.
24. **Docs.** Plugin design/impl (this pair) and README; parent system doc, INDEX row/router count,
    `docs/systems/python-mcp.md` (native limit commands/router inventory/response contract),
    tech-debt (exclusions/lifecycle limits), `CLAUDE.md`, `TESTING.md`,
    `.cortex/domains/customizable-object.md`, `docs/verification/cortex-customizable-object-verification.md`;
    toolkit files from the table, all underscored-domain lint regexes widened with valid/invalid
    router and qualified test cases run with `CORTEX_PLUGIN_REF=<plugin sha>`, surface fixture
    re-pinned with `scripts/sync-cortex-mcp-surface.py --plugin ../Plugins/UnrealCortex --ref <plugin sha>`
    (branch head, re-pinned to the merge commit later), toolkit pytest and the taxonomy test (LF
    copy with a non-`.sh` suffix on this CRLF checkout).
25. **Verification.** UBT build; `Cortex.CustomizableObject+` green with zero warnings; Python
    suite; `python cli/clang/clang-syntax-check.py <new .cpp files>` (not during a UBT build); live
    editor run through `customizable_object_cmd`: build fixture → two-node `get_graph` round trip →
    failed compile poll → fixture compile → `get_instance` → `update_instance` with invalid option →
    bake with `save:true`.
26. **Release.** Separate commits after verification: plugin patch bump (`UnrealCortex.uplugin`
    `Version` 123 / `VersionName` 0.4.102, `README.md` status line, `MCP/pyproject.toml` 0.2.95 +
    `uv lock`, `test_capabilities.py` plugin-version pin and fixture `plugin_version`); toolkit patch
    bump in a separate commit. PR, candidate review, merge only with approval, issue close and
    label removal, parent docs commit, toolkit PR, cleanup.

## Acceptance ledger

| Criterion | Command(s) | Proving test | Real runtime behaviour proven |
|---|---|---|---|
| 1 `get_instance` types, options, values | `get_instance` | `Instance.ListsParameters`, `Instance.Pagination` | Parameters read from a really compiled Mutable model (group enum/toggle, skeletal mesh parameter), stored vs effective values, paged |
| 2 invalid option reported on update | `update_instance` (+ `set_parameter` refusal) | `Update.ReportsIgnoredOption`, `Update.ReportsStoredInvalidOption`, `Update.StateForced`, `Instance.SetParameter` | Invalid supplied option listed in `ignored` with allowed options; stale stored option refuses update with `details.ignored`; set-time refusal logs no engine error; state-forced stored vs effective values differ |
| 3 two-node graph with pin names | `get_graph` | `GraphRead.TwoNodeObject`, `GraphRead.Pagination` | Factory graph + engine-lifecycle child node linked through the engine schema, canonical pin addresses, paged read |
| 4 compile handle + diagnostics | `compile`, `get_job` | `Compile.HandleThenDiagnostics`, `Compile.ParentChain` | Non-terminal handle in the calling frame; real compiler failure text via polling; corrupt parent chain refused safely |

## Review focus and failure modes

| Failure mode | Guard | Test |
|---|---|---|
| Engine setter logs/ensures on invalid enum or uncompiled CO | pre-validation, no setter call | `Instance.SetParameter`, `Update.ReportsIgnoredOption` |
| Invalid value silently dropped | `ignored` entries / errors, stored descriptor scan | `Update.ReportsIgnoredOption`, `Update.ReportsStoredInvalidOption` |
| Unknown node/pin, duplicate pin names | exposed-name table | `Address.DuplicatePinNames` |
| Silent rewiring | `LINK_WOULD_REPLACE` unless `replace_existing` | `GraphAuthor.Link` |
| Stale pin pointer after reconstruct | `RemapPinsDelegate` capture + re-resolve, rollback on loss | `GraphAuthor.Link`, `GraphAuthor.SetNodeProps` |
| Mutation left behind after late refusal (including reconstructed pins) | transaction undo + dirty-flag restore | `GraphAuthor.LinkRollback`, `GraphAuthor.SetNodeProps` |
| Read/dry-run dirties the package | no `Modify` outside apply; snapshot dirty flags | `GraphAuthor.*` dry runs |
| Unsafe reflected writes/cross-asset edits | restricted path resolver, structural denylist, safe-type predicate, reference checks, same-CO group rename | `GraphAuthor.SetNodeProps`, `GraphAuthor.GroupRename` |
| Node class needing menu template config | fresh-template pin sanity check | `GraphAuthor.AddNode` (`CONodeSwitch`) |
| Failure reported as success because errors list is empty | status from result/`bRequestFailed` | `Compile.HandleThenDiagnostics` |
| GC of target during job | `TStrongObjectPtr` until completion | all latent job tests |
| Inline engine completion loses the job | registry insert/publication before engine call | `Update.InlineCompletion` |
| Conflicting compile/update/bake on one root | guarded root-CO admission + global bake lock | `Compile.Admission`, `Compile.ParentChain`, `Update.Refusals`, `Bake.FailedCompileThenBake` |
| Failed bake compile disables editor baking | own orchestration, no engine latch | `Bake.FailedCompileThenBake` |
| Bake without explicit save / invalid names | `SAVE_REQUIRED`, upfront path/base-name validation | `Bake.RequiresSave` |
| Written packages unreported/left behind | `saved_packages` from Mutable map (incl. partial); cleanup | `Bake.WritesPackages` |
| Zero-warning gate | expected engine messages declared per test, `AddInfo` for skips | every suite |
| MCP response overflow/truncation mismatch | native pagination + `field` paged job results + escape selectors | Python domain tests, `-NullRHI`/live run |
| Python surface drift | fallback regenerated from fixture | `test_customizable_object_domain.py`, `--check` |
