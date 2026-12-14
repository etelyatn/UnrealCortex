# Issue 370: round-trippable graph text format — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/370

## Problem and acceptance

Blueprint graph authoring is node-by-node: a small graph takes dozens of `graph.add_node` /
`graph.connect` calls, and the result is not a reviewable text document. The request adds a canonical
text form for one graph that can be exported, edited, diffed and written back under the existing
fingerprint guard, while the structured commands remain the default for single-node edits.

Acceptance:

1. `graph.export_text {asset_path, graph selector}` returns canonical text, a `revision` and the
   existing fingerprint. The text is deterministic (sorted, stable) and round-trips byte-for-byte:
   `apply_text` on an export is a no-op whose fresh export is byte-identical; after applying an
   accepted edit, a fresh export is the canonical completed document (canonical input plus inherited
   or constructor defaults and engine-resolved pins), and applying that fresh export is a no-op with
   a byte-identical re-export. See "Round-trip verification" below for the fatal checks.
2. `graph.diff_text {asset_path, text|text_path, graph selector?}` reports structured added, removed,
   changed nodes and edges (plus default changes) without mutating, and names refusals without failing
   the read.
3. `graph.apply_text` applies everything or nothing through the existing patch coordinator: one
   transaction, one optional compile, authoritative readback, journaled rollback, explicit save,
   and the same fingerprint stale-write guard as `graph.apply_patch`. A stale `expected_revision` is
   refused before any mutation; the revision binds both the text and the fingerprint fields, and the
   same captured fingerprint object is passed to the coordinator's `expected_fingerprint` guard.
4. `dry_run=true` returns the would-be diff; with `compile=true` (the default) it also returns the
   real compilation result for the would-be state while restoring the asset. `dry_run=true` with
   `compile=true` performs apply -> compile -> readback -> verified rollback; pass `compile=false`
   for a pure preflight diff. This default is stated in the command description because it differs
   from `graph.apply_patch`'s no-compile preview (the issue requires the compilation result).
5. The apply response carries a `verification` block shaped like the Python composites'
   `VerificationResult.to_dict()`: `{verified, checks:{name:{expected,actual,pass}}, skipped?,
   error_code?, message?}`. Preflight-only dry runs and unavailable preview compilation use
   `verified:null` plus `skipped` instead of pretending a live verification ran.
6. Scope is one Blueprint graph per call (root user graph or composite child; nested Animation
   Blueprint graphs and delegate graph signatures export read-only and are refused for apply).
   Material graphs and whole-asset export are not part of this issue.

## Approaches considered

1. **Text front end over `graph.apply_patch` (chosen).** Parse/canonicalize the document, compare it
   with a live canonical snapshot, translate the diff into one patch request, and let the tested
   coordinator own planning, transaction, compile, readback, rollback, block guard, and save.
   Extend the coordinator with internal-only options for explicit node GUIDs, node removal and
   preview compile; the public `graph.apply_patch` contract is unchanged.
2. **A second mutate/journal/rollback engine for text.** Rejected: it duplicates
   `FGraphPatchJournal`, `RestoreJournal`, recovery compile, generated-state digest, block handling
   and the stale guard — the exact machinery this issue says to reuse.
3. **Compile a transient duplicate Blueprint for dry-run compilation.** Rejected: self-referencing
   classes, widget trees, SCS bindings and anim Blueprints compile differently in a duplicate; it
   would also create and collect a second generated class.
4. **JSON document instead of a line format.** Rejected for the public `text` field: line-oriented
   declarations produce clean line diffs and remain small; JSON is still used for the structured
   values inside a line (params, default literals), so there is one escaping/canonical-number rule.

## Decision: canonical text format v1

UTF-8 without BOM, LF line endings, one trailing LF, single ASCII spaces between tokens. JSON string
and object values are written by the Core canonical serializer (sorted object keys), so a line is
stable and hashable.

```
cortex-graph-text 1
asset "<blueprint object path>"
graph <GUID> "<root-relative graph path>"
node <GUID> <Family> <json-object params>          # authorable node
opaque <GUID> <json-string class path>             # preserved but not constructible
default <GUID> <json-string pin> <json-object literal>
edge <GUID> <json-string out pin> <GUID> <json-string in pin>
```

- `GUID` is the engine `FGuid::ToString()` form; the parser accepts lowercase and normalizes.
- Node/opaque lines are merged and sorted by GUID; default lines are sorted by `(guid, pin)`; edge
  lines by `(from guid, from pin, to guid, to pin)`. Ordering uses case-sensitive ordinal compare.
