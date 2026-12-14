# Issue 370: graph text format — implementation

Design: `docs/plans/2026-12-14-issue370-graph-text-design.md`.

## Files

Paths relative to `Plugins/UnrealCortex/`.

| Area | Change |
|---|---|
| `Source/CortexGraph/Private/Operations/CortexGraphTextFormat.h/.cpp` | Pure format model (document, node, edge, default), canonical serializer, lenient parser, syntax bounds/diagnostics, revision string builder (takes canonical text + fingerprint JSON). No UObject dependency. |
| `Source/CortexGraph/Private/Operations/CortexGraphTextOps.h/.cpp` | `ExportText`, `DiffText`, `ApplyText`; target resolution through `FCortexGraphTree::ResolveReadTarget`; live snapshot, node extraction/probe proof, canonicalization, diff/refusals, Complete(T) prediction, patch request translation, verification block, out_path/text_path file IO. |
| `Source/CortexGraph/Private/Operations/CortexGraphNodeContract.h/.cpp` | Add `DescribeLiveNode(UBlueprint*, UEdGraphNode*, FString& OutFamily, TSharedPtr<FJsonObject>& OutParams, FString& OutReason)` (mirrors `ApplyNodeConstructionParams`). |
| `Source/CortexGraph/Private/Operations/CortexGraphPatchOps.h/.cpp` | Internal `FCortexGraphPatchInternalOptions` overloads of `Preflight`/`Execute`; explicit `node_guid` (no replay/reuse), `remove_nodes` with journal/readback/fault seam, `AdditionalReadback`, `bPreviewCompile` plus extracted `RollbackAndVerify`; reorder disconnect before pin_updates; expose `ComparePlannedNodeSymbol` and a shared planning-scope helper; public defaults forward unchanged behavior; public `apply_patch` still refuses internal fields. |
| `Source/CortexGraph/Private/Operations/CortexGraphMigrationOps.h/.cpp` | Add `FCortexGraphMigrationOps::NodeRemovalBlockedReason(const UEdGraphNode*, FString&)`, reusing `PruneTerminatorReason`, `PruneStructuralBlockedReason`, `PruneClassBlockedReason` and `AdditionalNodeClassReason`; expose `AdditionalNodeRequiresCompile`. |
| `Source/CortexGraph/Private/CortexGraphCommandHandler.cpp` | Dispatch `export_text`/`diff_text`/`apply_text`; blocked-mutation guard for `apply_text`; `GetSupportedCommands` entries; `DecorateParamRefusal` compact unloaded outcome for `apply_text`. |
| `Source/CortexGraph/Private/Tests/CortexGraphText{Format,Export,Diff,Apply}Test.cpp`, `CortexGraphPatchTextExtensionsTest.cpp`, `CortexGraphPatchPreviewCompileTest.cpp` | New `Cortex.Graph.Text.*` / `Cortex.Graph.Patch.TextExtensions.*` / `Cortex.Graph.Patch.PreviewCompile.*` suites. Reuse real Blueprint/content-root fixtures from existing graph tests. |
| `MCP/src/cortex_mcp/tcp_client.py` | Add `export_text`, `diff_text` to `_READ_COMMAND_NAMES`. |
| `MCP/src/cortex_mcp/graph_text_boundary.py` | `dispatch_graph_apply_text`: reject pagination fields; real apply (`dry_run is False`) uses `send_command_once` and maps post-dispatch connection failure to unknown-outcome guidance; dry run uses `send_command`; format with `format_response(..., qualified_command="graph.apply_text")`. |
| `MCP/src/cortex_mcp/tools/routers.py` | Route `graph.apply_text` through the new boundary. |
| `MCP/src/cortex_mcp/response.py` | `_COMPLETE_OR_REFUSE_POLICIES` entries for `graph.export_text` (out_path/text_path), `graph.diff_text` (out_path), `graph.apply_text` (diff_text out_path; applied outcome has no diff lists). |
| `MCP/src/cortex_mcp/operation_schema.py` | Publish `mcp_limits` for the three text commands. |
| `MCP/tests/fixtures/capabilities_cache_full.json`, `MCP/src/cortex_mcp/_fallback_generated.py` | Regenerated from live editor capabilities (`sync_fallback.py`, plugin_version updated by release commit). |
| `MCP/tests/test_graph_text_commands.py` | Offline schema/boundary/response tests. |
| `MCP/tests/test_graph_text_scenario.py` | Live export -> edit -> diff -> dry-run compile -> apply -> export scenario (scenario/e2e). |
| `README.md` | Blueprint "Text authoring" paragraph (export/edit/diff/dry-run/apply, guarantees, limits, preview-compile side effects). |
| Parent `docs/systems/cortex-graph.md`, `docs/systems/INDEX.md` | Architecture/command summary (separate parent commit). |
| cortex-toolkit | Resource/skill guidance for the three commands and repinned `tests/fixtures/cortex-mcp-surface.json` (separate PR). |

