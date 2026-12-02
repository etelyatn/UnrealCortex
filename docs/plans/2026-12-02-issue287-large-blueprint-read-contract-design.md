# Issue 287 design: large-Blueprint read contract

**Request:** [UnrealCortex#287](https://github.com/etelyatn/UnrealCortex/issues/287), reported against 0.4.31
on macOS and rechecked here against `origin/main` 0.4.47 (`c7c00a2d`). Four items:

1. `umg.get_tree` has no `out_path`; a large tree must come back inline.
2. `graph.get_subgraph` refuses an inline result over 40000 characters but the refusal does not name `out_path`.
3. `blueprint.export_migration_analysis` requires `out_path`, unlike similar read commands.
4. `blueprint.rename_member`'s `dependents` plan lists asset referencers and child Blueprints that do not use the
   member, with an empty `references` array.

## Current behavior (source audit, 0.4.47)

| Item | Current source | Gap |
|---|---|---|
| 1 | `FCortexUMGWidgetTreeOps::GetTree` (`CortexUMGWidgetTreeOps.cpp:799`) reads `asset_path`, `include_property_bindings`, `depth`/`max_depth`/`max_nodes`/`names_only`; it writes nothing. The command table declares those params only (`CortexUMGCommandHandler.cpp:243`). The MCP complete-or-refuse policy for `umg.get_tree` names `depth`/`max_nodes`/`names_only`/`get_widget` (`MCP/src/cortex_mcp/response.py:69`). | No file-output route. A tree that exceeds `MAX_RESPONSE_CHARS` (40000) is refused by the Python layer with no way to retrieve the complete tree in one call. |
| 2 | `graph.get_subgraph` already accepts `out_path` (`CortexGraphTraceOps.cpp`), and its refusal policy says "Pass 'out_path' to write the complete response to a file and get a summary..." (`response.py:74`). `CortexGraphTraceOps::GetSubgraph` writes the complete response and returns `out_path`, `node_count`, `edge_count`, `bytes`. | Already resolved. The Python tests `test_get_subgraph_oversized_refusal_names_out_path` and `test_graph_subgraph_explicit_node_read_is_never_silently_truncated` pass on this base. No code change. |
| 3 | `FCortexBPMigrationExportOps::ExportMigrationAnalysis` (`CortexBPMigrationExportOps.cpp:194`) always writes a JSONL file plus `<out_path without extension>.index.json` (`:224`). `FCortexBPAssetEnumeration::ParseRequest` requires `out_path` (`CortexBPAssetEnumeration.cpp:23`), shared with `compile_all`. The command table marks `out_path` required (`CortexBPCommandHandler.cpp:547`). | Small exports still require a temporary file. Inline and file modes have no shared 40000-character rule. |
| 4 | `FCortexBPRenameMemberOps::FPlan::AppendTo` (`CortexBPRenameMemberOps.cpp:144`) serializes every `FCortexBPDependentHit` in `Dependents`. The scan (`CortexBPDependentScan.cpp:271`) drops asset referencers with zero references but deliberately keeps every derived child, so children with `references: []` appear in the plan. | The plan is noisy: entries that need no retargeting are indistinguishable from checklist entries. |

## Decisions

### 1. `umg.get_tree`: optional `out_path` with the same summary shape as other file reads

- Add optional `out_path` to the command table. Resolve it through `FCortexSafeFileContract::ResolveWritePath`
  before any asset work, so a bad path is refused with the safe-file error without loading the Widget Blueprint.
- When present, write the complete tree document (root, counts, reasons, binding inventory, fingerprint) with
  `FCortexSafeFileContract::WriteJsonReportAtomic` and return only a summary:
  `asset_path`, `out_path`, `total_widgets`, `returned_widgets`, `tree_complete`, `bytes`.
- The existing native refusal for an oversized `include_property_bindings` response stays as a safety net when
  `out_path` is absent; file output bypasses it because the complete payload is written to disk. That envelope
  gains `hint: "Pass out_path to write the complete tree, including the binding inventory, to a file."`
- Inline reads keep the existing MCP 40000-character complete-or-refuse policy. Its suggestion gains
  `out_path` first, then the existing narrowing selectors. This is the same rule `graph.get_subgraph` already
  uses: the native owner returns the complete payload, and the MCP layer refuses an oversized inline response
  naming the file-output route.
- The MCP property-binding read branch (`routers.py`) currently calls `format_response` without the qualified
  command, so `umg.get_tree` reads with `include_property_bindings=true` bypass the policy. Pass the qualified
  command there, and when the `property_binding_state` refusal applies to `get_tree`, add an `out_path`
  suggestion. `get_widget` has no file route and keeps its existing wording.

### 2. `graph.get_subgraph`: no change

The current base already names `out_path` in the refusal and has regression coverage. The issue evidence is
older than #274; the delivery records this item as already resolved rather than adding a second message.

### 3. `blueprint.export_migration_analysis`: optional `out_path` with an inline result and the shared 40000 ceiling

- `FCortexBPAssetEnumeration::ParseRequest` gains a `bRequireOutPath` argument (default `true`).
  `compile_all` keeps its required-report contract; `export_migration_analysis` passes `false`.
- With `out_path`, behavior is unchanged: write the JSONL rows and the index as one atomic pair and return
  `out_path`, `index_path`, `totals`, `by_type`, `first_failures`.
- Without `out_path`, return the same two documents inline:
  `assets` (the JSONL row objects, sorted by `asset_path`), `index` (the index document with request fields,
  totals, by_type and per-asset summary rows), `totals`, `by_type`, `first_failures`. Neither `out_path` nor
  `index_path` is present.
- A whole-project inline call must not analyze every Blueprint and then refuse. While building the inline
  rows, keep a running serialized length; stop before the row that would push the document over 40000
  characters, collect garbage for whatever was loaded, and return a bounded
  `RESPONSE_TOO_LARGE` envelope (`reader_complete:false`, `enumerated` = requested assets + not-found paths,
  `analyzed` = assets processed including the one that overflowed, `by_type` from the registry tags of every enumerated asset,
  `max_response_chars: 40000`, `hint: "Pass out_path to write the JSONL export and its index to files."`).
  This mirrors `blueprint.export_text_inventory`'s native bound while avoiding the wasted whole-prefix run.
- File mode is unchanged and always analyzes the whole request.
- Add `blueprint.export_migration_analysis` to the MCP complete-or-refuse policy so the rare wrapper-overflow
  case still names `out_path`.
- No pagination: the issue asks for the same size rule, not a new page contract.

### 4. `blueprint.rename_member`: `dependents` is a member-reference checklist

- `FPlan::AppendTo` emits a dependent only when `References.Num() > 0` or `bUnscanned`. Unscanned entries stay
  visible because they are actionable risk, not noise.
- Every dependent still takes part in the existing safety checks (child name declarations, function overrides,
  level scripts, save-game findings). A child with no member references and no collision is simply not a
  checklist entry; a child that collides or overrides is named in the `blocking` item, which is where the
  caller must act.
- `FCortexBPDependentScan` keeps its documented "children are always reported" contract; only the rename plan's
  JSON view changes. Adopt/swap SCS plans keep their current dependents output.
- Reconciliation with the report: asset referencers with zero references have been dropped since `86011f0b`
  (v0.4.3), and loaded unsaved referencers are scanned by dependency. On 0.4.31 the empty entries were derived
  children (the scan deliberately keeps every child) and unscanned hits. The fix therefore targets children,
  not referencers, and keeps unscanned hits visible.

## Non-goals

- Changing `compile_all`'s required report file.
- Removing child safety checks or changing `FCortexBPDependentScan`.
- Changing the native graph response or adding a native `graph.get_subgraph` size refusal.
- Pagination or partial inline export results; an oversized inline request refuses whole.
- Changing `umg.get_tree` traversal semantics, fingerprinting, or binding inspection.

## Verification

| Criterion | Minimal proof |
|---|---|
| 1. `umg.get_tree` file output | New `Cortex.UMG.GetTree.FileOutput`: inline and file documents carry the same tree/fingerprint; summary fields and `bytes`; outside-root refusal; bad path refused before a missing asset. Python `test_umg_tree_oversize_read_refuses_naming_tree_selectors` names `out_path`. |
| 2. `graph.get_subgraph` refusal | Existing `test_get_subgraph_oversized_refusal_names_out_path` and `test_graph_subgraph_explicit_node_read_is_never_silently_truncated` pass; no code change. |
| 3. Export inline/file rule | Updated `Cortex.Blueprint.MigrationExport.Refusals` (the old "missing out_path" case is removed) plus `Cortex.Blueprint.MigrationExport.Inline`: inline `assets` equal the JSONL rows, `index` present, no paths; a wide Blueprint inline refuses with the 40000 envelope and out_path hint; a multi-wide prefix stops with `analyzed < enumerated`; the same request with `out_path` succeeds and writes the pair. |
| 4. Rename dependents | `Cortex.Blueprint.RenameMember.Refusals` and `.SaveGame`: a child with no member references is absent from `dependents`; a child that references the member stays listed with `reference_count > 0`; a child collision is named in `blocking`. |
| Integration | `Cortex.UMG+`, `Cortex.Blueprint+`, Python fast suite, Clang syntax gate on changed C++. |
