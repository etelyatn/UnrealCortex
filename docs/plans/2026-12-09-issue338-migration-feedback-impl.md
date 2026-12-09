# Issue 338 implementation guide

Design: [2026-12-09-issue338-migration-feedback-design.md](2026-12-09-issue338-migration-feedback-design.md).

## Steps

1. **Red:** one focused test per reported behavior, each watched failing for its item:
   - `Cortex.Blueprint.Search.CallNodes` (extended): a context-line fragment matches and `value` carries the full title.
   - `Cortex.Reflect.Usages.MemberOwner`: an unrelated Blueprint's own same-named variable is not a read; a derived Blueprint's inherited variable still is.
   - `Cortex.Reflect.Usages.PropertyAccess`: a `K2Node_PropertyAccess` path resolving `K2_GetActorLocation` is reported as `property_access`.
   - `Cortex.Blueprint.Discovery.Defaults.InstanceOnlyReference`: discovery lists an actor-reference variable with `editable_on_template: false` and a complete page.
   - `Cortex.Graph.Authoring.Migration.Rewire.FirstPreviewHash`: the edge-less preview token is accepted by an apply carrying the published edges; the reviewed preview republishes the same token.
   - `Cortex.Blueprint.AdoptMember.Apply.ReportsDirtiedPackages`: a package marked clean and dirtied during the apply appears in `dirty_packages` (test hook), with `dirty_instruction`.
   - `Cortex.Blueprint.RecompileDependents.ReportsDirtiedPackages`: same contract for the dependent compile.
   - `Cortex.Level.Lifecycle.OpenLevel.AssetPathAlias`: `asset_path` reaches validation/lookup; neither name is `INVALID_FIELD`.
2. **Green:**
   - `CortexBPSearchOps.cpp`: the node-title branch matches the complete `FullTitle` and publishes it as `value`.
   - `CortexReflectNodeRefs.{h,cpp}`: `GetVariableMemberOwner` (member parent/self context, local scopes excluded) and `ForEachPropertyAccessFunction` (class-name recognition, reflected `Path`, `PropertyAccessEditor` resolution).
   - `CortexReflectOps.cpp`: variable sites compare the resolved owner; property-access segments compare function name and authoritative owner and emit `property_access`.
   - `CortexBPClassDefaultsOps.cpp`: discovery excludes only `CPF_Deprecated`; `BuildDiscoveryPropertyInfo` emits `editable_on_template: false`.
   - `CortexGraphPatchOps.cpp`: remove `awaiting_approval` from the call-output plan before hashing and re-attach it after, like `retarget_calls`.
   - `CortexBPDirtiedPackageTracker.h`: the tracker extracted from the guarded run, plus `BuildNewlyDirtyPackages` and the shared instruction.
   - `CortexBPGuardedRun.{h,cpp}` + `CortexBPAdoptMemberOps.cpp`: success `dirty_packages` / `dirty_instruction`; adopt opts in.
   - `CortexBPCleanupOps.cpp`: `recompile_dependents` reports the same fields on success and on `CompileFailed` details.
   - `CortexLevelCommandHandler.cpp` + `CortexLevelLifecycleOps.cpp`: `path` and `asset_path` declared optional, handler accepts either (`path` wins).
3. **Schema:** `open_level` now declares `asset_path`; refresh the capabilities fixture's entry and regenerate `_fallback_generated.py` with `sync_fallback.py --from-fixture`.
4. **Verify & ship:** focused tests, `Cortex.Blueprint+` / `Cortex.Reflect+` / `Cortex.Graph+` / `Cortex.Level+`, Python non-editor suite and capabilities tests, Clang syntax gate, review, version bump, PR, merge.

## Review corrections

An independent review of the implementation found five reachable gaps, all fixed and re-tested:

- A post-mutation **save failure** now appends `dirty_packages` to the error details instead of returning before the report.
- `dirty_packages[].file` is resolved extension-aware (`.umap` for level packages), matching `core.list_dirty_packages`.
- The **`changed_only` no-properties view** of `get_class_defaults` admits instance-only references too; a delta test covers it.
- `level.open_level` falls back to `asset_path` only when `path` is **absent**; an empty canonical `path` wins and is refused, so it cannot discard unsaved changes through the alias.
- The shared dirty instruction names no fields that only some responses carry.

## Verification evidence

| Check | Result |
|---|---|
| Red runs (focused, before the fix) | each test failed on the reported behavior; logs in `Saved/Issue338/RedTestLogs` |
| Focused green (each item plus the review cases) | `Saved/Issue338/GreenTestLogs` and the post-review runs |
| `Cortex.Blueprint+` | 473/473 (post-review) |
| `Cortex.Reflect+` | 118/118 |
| `Cortex.Graph+` | 447/447 (post-review) |
| `Cortex.Level+` | 83/83 (post-review) |
| Python `not e2e/scenario/stress` | 1358 passed |
| `tests/test_capabilities.py` | 83 passed; `sync_fallback.py --from-fixture --check` OK |
