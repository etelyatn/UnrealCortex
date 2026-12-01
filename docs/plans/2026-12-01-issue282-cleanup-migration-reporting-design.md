# Issue 282 design: `blueprint.cleanup_migration` reporting and same-call removals

**Request:** [UnrealCortex#282](https://github.com/etelyatn/UnrealCortex/issues/282) (reported on 0.4.31, item 3
re-confirmed on 0.4.33). Triage against `main` 0.4.34 (`e19835df`): all four items are open in
`Source/CortexBlueprint/Private/Operations/CortexBPCleanupOps.cpp`.

## Root causes

| Item | Cause in source |
|---|---|
| 1 Dry run says `can_apply: false` with nothing named | `can_apply` is a conjunction of four independent gates (plan collisions, SCS collision, referencing nodes, acknowledgment mismatch). Only the plan collisions are listed (`reparent_plan.blocking`, reparent calls only); the other three are visible only as side data (`referencing_nodes` with no verdict, `required_acknowledgment` with no diff). |
| 2 Renamed variable unseen until compile | `FCortexBPReparentOps::BuildPlan` compares the variable against the native property through the compiled class. After `rename_member compile:false` the compiled class has no property of the new name, so the plan reports `resolution: unverifiable` ("compile the Blueprint first") as an ordinary blocking collision. Nothing marks it as "needs a compile". |
| 3 Functions and the variables only they reference | `Item.References` is collected over every graph, including the function graphs `remove_functions` removes in the same call. The `MEMBER_REFERENCED` gate (and the dry-run verdict) therefore blocks on nodes that are about to disappear. The apply also removes variables before graphs. |
| 4 Remove vs adopt | A requested variable that a native member replaces is added to `removed_variables` *and* `adopted_by_engine`; there is no per-variable outcome, so the two are not separable. |

## Contract

1. **`blockers`** (every `cleanup_migration` response that carries the outcome: dry run, success, refusal details). One entry per
   reason an apply would be refused: `{kind, error_code, subject, message}`.
   `kind`: `blocking_collision` (NAME_COLLISION, subject = collision key), `compile_required` (NAME_COLLISION, subject = collision key; the plan
   could not compare the variable because the compiled class lacks it; compile, then retry), `scs_collision` (NAME_COLLISION),
   `referenced_variable` (MEMBER_REFERENCED, subject = variable), `acknowledgment_missing` / `acknowledgment_unexpected`
   (POTENTIAL_DATA_LOSS, subject = key). A dry run's `can_apply` is exactly `blockers` empty.
2. **Renames.** The plan keeps requiring a compiled class (it mirrors the compiler's own comparison; deriving adoption from an uncompiled
   declaration would silently drop the variable's uncompiled default). The response now says so: `compile_required` names the variable and
   the action.
3. **Same-call removals.** References that sit in a function graph (or a graph nested in it) listed in `remove_functions` are partitioned
   out: they do not block, are reported in `referencing_nodes` with `resolution: removed_with_function`, and the apply removes the function
   graphs *before* the variables. The readback proves those nodes are gone. References outside the removed graphs keep blocking
   (`MEMBER_REFERENCED`, counting only those) unless `remove_referencing_nodes` is set.
4. **Per-variable outcomes.** New `variables` array: `{name, requested, outcome, native_member?, engine_renamed_to?}` with `outcome` one of `removed`,
   `adopted_by_engine`, `not_found`. `removed_variables` now lists only variables the Blueprint no longer declares because they were removed;
   an adopted variable appears in `adopted_by_engine` and in `variables` only. In a dry run (and on a refused/failed call) the entries are the
   outcomes the call plans; nothing is applied.

## Non-goals

- Function-collision keys (`function:<name>`) are not auto-handled by `remove_functions`; they are now named in `blockers`.
- No pre-compile inside `cleanup_migration` (a dry run mutates nothing and a compile inside the apply changes the guarded-run contract).
- No change to `blueprint.rename_member`.

## Acceptance

| Criterion | Proof |
|---|---|
| Dry run names every blocker | Native test: two independent blockers produce two `blockers`; satisfied call has none and `can_apply` true |
| Renamed member: compile required is stated | Native test: `rename_member compile:false` then a dry run reports `compile_required`; after a compile it does not |
| Functions + their variables in one call | Native test: dry run `can_apply` true, apply succeeds; a variable also referenced outside still refuses naming only the outside node; `remove_referencing_nodes` completes it |
| Remove/adopt separate and per variable | Native test: mixed request yields `removed`, `adopted_by_engine`, `not_found` entries and a `removed_variables` that excludes the adopted one |
| Live behavior | MCP smoke through the real `blueprint_cmd` against a CortexSandbox editor |