## Constants and format details

- `MaxTextBytes = 4 * 1024 * 1024`, `MaxTextLines = 65536`, `MaxLineBytes = 64 * 1024`,
  `MaxDocumentNodes = 2048` (kept in sync with `FCortexGraphPatchOps::MaxScannedNodes`; export bounds
  one graph, coordinator preflight bounds the whole-asset scan).
- Coordinator per-apply bounds pre-checked in the text layer before calling the coordinator
  (`LIMIT_EXCEEDED`, `details{field, limit, actual}`): added nodes <= 64, `remove_nodes` <= 64,
  `pin_updates` <= 64, `connections` <= 256, `disconnect` <= 256, canonical patch request <= 64 KiB.
- Header: `cortex-graph-text 1`; `asset <json-string>`; `graph <guid> <json-string path>`.
- Lines: `node <guid> <family> <json-object params>`, `opaque <guid> <json-string class path>`,
  `default <guid> <json-string pin> <json-object literal>`,
  `edge <guid> <json-string out-pin> <guid> <json-string in-pin>`.
- Serializer uses `FCortexGraphPatchOps::CanonicalJson` for params/literals and a `QuoteJsonString`
  helper built on `TJsonWriter` for bare strings. Parser tokenizes quoted JSON strings with escape
  handling, parses JSON values with `FJsonSerializer`, and rejects trailing junk (the UE reader
  already fails on trailing content).
- `revision` helper takes canonical text + the fingerprint object captured for that export, selects
  `{graph_authoring_version, graph_authoring_hash, package_saved_hash, is_dirty, dirty_epoch, not_ready}`,
  canonicalizes the field object, hashes `text + "\n" + fields` with `FIoHash`, returns `"cgt1-" + hex`.
  The same fingerprint object value is passed to the patch request's `expected_fingerprint` (never
  re-read later before the coordinator's own guard).
- Parser leniency: CRLF, blank lines, `#` comments, any line order, runs of spaces, lowercase GUIDs,
  family aliases, case-insensitive pin names resolved to actual pin names. Comments/blank lines are
  not emitted by canonical output.
- Default literal export: stored input pin (unconnected, not exec/hidden/orphaned/sub-pin, stored
  value present) -> `ReadDefault`; emit only if `CompareAppliedLiteral` proves exact match, else
  `{"kind":"native","value":<DefaultValue>}`. `native` is read-only: unchanged is ignored by
  diff/apply; changed or on a new node is `native_default_edit`. Construction-identity pins are
  never default lines: for `ConstructObject` the class pin is excluded and a connected class pin
  makes the live node `opaque`.

## Authorable node extractor and proof

`FCortexGraphNodeContract::DescribeLiveNode` allowlist:

| Family | Canonical params |
|---|---|
| CallFunction (ordinary) | `{function_name:<UFunction name>, owner_class:<DeclaredOwnerPath>}` |
| CallFunction on `UK2Node_Message` (or `Message`) | same + `call_kind:"interface_message"` |
| VariableGet / VariableSet | self `{variable_name, context:"self"}`; external `{variable_name, owner_class, context:"external"}` |
| Event | `{function_name, owner_class:<EventReference parent path>}` |
| ComponentBoundEvent | `{component_name, delegate_name}` |
| DynamicCast | `{class:<TargetType path>, is_pure:bool}` |
| MacroInstance | `{macro_path:<form ResolveMacroGraph accepts, pinned by test>}` |
| SwitchEnum | `{enum_name:<UEnum path>}` |
| ConstructObject | `{class:<class pin DefaultObject path>}`; class pin exact class excluded from default lines; connected class pin -> opaque |
| IfThenElse / ExecutionSequence / Self / Knot / MakeArray / SwitchInteger / SwitchString | `{}` |

Excluded (always `opaque`): CustomEvent, Composite, Timeline, SpawnActorFromClass, PropertyAccess,
delegates, function entry/result, tunnels, arbitrary classes.

Proof for an exported `node` line: allowlisted + extractor succeeds + `Validate` passes + promote
the existing anonymous-namespace `CompareNodeSymbol` as a patch-op wrapper
`ComparePlannedNodeSymbol` (export builds the request-side NodeJson from family/params) and require
expected==actual + probe node built in a shared planning scope (`ResolveConstructionClass`,
`ApplyNodeConstructionParams`, allocate pins) has the same `(pin name, direction, hidden)` set, live
has no sub-pins/orphans, and non-wildcard-on-the-probe pin signatures match. A probe-wildcard pin
whose live type is concrete is accepted only when the live pin has a link (the type came from the
connection); compare pin-name/direction/hidden still applies. Add connected Knot and ForEachLoop
macro cases. Export probes are created once per command and discarded with no objects outered to
the Blueprint. New-node apply runs the same proof on the planned node and refuses
`not_round_trippable` if re-export would differ; `not_text_authorable` is a `node` line on a live
GUID that exported `opaque`. Removal policy: omission is a removal request; `AdditionalNodeClassReason`
admissions (Knot, MacroInstance, latent CallFunction, admitted delegate nodes) are admitted by
omission, while events/terminators/composites/timelines/etc. are refused `removal_blocked`; diff and
preflight predict `unlinked_create_delegate` when removal would leave a retained `CreateDelegate`
producer without a delegate link.

## Patch coordinator extension contracts

```cpp
struct FCortexGraphPatchInternalOptions
{
    bool bAllowExplicitNodeGuids = false;
    bool bAllowNodeRemoval = false;
    bool bPreviewCompile = false;
    FString TransactionLabel = TEXT("Cortex: Apply Graph Patch");
    TFunction<bool(UBlueprint*, const FCortexGraphPatchLocators&, FString&)> AdditionalReadback;
};
```

- Existing `Preflight`/`Execute` overloads call the options overload with defaults; public
  `graph.apply_patch` keeps refusing `remove_nodes` and `nodes[].node_guid` as unknown fields.
- Explicit GUID rules: `client_id` is the 32-hex canonical GUID; `NodeGuidByClientId[client]` is the
  explicit GUID; `DerivedGuidOwners` collision check; refuse zero/invalid, duplicates, existing
  anywhere in asset (`FindGraphsOwningNodeGuid`), or also in `remove_nodes`; no reuse/replay path.
- Removal rules: array <= `MaxNodes`; each GUID resolves in target graph and passes
  `NodeRemovalBlockedReason` (`NODE_NOT_FOUND` / `UNSUPPORTED_OPERATION` + `details.reason`);
  `bNeedsExistingModel=true`; planning clone dropped from `PlannedNodes`/planning graph with links
  broken; endpoints in connections/disconnect/pin_updates referencing a removed GUID refused
  `INVALID_FIELD`. Apply: capture pre-removal state/link orders for all removals before first
  mutation, then per node `JournalNodeRemoved` + `FBlueprintEditorUtils::RemoveNode(BP, Node, true)`
  + assert gone. `ReapplyPreRemovalState(BP, Journal, true)` runs after all authoring mutations
  (including new connections) so a retained CreateDelegate producer can be re-linked by the same
  text. Readback comparator checks every removed GUID absent asset-wide (fault seam
  `readback_removal`). Staged diagnostic when `compile=false` and an admitted removed node requires
  compile.