- `Family` is the node contract's canonical family token (`CallFunction`, `VariableGet`,
  `VariableSet`, `Event`, `ComponentBoundEvent`, `DynamicCast`, `MacroInstance`, `SwitchEnum`,
  `ConstructObject`, `IfThenElse`, `ExecutionSequence`, `Self`, `Knot`, `MakeArray`,
  `SwitchInteger`, `SwitchString`). Alias spellings accepted by `ResolveFamily` normalize to the
  canonical token.
- The document excludes layout, node comments, enabled state, breakpoints/watches, pin advanced
  flags, hidden pin state and subgraph contents. A composite node is `opaque`; its body is its own
  graph and is exported by addressing it.
- Parser leniency: CRLF, blank lines, `#` comments, arbitrary line order, runs of spaces, lowercase
  GUIDs, family aliases, and case-insensitive pin names resolved to the real pin. Everything else is
  `INVALID_FIELD` with `details{reason:"syntax", line, message}`.
- Text bounds: 4 MiB UTF-8, 65,536 lines, 64 KiB per line, node lines <= `MaxScannedNodes` (2048
  per graph for export). Apply additionally enforces the coordinator's per-request bounds:
  `MaxNodes=64` for added nodes, removed nodes and pin updates; `MaxEdges=256` for connections and
  256 for disconnects; normalized patch request <= 64 KiB; and the whole-asset node scan <=
  `MaxScannedNodes=2048`. The text layer pre-checks these before calling the coordinator and refuses
  `LIMIT_EXCEEDED` with `details{field, limit, actual}`.
- Header is authoritative for target identity: the `asset` line must equal the loaded Blueprint's
  object path; the `graph` GUID+path must resolve to one graph. Explicit selectors, when supplied,
  must agree with the header (`header_mismatch` otherwise).

### Authorable nodes vs opaque nodes

Export marks a node authorable only when a round-trip proof passes:

1. its family is allowlisted and a live extractor produces canonical params;
2. `FCortexGraphNodeContract::Validate` accepts the family/params against the Blueprint;
3. the patch coordinator's canonical node-symbol comparator matches expected and actual live state;
4. a probe node built from the params in a shared transient planning scope has the same pin shape as
   the live node: same `(name, direction, hidden)` set, no live sub-pins or orphaned pins, and equal
   canonical pin signatures for pins that are non-wildcard on the probe. A probe-wildcard pin whose
   live type is concrete is accepted only when the live pin is linked (the type came from the
   connection), so connected Knots and wildcard macro instances such as ForEachLoop remain
   authorable.

Construction-identity pins are not default lines: for `ConstructObject` the class pin is the node's
`class` param, and a live `ConstructObject` whose class pin is connected is `opaque` (its class
identity comes from the edge, not the params). Anything else not proven authorable is emitted
`opaque <guid> <class path>`. A live node's class and canonical params are its identity in the text:

- new `node` GUID: constructible only when it satisfies the proof after construction, else
  `not_round_trippable`;
- existing `node` GUID: family/params must equal the live canonical definition; changing them is
  `node_retyped` (remove the node and add a replacement with a new GUID instead); a `node` line on a
  GUID whose live state exported `opaque` is `not_text_authorable`;
- existing `opaque` GUID: class path must match, else `opaque_retyped`; new opaque GUID is
  `opaque_create`;
- opaque nodes still expose editable edges and representable pin defaults.

Removal reuses the reviewed prune ownership predicate (new shared helper
`FCortexGraphMigrationOps::NodeRemovalBlockedReason`): terminator, bound-subgraph/structural and
blocked-class reasons, with the reviewed additional-node admissions. In particular event/function
terminators, composite/timeline/tunnel nodes and non-admitted delegate/async classes are refused with
`removal_blocked`. Omission from the text is a removal request (the complete text is the reviewed
state); classes admitted by `AdditionalNodeClassReason` (Knot, MacroInstance, latent CallFunction and
the admitted delegate nodes) are therefore removable by omission when all other checks pass.
Removing an event or other blocked node is an explicit non-goal: use structured removal/migration
commands. Diff and preflight also predict the `ReapplyPreRemovalState(..., true)` refusal when
removing nodes would leave a retained `CreateDelegate` producer without a delegate link
(`unlinked_create_delegate`).

### Defaults

Export emits one `default` line for each input pin that is unconnected, not exec/hidden/orphaned/sub-pin,
and has a stored value (`DefaultValue`, `DefaultObject` or `DefaultTextValue`). The literal is the
tagged descriptor from `FCortexGraphPinDefaults::ReadDefault` only if `CompareAppliedLiteral` proves it
exactly matches the live pin; otherwise it is read-only `{"kind":"native","value":"<raw DefaultValue>"}`
(for structs, int64 beyond 2^53, and any other value without a lossless tagged literal).

