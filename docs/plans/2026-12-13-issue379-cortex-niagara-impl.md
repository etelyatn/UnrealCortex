# Issue 379: Cortex Niagara — implementation

Design: `docs/plans/2026-12-13-issue379-cortex-niagara-design.md`.

## Two engines paths

- **Read model (view-model-free).** Direct `UNiagaraSystem`/`FNiagaraEmitterHandle` access, graph
  traversal (`UNiagaraGraph::BuildTraversal`, `GetStackFunctionInputs` with an inline
  `FCompileConstantResolver`), rapid-iteration reads via the exported name converter, and override-pin
  scanning. VM-free external calls with a default `FNiagaraExternalEditContext`: `GetUserVariables`,
  `GetSystemSummary`, `GetSystemCompileState`.
- **Write model.** A system context exists only inside `AddEmitter`, `AddModule`, `SetModuleInput`
  (constructing it asks for a compile and reinitializes live instances — documented editor behavior;
  the engine can coalesce the request while another compile is outstanding).
  `CreateSystem`, `SetUserParameter` and `SetComponentVar` use default contexts.

## Files

| Area | Change |
|---|---|
| `Source/CortexNiagara/CortexNiagara.Build.cs` | Public `Core`, `CortexCore`; private `CoreUObject`, `Engine`, `UnrealEd`, `Json`, `JsonUtilities`, `AssetRegistry`, `Niagara`, `NiagaraCore`, `NiagaraShader`, `NiagaraEditor`, `CortexEditor`. |
| `Public/CortexNiagaraModule.h`, `Private/CortexNiagaraModule.cpp` | Module + `niagara` / `Cortex Niagara` / `1.0.0` registration. |
| `Private/CortexNiagaraErrorCodes.h` | Domain error codes. |
| `Private/CortexNiagaraCommandHandler.h/.cpp` | 12 commands, full param declarations. |
| `Private/Operations/CortexNiagaraValue.h/.cpp` | JSON ↔ instanced values, local struct ↔ JSON, status names. |
| `Private/Operations/CortexNiagaraAssetUtils.h/.cpp` | Path/template/module resolution, Niagara CRC fingerprint, mutation prep, save, `EDITOR_BUSY` gate, context errors, limits. |
| `Private/Operations/CortexNiagaraStackReader.h/.cpp` | VM-free stacks/modules/inputs, compile state, event attribution (PersistentGuid + called-graph chain), user params. |
| `Private/Operations/CortexNiagaraComponentAccess.h/.cpp` | World/actor/component resolution and name normalization. |
| `Private/Operations/CortexNiagaraReadOps.h/.cpp` | Five read commands. |
| `Private/Operations/CortexNiagaraAuthorOps.h/.cpp` | Seven mutating/compile commands. |
| `Private/Tests/CortexNiagaraTestUtils.h` | Temp paths, params, handler execute, cleanup, template/module constants. |
| `Private/Tests/CortexNiagara{Registration,Read,Authoring,Compile,Component}Test.cpp` | `Cortex.Niagara.*` suites. |
| `UnrealCortex.uplugin` | Module + `{"Name":"Niagara","Enabled":true}`; release bump later. |
| `MCP/src/cortex_mcp/capabilities.py` | `niagara` in `CORE_DOMAINS`. |
| `MCP/tests/fixtures/capabilities_cache_full.json`, `_fallback_generated.py` | Curated entries + regenerated fallback; version pin bump at release. |
| `MCP/tests/test_niagara_domain.py` | Registration/fallback/docstring. |
| `docs/systems/cortex-niagara.md`, `INDEX.md`, plugin `README.md`, `docs/tech-debt/cortex-niagara-tech-debt.md` | Docs. |
| cortex-toolkit | Separate PR (skill, resource, template, wiring, surface fixture, version). |

## Global constraints

- Read paths and dry runs never construct a system view model (no compile request, no live-instance
  reset). Only `add_emitter`/`add_module`/`set_module_input` do, and their descriptions say so.
