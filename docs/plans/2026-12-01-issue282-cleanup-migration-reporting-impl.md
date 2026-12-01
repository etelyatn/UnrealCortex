# Issue 282 implementation: `cleanup_migration` reporting and same-call removals

Design: `2026-12-01-issue282-cleanup-migration-reporting-design.md`. One owner file:
`Source/CortexBlueprint/Private/Operations/CortexBPCleanupOps.cpp`.

## Tasks

1. **Tests first** (`Private/Tests/CortexBPCleanupReportingTest.cpp`, `Cortex.Blueprint.Cleanup.Reporting.*`): `DryRunBlockers`,
   `RenamedUncompiled`, `FunctionAndVariables`, `VariableOutcomes`. The old `removed_variables` assertion for an adopted variable in
   `CortexBPCleanupGuardTest.cpp` (`GuardedCdoOrder`) is updated to the new contract. Recorded red run: 5 failing tests (the four new ones plus
   `GuardedCdoOrder`).
2. **Reference partition.** `CleanupGraphsRemovedBy` resolves the function graphs named in `remove_functions` plus their nested graphs;
   `CleanupCollectReferences` splits each variable's references into `References` (stay) and `RemovedGraphReferences` (leave with a removed
   graph). Only `References` feeds the `MEMBER_REFERENCED` gate, the apply-time node removal and the dry-run verdict.
3. **Apply order.** Function graphs are removed first, then the adopted variables, then the parent assignment, then explicit removals.
   `removed_variables` records explicit removals only. The verify step proves the nodes of removed graphs are gone.
4. **`blockers`.** Built once from the same facts the gates use (SCS collision, plan blocking collisions, referenced removals,
   acknowledgment diff). A collision whose resolution is `unverifiable` becomes `compile_required`. `can_apply` is `blockers` empty. The list is part of
   `FCleanupOutcome`, so success data, dry runs and refusal details all carry it.
5. **`variables`.** Built in `DescribeInto` from the work items (`name`, `requested`, `outcome`, `native_member`, `engine_renamed_to`).
6. **Docs and mirrors.** Command description in `CortexBPCommandHandler.cpp`; `MCP/tests/fixtures/capabilities_cache_full.json` description only
   (no parameter changed, so `_fallback_generated.py` is unchanged); `docs/systems/cortex-blueprint.md`.

## Verification

See `docs/verification/2026-12-01-issue282.md`.