Semantics:

- an explicit `default` line is an override: `pin_updates` on an existing node, `defaults` on a new
  node;
- an omitted default line inherits the live default for an existing node (including one revealed when
  an edge is removed) or the constructor default for a new node; `diff_text` lists inherited defaults;
- default on an input that has an edge in the final text: `default_on_connected_input`;
- `native` line changed or on a new node: `native_default_edit`;
- line on an exec, output or hidden pin: `not_default_pin`;
- clearing a stored default to empty is not expressible in v1.

### Revision and stale guard

```
revision = "cgt1-" + IoHash(UTF8(
    canonical_text + "\n" +
    SerializeCanonicalJson({graph_authoring_version, graph_authoring_hash,
        package_saved_hash, is_dirty, dirty_epoch, not_ready})))
```

`compiled_signature_crc` is excluded because `ValidatePrecondition` does not compare it. One revision
binds the exact canonical text and the exact stale-relevant asset state: a fresh fingerprint paired
with stale text, or fresh text paired with a stale asset, both fail.

- `export_text` returns `revision` and the existing `fingerprint` object.
- `apply_text` requires `expected_revision` (string). A mismatch is `STALE_PRECONDITION` with
  `details.current_revision`. The fingerprint object captured for the revision computation is passed
  unchanged as the patch request's `expected_fingerprint`, so `FCortexGraphFingerprint::ValidatePrecondition`
  still guards the final write.
- The public `apply_text` contract does not take a separate `expected_fingerprint`; the revision is
  the single guard and includes the fingerprint fields (`expected_fingerprint` is reused internally,
  as the issue requires).
- Any unrelated asset edit moves `graph_authoring_hash` and makes the text stale, exactly like
  `graph.apply_patch`; callers re-export.

## Commands

### `graph.export_text` (read, RollbackSafe)

Params: `asset_path`; graph selectors identical to `get_subgraph` (`graph_name` default `EventGraph`,
`graph_guid`, `graph_path`, `subgraph_path`); optional `out_path`.

Inline: `{asset_path, graph_guid, graph_path, graph_kind, mutable, text, revision, fingerprint,
counts:{nodes, opaque, defaults, native_defaults, edges}}`.
With `out_path`: writes raw canonical text via the safe file contract (UTF-8 no BOM) and returns the
same identity/counts plus `out_path` and `bytes`.

Refusals: unready class context (`INVALID_OPERATION`), > 2048 nodes (`LIMIT_EXCEEDED`), invalid or
duplicate node GUIDs (`INVALID_OPERATION` with `details.nodes`), duplicate `(pin name, direction)` on
one node (`details.ambiguous_pins`), link to an invalid node. Read-only graphs export with
`mutable:false`.

### `graph.diff_text` (read, RollbackSafe)

Params: `asset_path`; `text` xor `text_path`; optional selectors; optional `expected_revision`;
optional `out_path`.

Returns `{asset_path, graph_guid, graph_path, mutable, revision, fingerprint, base_matches?,
canonical, applicable, diff:{nodes:{added,removed}, defaults:{set,inherited},
edges:{added,removed}}, counts:{nodes_added,nodes_removed,defaults_set,defaults_inherited,
edges_added,edges_removed}, refusals:[...]}`. `base_matches` is present only when
`expected_revision` is supplied and never refuses. Retypes, opaque creation, blocked removal and
default refusals are reported in `refusals` (bounded 64 + omission marker) instead of failing the
read. `out_path` writes the complete JSON report via the safe file contract and returns only a
bounded summary (identity, revision, fingerprint, `base_matches?`, `canonical`, `applicable`,
`counts`, `refusal_count`, `out_path`, `bytes`) without `diff`/`refusals` arrays, so the size
remedy actually bounds the inline reply. `diff_text` also runs the same per-request plus 64 KiB
request-size limit checks as apply, reporting a `limit` refusal and `applicable:false`.

### `graph.apply_text` (write, not RollbackSafe, blocked-asset guarded)