- Every external call's `Context.Errors` is converted to the command error.
- `dry_run`: validate through the read model; no context, no mutation, no dirty, no compile, no save.
- `save=true`: `EDITOR_BUSY` when a compile is already outstanding *before* the write; otherwise write
  then save (engine `PreSave` waits for compilation). No explicit extra compile request.
- `expected_fingerprint` needs `compiled_signature_crc`; mismatch/absence is `STALE_PRECONDITION`.
- One compile per write: the engine context requests it; we never add a second.
- Zero warnings; no `LogTemp`.

## Ordered steps (TDD)

1. **Red/green registration.** `ModuleLoad` + `Capabilities.Surface` (12 commands, params, wording).
2. **Red read.** `Read.SystemInventory` on `/Niagara/DefaultAssets/Templates/Systems/FountainLightweight`
   asserts emitters, user params, bounds, and a module with a local value inside `get_system`
   (acceptance 1). `Read.EmitterStacks` asserts four stacks, module/input names, `usage` filter.
   `Read.CompileState` asserts statuses/events and that `requested` is false on a clean asset.
   `Read.ComponentVars` asserts an untouched parameter is not overridden and a direct set makes it so.
3. **Green read.** Value codec, VM-free stack reader, read ops; `Cortex.Niagara.Read+`.
4. **Red create/emitter.** `CreateEmpty`, `CreateFromTemplate` (saved + reload), `CreateRefusesExisting`,
   `AddEmitterDefault`, `AddEmitterShortName`, `AddEmitterStaleFingerprint`, `AddEmitterMissingCrc`,
   `AddEmitterDryRunDoesNotDirty`, `AddEmitterSavePersists`.
5. **Green create/emitter.**
6. **Red modules/inputs.** `AddModuleWithInputs` (`SpawnRate` into `emitter_update`, `{SpawnRate:25}`,
   readback 25), `AddModuleUsageSelectsStack` (`particle_spawn`, `AddVelocity`), `AddModuleAfterExisting`,
   `AddModuleBadAnchorWritesNothing`, `SetModuleInputRapidIteration`, `SetModuleInputStaticSwitch`,
   `SetModuleInputUnknown`, `SetModuleInputUnsupportedShape`, `SetModuleInputTypeMismatch`.
7. **Green module/input writer.**
8. **Red user param/compile.** `SetUserParameterRoundTrip` (value + description preserved, no compile
   requested), `SetUserParameterStaleFingerprint`, `Compile.WaitReturnsDiagnostics`,
   `Compile.EventsNameModule` (wrong-usage module error names it; input attribution when the pin
   resolves), `Compile.WaitFalseReturnsRequested`, `Compile.SaveRefusedWhileCompiling`.
9. **Green user param/compile.**
10. **Red/green component.** `SetFloat`, `SetVec3PositionFallback`, `SetRefusesTypeMismatch`,
    `SetUnknownParameter`, `SetDoesNotRequestCompile` (`NeedsRequestCompile` unchanged).
11. **Wiring/docs.** capabilities, live cache, curated fixture, fallback, Python test, systems doc,
    README, tech-debt; fixture pin + assertion with the release bump.
12. **Verification.** Build; `Cortex.Niagara+`; Python non-e2e suite; fallback `--check`; clang gate on
    new `.cpp`; live MCP acceptance (create/set/compile/spawn/screenshot/component var on the same
    PIE instance).
13. **Release.** Patch bump (uplugin + README + `MCP/pyproject.toml` + `uv lock`), fixture pin, PR,
    review, merge, toolkit PR, cleanup.

## Review focus

- No read command can request a compile or reinitialize a component (grep: no
  `FNiagaraExternalEditContext(System)` in read/dry-run paths).
- Event attribution uses `PersistentGuid`, walks called graphs, and only claims `input` when the pin
  is on the module node; `status` is labeled as the last applied compile with `requested` beside it.
- Component override readback uses `HasParameterOverride`/`FindParameterOverride`, not store membership.
- `after` is validated before the engine call; bad anchor leaves the stack unchanged.
- Save path cannot stack a second wait on a pre-existing compile.
