# Issue 374: cleanup_migration reparent preflight ignores remove_functions

Date: 2026-12-11
Issue: https://github.com/etelyatn/UnrealCortex/issues/374
Status: Implemented, pending review/merge

## Scope

`blueprint.cleanup_migration` with both `new_parent_class` and `remove_functions` refused with
`NAME_COLLISION` when a listed Blueprint function is named like a function the new native parent
declares. That is the normal migration shape: the Blueprint function moves to C++ under the same
name, the Blueprint copy is removed first, and the reparent compile then resolves the saved callers
to the native function. The preflight built by `FCortexBPReparentOps::BuildPlan` saw the function
graph that the same call was about to remove and reported a blocking `function:<name>` collision.

## Decision

1. **The cleanup preflight filters its own planned removals, not the shared reparent plan.**
   `remove_functions` belongs to `cleanup_migration`; `blueprint.reparent` has no such parameter and
   must keep reporting every function clash. The exclusion is computed in `CortexBPCleanupOps` from
   the same `CleanupGraphsRemovedBy` set that already makes nodes inside removed graphs non-blocking
   for variable removal.
2. **Only keys whose graph is actually removed by this call are excluded.** The predicate resolves
   `function:<name>` back to a `Blueprint->FunctionGraphs` entry and requires membership in the
   planned-removal set. A name that does not exist, or a clash whose graph is not listed, still blocks.
3. **The filter applies to both effective arrays.** `Blocking` and `RequiredCollisions` are the
   gates and the published `blocking`/`required_acknowledgment` lists; both drop the excluded key.
   The raw `collisions` array keeps the plan entry, matching the existing `remove_variables`
   precedent: a collision the caller handles explicitly is still reported as a plan fact, but is not
   a gate and needs no acknowledgment.
4. **Apply order already matches the contract.** The guarded apply removes the listed function graphs
   before assigning the parent and compiling once, so the exclusion describes the state the compile
   actually sees.

## Out of scope

- Changing `blueprint.reparent` collision reporting or adding `remove_functions` to it.
- Unloading unrelated packages or changing the `replace_entry` loaded-package budget (issue 387).
- Any acknowledgment for removed functions; a blocking function clash never required one, and after
  this change it is not a blocker at all.