Params: `asset_path`, `text` xor `text_path`; optional selectors; required `expected_revision`;
`dry_run` default true; `compile` default true; `save` default false (`save=true` requires
`dry_run=false` and `compile=true`). **A default call is a dry run that also compiles and rolls back**
because `dry_run=true` + `compile=true`; pass `compile=false` for pure preflight diff. This is stated
in the command description (the issue requires `dry_run` to return the compilation result; unlike
`graph.apply_patch`'s no-compile preview).

Result mirrors the compact patch outcome plus text fields:

```
{asset_path, graph_guid, graph_path, dry_run, preview_compile, changed,
 apply_status, compile_status, readback_status, rollback_status, save_status, post_save_status,
 target_compile_count, recovery_compile_count, saved, blocked,
 revision_before, revision_after, fingerprint_before, fingerprint_after, dirty_before, dirty_after,
 diff_counts:{...}, diff:{...}            # diff only when dry_run=true
 verification:{verified, checks:{name:{expected,actual,pass}}, skipped?, error_code?, message?},
 diagnostics:[...], error_details?}
```

A real apply returns only `diff_counts`, never diff lists, so an applied outcome cannot exceed the
MCP 40k budget after mutation. Empty diff returns `apply_status:"unchanged"` with no transaction,
compile, or save. Refusals that happen before a coordinator outcome exists (params, syntax, header,
revision guard, diff/authorability refusals) are standard error payloads with `details.reason` and a
bounded `details.refusals` list (first refusal as the message). Refusals/apply failures from the
coordinator keep the compact outcome at the top level and put the native cause under `error_details`.

## Patch coordinator internal extensions

Public `graph.apply_patch` params/behavior stay unchanged except one widening reorder. A new internal
`FCortexGraphPatchInternalOptions` overload of `Preflight`/`Execute` carries:

- `bAllowExplicitNodeGuids`: accepts `nodes[].node_guid`. `client_id` is the 32-hex GUID; the
  explicit GUID becomes the planned identity, bypassing reuse/replay. Zero/invalid GUID, duplicate,
  existing anywhere in the asset, or also listed in `remove_nodes` are refused.
- `bAllowNodeRemoval`: accepts `remove_nodes:[guid]` (<= `MaxNodes`). Preflight resolves each GUID in
  the target graph, applies `NodeRemovalBlockedReason`, drops its clone from the planning graph and
  refuses any endpoint/default update referencing it. Apply runs the prune sequence: capture
  pre-removal state, `JournalNodeRemoved` + `FBlueprintEditorUtils::RemoveNode(BP, Node, true)`,
  assert absent. Readback compares removals absent asset-wide with a fault seam. `compile=false`
  publishes the staged-compiler diagnostic when an admitted removed node is compiler relevant.
- `bPreviewCompile`: apply -> compile -> readback -> AdditionalReadback -> always rollback via the
  shared rollback/recovery helper; outcome reports `compile_status`, `readback_status`,
  `rollback_status:"restored"`, `target_compile_count:1`, `recovery_compile_count:1`. Target
  compile failure is a successful dry-run answer with `verification.verified=false`/
  `COMPILE_FAILED`. A preview readback mismatch or AdditionalReadback round-trip failure is a
  `VERIFICATION_FAILED` command error carrying the compact outcome after rollback; the asset is
  blocked only when rollback verification fails.
- `AdditionalReadback` callback invoked after coordinator readback and before save (and before
  rollback in preview compile); failure triggers the normal rollback. The text layer uses it as the
  fatal round-trip verifier (below).

Authoring order becomes (preflight and apply identical): layout shifts -> remove_nodes -> nodes ->
disconnect -> pin_updates -> connections. Moving disconnect before pin_updates only widens
`apply_patch`: an input can now be disconnected and receive a default in the same patch. The public
`apply_patch` parameter description, README and toolkit guidance are updated for this reorder.

New text nodes have no explicit position/placement, so the coordinator's existing placement planner
positions them from their text links (exec insertion, pure source left of consumer, single-neighbour
side). A new node with no relation to the graph lands at (0,0) with the existing `UNPLACED_NODE`
diagnostic; layout is not in the text format.

Preview compile is gated on `Status in {BS_UpToDate, BS_UpToDateWithWarnings}`, not blocked, no PIE.
Otherwise the text layer does not invoke the coordinator; dry-run returns its preflight diff with
`compile_status:"unavailable"`, a diagnostic, and `verification:{verified:null,
skipped:["compile","readback","roundtrip"], message:"..."}`. Documented observable side effects of
preview compile: transient dirty notifications (possible source-control checkout prompt), dependent
Blueprint recompile/reinstancing, editor UI refresh, cleared breakpoints/watches on removed nodes.
Guaranteed unchanged for the target asset: authoring hash, generated state digest, dirty flag,
status, fingerprint, revision, undo history, and nothing saved. Dependent Blueprints' status/dirty
flags are not guaranteed. After rollback, if content verification passed but the computed revision
differs from before (for example an ancillary fingerprint field such as `dirty_epoch`), report
`VERIFICATION_FAILED` with the differing fields but do not block the asset; rollback verification
already proves content/generated restoration or blocks.

## Apply pipeline and verification

1. Validate params, load the Blueprint, parse text, resolve the header graph, cross-check `asset` and
   selectors, compute live snapshot and revision and validate `expected_revision`.
2. Refuse read-only targets (nested anim graphs, delegate signatures) with `INVALID_OPERATION`.
3. Compute diff/refusals; refuse unsupported changes (`node_retyped`, `opaque_retyped`,
   `opaque_create`, `not_text_authorable`, `not_round_trippable`, `native_default_edit`,
   `default_on_connected_input`, `not_default_pin`, `removal_blocked`).
4. Build one internal patch request: deterministic `patch_id`, `target.graph_ref{graph_guid,
   subgraph_path}`, live `expected_fingerprint`, added nodes with explicit GUID+client_id+params+
   defaults, sorted `remove_nodes`, surviving `disconnect` edges, `pin_updates` for explicit changed
   defaults on existing nodes, `connections` (client_id for new nodes, node_guid for existing).
5. `dry_run && !compile`: `Preflight` only. `dry_run && compile`: preview-compile Execute. Otherwise:
   Execute with compile/save flags.
6. **Round-trip verification (AdditionalReadback, fatal):** re-export the live graph after the
   coordinator's readback and require:
   - the node GUID set and each node's family/class match the desired document (new/removed nodes
     included);
   - the edge set matches the desired document;
   - every explicit default line in the desired document matches the re-export (canonical literal
     comparison);
   - the re-export parses, canonicalizes to itself, has no refusals, and its diff against the live
     graph is empty (re-applying the fresh export would be `unchanged`).
   Any mismatch is fatal: rollback + `VERIFICATION_FAILED` with up to 16 differing lines in
   diagnostics. This makes the canonical completed document operationally the fresh re-export:
   accepts canonical edited text, produces a stable canonical document, and re-applying it is a
   byte-identical no-op. There is no non-fatal `text_match` check.
