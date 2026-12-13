# Issue 381: Cortex MetaSound — implementation

Design: `docs/plans/2026-12-13-issue381-metasound-design.md`.

## Engine path in one paragraph

Create assets with `UMetaSoundBuilderSubsystem::CreateSourceBuilder`/`CreatePatchBuilder` and
`UMetaSoundEditorSubsystem::BuildToAsset` (creation itself writes nothing to disk, so the Cortex
save is the persistence step); edit existing assets with
`UMetaSoundEditorSubsystem::FindOrBeginBuilding` and the returned `UMetaSoundBuilderBase`; read
the document directly from `IMetaSoundDocumentInterface::GetConstDocument()`; resolve node
classes through `ISearchEngine`/`INodeClassRegistry`; play a source with a transient
`UAudioComponent` plus `UMetasoundGeneratorHandle` on a game-thread ticker. No editor-private
header is included.

## Files

Paths are relative to `Plugins/UnrealCortex/`.

| Area | Change |
|---|---|
| `Source/CortexMetaSound/CortexMetaSound.Build.cs` | Public `Core`, `CortexCore`; private `CoreUObject`, `Engine`, `UnrealEd`, `Json`, `JsonUtilities`, `MetasoundEngine`, `MetasoundFrontend`, `MetasoundEditor`, `AudioMixer` (if required by the audio component), `AssetRegistry`. |
| `Public/CortexMetaSoundModule.h`, `Private/CortexMetaSoundModule.cpp` | Module + `metasound` / `Cortex MetaSound` / `1.0.0` registration; `LogCortexMetaSound`. |
| `Private/CortexMetaSoundErrorCodes.h` | Domain error codes from the design. |
| `Private/CortexMetaSoundCommandHandler.h/.cpp` | Ten commands, full param declarations, dispatch. |
| `Private/Operations/CortexMetaSoundTypes.h/.cpp` | Page/name resolution result types, literal ↔ JSON codec, data-type mapping, content CRC, formatting helpers. |
| `Private/Operations/CortexMetaSoundAsset.h/.cpp` | Load/validate/create/save/fingerprint/guard, page resolution, builder acquisition. |
| `Private/Operations/CortexMetaSoundReadOps.h/.cpp` | `get_graph`, shared canonical page document. |
| `Private/Operations/CortexMetaSoundAuthorOps.h/.cpp` | `create_source`, `create_patch`, `add_node`, `connect`, `set_input`, `add_graph_input`, `add_graph_output`. |
| `Private/Operations/CortexMetaSoundCompileOps.h/.cpp` | structural diagnostics. |
| `Private/Operations/CortexMetaSoundAuditionOps.h/.cpp` | deferred playback + generator polling + cleanup. |
| `Private/Tests/CortexMetaSoundTestUtils.h` | temp paths, params, fingerprint helper, handler execute, cleanup. |
| `Private/Tests/CortexMetaSound{Registration,Create,Read,Authoring,Compile,Audition}Test.cpp` | `Cortex.MetaSound.*` suites. |
| `UnrealCortex.uplugin` | Module entry and `{"Name":"Metasound","Enabled":true}`; release bump later. |
| `MCP/src/cortex_mcp/capabilities.py` | `metasound` in `CORE_DOMAINS` and the composite hint. |
| `MCP/src/cortex_mcp/_fallback_generated.py`, `MCP/tests/fixtures/capabilities_cache_full.json` | Regenerated fallback + curated fixture entry. |
| `MCP/tests/test_metasound_domain.py` | Registration, fallback and docstring tests. |
| `docs/plans/2026-12-13-issue381-metasound-{design,impl}.md` | This record (plugin repo). |
| Parent `docs/systems/cortex-metasound.md`, `docs/systems/INDEX.md`, `docs/tech-debt/cortex-metasound-tech-debt.md`, `CLAUDE.md`, `TESTING.md` | System reference and test namespace (separate parent commit/PR). |
| cortex-toolkit | Separate PR: skill, resource, domain template, wiring, pinned surface fixture, version. |

## Global constraints

- All UObject/MetaSound access on the game thread; the core router already dispatches there.
- Reads never create a document builder and never dirty/register/compile anything.
- Every mutator pre-validates the complete batch (class, pins, data and access types, page,
  guards) before the first mutation; a failed apply cancels the transaction. `connect` refuses an
  input that already has any incoming edge (`CONNECTION_EXISTS`, current edge in details) because
  the builder would silently replace it; access-type compatibility is checked with
  `FMetasoundFrontendClassVertex::CanConnectVertexAccessTypes` so the builder never logs its
  `MismatchedAccessType` warning.
- One `FScopedTransaction` per mutating call with `Asset->Modify()`; `save` default false;
  `SAVE_NoError` always.
- `dry_run` performs the same pre-validation and returns the resolved items without mutating,
  dirtying, registering or saving.
- `expected_fingerprint` must carry `compiled_signature_crc`; stale/missing is
  `STALE_PRECONDITION` with `current_fingerprint`.
- Mutator responses carry `changed`, echo `dry_run`, list `saved_packages` when saved, and the
  new fingerprint; a dry run returns `changed:0` and the unchanged fingerprint.
- Compile resolves an unconnected output's class default through the dependency class (page
  default, then any default, then `IDataTypeRegistry::CreateDefaultLiteral`) so a Trigger
  `OnFinished` output is not a false positive; only Audio (no literal) and truly unsatisfiable
  outputs are `MISSING_REQUIRED_INPUT`.