- Order in preflight and `ApplyPrepared`:
  `layout shifts -> remove_nodes -> nodes/defaults -> disconnect -> pin_updates -> connections`.
- `AdditionalReadback` runs after `VerifyAppliedState` succeeds and before save (and before rollback
  in preview compile); failure goes through `HandleApplyFailure(..., VerificationFailed)`. For
  authoring removals, call `ReapplyPreRemovalState(BP, Journal, true)` after all authoring mutations
  (including connections) so a retained CreateDelegate producer can be re-linked by the same text.
- Preview compile: split `HandleApplyFailure` into shared rollback/verify mechanics. Eligibility gate
  `Status in {BS_UpToDate, BS_UpToDateWithWarnings}`, not blocked, no PIE kept in text layer; if it
  fails, the text layer returns preflight diff with `compile_status:"unavailable"` and
  `verification:{verified:null, skipped:["compile","readback","roundtrip"], message:...}` without
  invoking the coordinator.
  Flow: `ApplyPrepared` -> compile -> readback -> AdditionalReadback (recorded) -> always rollback
  with recovery compile and restoration checks -> capture after state. Outcome:
  `apply_status:"applied"`, `rollback_status:"restored"`, `preview_compile:true`,
  `target_compile_count:1`, `recovery_compile_count:1`; compile failure returns success for dry-run
  with `verification.verified=false`/`COMPILE_FAILED`; a preview readback or round-trip failure is a
  `VERIFICATION_FAILED` command error carrying the compact outcome after rollback, and blocks only
  when rollback verification fails.
  Post-check `revision_after == revision_before` reported as `restored`; if content/generated
  restoration passed but an ancillary fingerprint field (for example `dirty_epoch`) differs, return
  `VERIFICATION_FAILED` naming the differing fields without blocking; dependent Blueprints' dirty
  status is not guaranteed and is documented. New text nodes use the existing placement planner
  from their text links; isolated new nodes land at (0,0) with `UNPLACED_NODE`.

## Apply translation

- Header authoritative: `asset` equals loaded Blueprint object path; `graph` GUID+path resolves via
  `FCortexGraphTree`; explicit selectors must agree (`header_mismatch`).
- Target mutable: root `IsMutableGraphKind` (ubergraph/function/macro/interface_impl) or composite
  child (`SubgraphPath` non-empty); delegate and nested anim graphs refused `INVALID_OPERATION`.
- Empty diff: `apply_status:"unchanged"`, no transaction/compile/save; revision unchanged;
  verification `{verified:true, checks:{no_change:{expected:true,actual:true,pass:true}}}`.
- Patch request: `asset_path=Blueprint->GetPathName()`, deterministic
  `patch_id = FGuid` from `FIoHash(revision_before + canonical input)`, `target.graph_ref{graph_guid,
  subgraph_path}` (graph_guid only + subgraph_path as required by `ResolveGraphByGuid`), the captured
  live `expected_fingerprint`, sorted `nodes` with `client_id=node_guid=<guid>`, `remove_nodes`,
  `disconnect` (removed edges between surviving nodes), `pin_updates` (explicit changed defaults on
  existing nodes), `connections` (node_guid existing / client_id new), `compile`, `save`,
  `dry_run:false`, options `{bAllowExplicitNodeGuids, bAllowNodeRemoval, bPreviewCompile,
  TransactionLabel:"Cortex: Apply Graph Text", AdditionalReadback}`. Pre-check all coordinator diff
  limits before dispatch.
