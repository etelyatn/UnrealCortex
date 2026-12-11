# Issue 387: replace_entry inventory refuses an ordinary editor session

Date: 2026-12-11
Issue: https://github.com/etelyatn/UnrealCortex/issues/387
Status: Implemented, pending review/merge

## Scope

`graph.apply_patch` with `migration.op = replace_entry` failed in an ordinary editor session, even
with `dry_run: true`, with `LIMIT_EXCEEDED`:

```
replace_entry declaration inventory exceeds the bounded loaded-package budget;
close unrelated assets before migrating
```

The reporter opened the startup map (its dependencies stay loaded), converted an interface event
into a custom event with `blueprint.remove_interface` and `preserve_implementations`, then ran
`replace_entry` to move the body onto a native `BlueprintImplementableEvent`.

## Cause

`CollectDeclarationReferences` (informational reference counts) and `CollectMemberReferences` (the
shadowing-member safety proof) both scan every loaded `UBlueprint` and every node of its graphs.
Their budgets were `512` loaded Blueprints and `8192` nodes across the whole scan. An ordinary
editor session keeps the startup map's dependencies loaded, so the loaded set routinely exceeds
those numbers before the scan reaches anything related to the target asset. The refusal also named
neither the observed count nor the budget.

## Decision

1. **The bounds guard a runaway scan, not a normal session.** `MaxInventoryBlueprints` becomes
   `16384` and `MaxInventoryNodes` becomes `1048576`. The loaded-package set is the input the proof
   needs: a reference from a derived Blueprint or from an unrelated asset that holds the target
   class is exactly what the inventory must find. The inventory therefore keeps scanning the whole
   loaded set instead of narrowing it to the target's class hierarchy; the numbers are sized an
   order of magnitude above a normal editor session while staying finite.
2. **Both scans check the budget before traversing graphs.** Loaded Blueprints are collected and
   counted first (`CollectMemberReferences`, `CollectDeclarationReferences`), so a refusal costs no
   graph walk and reports the exact loaded count.
3. **Refusals name the observed count and the budget.** The two shared error helpers
   (`InventoryNodeBudgetError`, `InventoryBlueprintBudgetError`) publish both; the node refusal
   reports the nodes scanned so far. This is the issue's fallback expectation for a session that
   still exceeds the bound.
4. **Safety semantics are unchanged.** External member references still block, unresolved owners
   still block, and budget exhaustion still refuses instead of truncating silently. Only the
   thresholds and the refusal text changed.

## Out of scope

- A Cortex command that unloads packages (the issue's third suggestion); the raised bound removes
  the need in an ordinary session.
- Per-request budget parameters (the issue's second suggestion): no caller has a justified value
  to pass, and the default now covers the reported session.
- Narrowing the inventory to the target's class hierarchy (the issue's first suggestion): a
  non-derived package can still hold a reference through the target class, so the whole loaded set
  remains the sound scan set.