7. Verification block checks: `node_count`, `edge_count`, `explicit_default_count`, `roundtrip`,
   `readback`, `compile` (when requested), `restored` (preview only). `verified` is true only when
   every check passed; `error_code` is `COMPILE_FAILED` or `VERIFICATION_FAILED`, and is omitted when
   a coordinator refusal (for example `STALE_PRECONDITION` or `LIMIT_EXCEEDED`) is reported through
   the top-level error. Preflight-only dry
   runs report `verified:null` with `checks:{preflight:{...}}` and `skipped:["compile","readback",
   "roundtrip"]`; unavailable preview compile reports `verified:null` with
   `skipped:["compile","readback","roundtrip"]` and a message. No-op `unchanged` applies report
   `verified:true` with a `no_change` check.

## Command schema, MCP, and docs impact

- `FCortexGraphCommandHandler::GetSupportedCommands()` publishes the three commands with full
  descriptions (round-trip, family allowlist, opaque/removal/default policies, revision, preview
  compile side effects, limits, out_path/text_path). `export_text`/`diff_text` are `.RollbackSafe()`;
  `apply_text` is added to the blocked-mutation guard and `DecorateParamRefusal`.
- Python MCP: `graph.apply_text` routed through a new one-shot-safe boundary (`send_command_once` for
  real applies, unknown-outcome message on post-dispatch connection loss; pagination fields refused);
  `graph.apply_text` is also refused inside `core_cmd(batch/batch_query)` alongside
  `graph.apply_patch`; `export_text`/`diff_text` classified read-only in `tcp_client`;
  complete-or-refuse policies name `out_path`/`text_path`; `operation_schema` publishes
  `mcp_limits`; capabilities fixture and `_fallback_generated.py` regenerated from the editor.
- Docs: plugin design+impl (this pair), README Text authoring paragraph, verification report;
  parent `docs/systems/cortex-graph.md` + `docs/systems/INDEX.md` update; cortex-toolkit
  resource/skill guidance + repinned MCP surface fixture. No new command error codes; sub-reasons go
  in `details.reason`.
- Version bumps are separate patch-bump commits in each shipping repository.

## Non-goals

Whole-asset export; public `node_guid`/`remove_nodes`/preview-compile in `apply_patch`; in-place node
retyping or param edits; creating opaque nodes (CustomEvent, Composite, Timeline, arbitrary classes);
removing event/function terminators and other removal-blocked classes through text (use structured
commands); struct literal authoring (native defaults are read-only); clearing a stored default;
layout, comments, enabled state and breakpoints in text; writing to nested Animation Blueprint or
delegate graphs; Material graphs; a new cortex-toolkit example fixture.