- `dry_run && !compile`: `Preflight(dry_run:true)` only; response includes diff/counts/planned
  diagnostics and `verification:{verified:null, checks:{preflight:{expected:"accepted",
  actual:"accepted",pass:true}}, skipped:["compile","readback","roundtrip"]}`.
- `dry_run && compile`: preview-compile Execute; response includes diff/verification/phase fields,
  `revision_before`/`revision_after` equal; dry_run=true + compile=true is the default.
- Real apply: Execute; response compact outcome + diff_counts + verification + fresh revision/
  fingerprint; failure keeps compact outcome and error_details at top level.
- **AdditionalReadback (fatal round-trip verifier):** re-export the live target graph and require
  node GUID set + family/class match desired, edge set match desired, every explicit default line
  matches re-export, and re-export parses/canonicalizes to itself with no refusals and empty diff
  against live (stable canonical completed document; re-applying is unchanged). Any mismatch rolls
  back and returns `VERIFICATION_FAILED` with up to 16 differing lines in diagnostics.
- Verification block checks: `node_count`, `edge_count`, `explicit_default_count`, `roundtrip`,
  `readback`, `compile` (when requested), `restored` (preview only). `verified` is all-pass;
  `error_code` `COMPILE_FAILED`/`VERIFICATION_FAILED`. Preflight-only and unavailable-preview paths
  use `verified:null` + `skipped` as above.

## Ordered TDD steps

1. **T1 Format module (pure).** Write `Cortex.Graph.Text.Format.*` red tests: canonical sorting,
   node/opaque merge, escaping, lenient input canonical flag, line-numbered syntax refusals,
   version refusal, bounds, duplicate GUID/edge/default, undeclared GUID, nested key order, number
   round-trip. Implement `CortexGraphTextFormat.h/.cpp`; run filter green.
2. **T2 Live extractor/proof.** Red tests fixture each allowlisted family line and opaque cases
   (Sequence with extra pins, split-struct, orphan pin, validated getter, CustomEvent, Composite,
   ConstructObject connected class pin -> opaque, connected Knot and ForEachLoop macro remain
   authorable). Promote `CompareNodeSymbol` as `ComparePlannedNodeSymbol`, extract shared planning
   scope, implement `DescribeLiveNode`, probe-wildcard proof rule and `NodeRemovalBlockedReason`;
   run `Cortex.Graph.Text.Export.*` + `Cortex.Graph.Patch+` regression.
3. **T3 Export command.** Red tests determinism, default representability/native, ConstructObject
   class pin excluded from defaults, connected-pin omission, revision stability/position sensitivity,
   refusals, read-only export, composite graph path, out_path UTF-8 no BOM, and no-mutation proof
   (`is_dirty`, authoring hash, undo buffer and Blueprint subobjects/outer unchanged; no probe
   outered to the Blueprint). Implement `ExportText` + handler registration/schema; green.
4. **T4 Diff command.** Red tests empty diff, add/remove/edge/default/inherited changes, refusal
   reasons in `refusals` (including `unlinked_create_delegate`), base_matches stale, header_mismatch,
   text_path input, out_path report, and no-mutation proof. Implement `DiffText`; green.
5. **T5 Patch internal extensions.** Red tests public apply_patch still refuses internal fields,
   explicit GUID create/readback/collisions, removal journal under apply/readback/compile fault seams
   with restored identity/links/order/defaults, removal readback fault rollback, AdditionalReadback
   failure rollback, disconnect+pin_update in one public apply_patch, and pre-checked diff limits.
   Implement options overload, explicit GUID, removal, AdditionalReadback, reorder; green then full
   `Cortex.Graph.Patch+`, `Cortex.Graph.Migration+`, retarget/interface suites.
6. **T6 Preview compile.** Red tests clean and dirty-before packages, compile failure, BS_Dirty
   unavailable, verification_failure block, no undo entry, fingerprint/status/dirty unchanged,
   nothing saved, and post-check revision-difference handling (`VERIFICATION_FAILED` without block).
   Implement preview mode and rollback helper; green.