- Never call engine builder functions that log Warnings for input we can validate ourselves
  (class lookup, duplicate graph input/output, edge validity, pin lookup). Zero warnings.
- No `LogTemp`; module log category only. No game headers.
- Batch caps enforced before mutation.

## Ordered steps (TDD)

1. **Red registration.** `Cortex.MetaSound.ModuleLoad` and `Capabilities.Surface` (ten
   commands with exact params and required flags). Run `Cortex.MetaSound+`; it fails because the
   module does not exist.
2. **Green skeleton.** Module, `.uplugin`, handler dispatch returning `UNKNOWN_COMMAND`,
   declarations. Registration suite green.
3. **Red create.** `create_source` loop/mono and stereo, saved + reloadable; `create_patch`
   saved + reloadable; `create` refuses an existing package and an invalid path; one-shot
   source has `one_shot:true` and an `OnFinished` output.
4. **Green create.** Asset utilities, builder creation, `BuildToAsset`, save with
   `SAVE_NoError`, canonical readback, fingerprint.
5. **Red read.** `get_graph` on the created assets: pages (one `Default`), source format and
   one-shot, the engine-qualified output pin (for example `UE.OutputFormat.Mono.Audio:0`),
   graph input defaults. A pure `ResolvePage` test builds a two-page `FMetasoundFrontendDocument`
   with `AddGraphPage`: no `page` is `PAGE_REQUIRED`, a page GUID selects the page for a read, an
   unknown page is `PAGE_NOT_FOUND`, and an unregistered page cannot be a write target.
6. **Green read.** Read ops over `GetConstDocument()`, page resolution, literal JSON codec.
7. **Red round-trip.** Export, `add_node` one `UE.Sine.Audio`, export; remove the new node and
   the `fingerprint` field from the second export and compare deep JSON; node IDs stable;
   `Frequency` input default set in
   the same call; bare `"Sine"` resolves; `"Nope"` is `CLASS_NOT_FOUND`; ambiguous bare name is
   `AMBIGUOUS_CLASS`; unknown pin/type mismatch refuses the whole batch with no mutation.
8. **Green add_node.** Class resolution, pre-validation, transaction apply, readback.
9. **Red authoring.** `add_graph_input` (`Frequency:Float`, `Gain:Float`), `add_graph_output`
   for a patch; `set_input` (float/bool/int/string values); `connect` sine `Audio` output to
   `Audio:0`; reconnect the same input from another output is `CONNECTION_EXISTS` with the
   existing edge and leaves it intact; stale/missing fingerprint; dry-run leaves the
   fingerprint and dirty epoch unchanged; save persists across reload; duplicate graph input is
   `NAME_COLLISION`; ambiguous node name is `AMBIGUOUS_NODE`.
10. **Green authoring.** All four mutators with batch pre-validation and fingerprint guards.
11. **Red compile.** Fresh source reports `MISSING_REQUIRED_INPUT` naming the output node and
    `Audio:0`; after the sine connection, `compiled:true`; `Audio` output with no connection is
    an error, a float output with a literal default is not; unknown class and broken edge are
    reported; `diagnostic_limit` truncates with `total_count`.
12. **Green compile.** Structural walk over the selected page.
13. **Red audition.** `-nosound` automation answers `NOT_AVAILABLE` after the structural check;
    patch answers `INVALID_OPERATION`; compile-broken source answers `COMPILE_FAILED` with
    diagnostics before playback; a second audition while one is active answers
    `AUDITION_IN_PROGRESS`. A latent `Cortex.MetaSound.Audition.PlaysSource` test runs with the
    audio device enabled by the runner, waits for the deferred answer, and asserts
    `generator_created:true` on the unsaved graph (the acceptance-1 playback proof). The deferred
    answer sets `DeferredTimeoutSeconds = seconds + 5`.
14. **Green audition.** Transient component, frontend registration, generator polling ticker,
    stop/destroy/unroot on every exit path, deferred answer.
15. **Wiring.** `metasound` in `CORE_DOMAINS` + hint; build and run the editor once to refresh
    `Saved/Cortex/capabilities-cache.json`; `sync_fallback.py`; copy the curated fixture entry;
    Python tests green; `sync_fallback.py --check` green.
16. **Docs.** Plugin design/impl (this pair), parent system doc + INDEX + tech-debt + CLAUDE.md
    + TESTING.md; toolkit skill/resource/domain template + surface fixture.
17. **Verification.** UBT build; `Cortex.MetaSound+` (the runner adds `-AllowCommandletAudio`
    for this suite so saves persist and audition can create a generator); Python non-e2e suite;
    Clang syntax gate on new `.cpp` files; live editor acceptance per the design.
18. **Release.** Patch bump (`UnrealCortex.uplugin` + `README.md` status line +
    `MCP/pyproject.toml` + `uv lock`), PR, review, merge, issue close, parent docs commit, toolkit
    PR, cleanup.

## Review focus

- No read or dry-run path can dirty, register or save a package (grep: `BuildToAsset`,
  `MarkPackageDirty`, `SavePackage` only in authoring/creation).
- Batch all-or-nothing: a refusal on item N leaves the document byte-identical (fingerprint
  before == after).
- Fingerprint CRC includes every page and every literal, excludes style/locations.
- Compile diagnostics name the node and pin and never claim an operator was built.
- Audition cleans up the component/handle on success, failure, timeout and editor teardown; a
  second concurrent audition is refused.
- Python surface names match the native declarations exactly; fallback regenerated from the
  live cache.