7. **T7 apply_text command.** Red tests:
   - no-op roundtrip; add+edge+default explicit GUID apply then fresh export is canonical/stable and
     re-applying fresh export is `unchanged`; remove+rewire+inherit default; composite path;
     placement auto-layout for linked nodes and `UNPLACED_NODE` for isolated new node;
   - refusal inputs before any mutation: `node_retyped`, `opaque_retyped`, `opaque_create`,
     `native_default_edit`, `default_on_connected_input`, `not_default_pin`, `not_text_authorable`,
     `not_round_trippable`, `removal_blocked`, `unlinked_create_delegate`, `header_mismatch`, stale
     revision, missing `expected_revision`, `text` and `text_path` both/neither, `text_path` outside
     allowed root, read-only graphs, blocked asset, PIE, `BS_Error`, diff limits (nodes/removals/
     pin_updates/connections/disconnect/64 KiB request), save without compile; each proves dirty
     flag/undo buffer unchanged;
   - lenient input (CRLF, lowercase GUIDs, aliases, case-insensitive pins) equal to live applies as
     `unchanged`;
   - compile-failure rollback, verifier fault rollback, dry-run no-compile (`verified:null` +
     skipped), dry-run compile (default), save/post-save verified, verification block shape and
     `verified:null` unavailable path.
   Implement ApplyText, AdditionalReadback round-trip verifier, response; green.
8. **T8 Handler schema + Python.** Register commands/guards/descriptions (including public
   apply_patch description reorder note); update `tcp_client.py`, add `graph_text_boundary.py`, route
   in `routers.py` including `core_cmd` batch refusal of `graph.apply_text` alongside
   `graph.apply_patch`, policies in `response.py`, mcp_limits in `operation_schema.py`; refresh
   capabilities cache/fixture + `sync_fallback.py`; add `MCP/tests/test_graph_text_commands.py`
   (schema, oversized export out_path hint, applied response never truncated, send_command_once
   unknown outcome, read invalidation, batch refusal, mcp_limits, pagination refusal); run relevant
   Python suite.
9. **T9 Live scenario + docs.** Add `MCP/tests/test_graph_text_scenario.py`; README/design/impl;
   parent system docs; cortex-toolkit sync + resource guidance for apply_patch reorder + surface
   fixture; verification report.
10. **T10 Final gate.** Regenerate LSP compile db (new files); full MSVC editor build; run
    `Cortex.Graph+` (`-Timeout 600`, check found vs started and raw log warnings); Python non-e2e
    suite; Clang gate on every changed/added translation unit; live scenario once. Check zero warnings
    and no stray test content.

## Verification commands

- Build: `export DOTNET_ROOT="$UE_58_PATH/Engine/Binaries/ThirdParty/DotNet/10.0/win-x64" && ... UnrealBuildTool.exe CortexSandboxEditor Win64 Development -Project="D:/UnrealProjects/CortexSandbox/CortexSandbox.uproject" -WaitMutex -FromMsBuild`
- Native: `powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Graph+' -Timeout 600 }"`
- Python: `cd Plugins/UnrealCortex/MCP && uv run --no-sync pytest tests/ -m "not e2e and not scenario and not stress" -q --basetemp=D:/UnrealProjects/CortexSandbox/Saved/task/pytmp`
- Clang: `python cli/clang/clang-syntax-check.py <changed .cpp files>`

## Risks

- Preview compile rollback must not block assets on stale generated state; Status gate + shared
  tested rollback helper + fault tests mitigate. Observable transient notifications/reinstancing are
  documented.
- Export probe construction cost up to 2048 nodes; one planning scope per command, timed in T3.
- Reordering disconnect before pin_updates + HandleApplyFailure refactor touch shared patch code;
  full Patch/Migration/Interface/Retarget regressions required.
- `%.17g` real literals are ugly but exact and stable; private/unclear fields stay opaque.
- Asset-wide revision makes any unrelated asset edit stale; same strictness as apply_patch.
