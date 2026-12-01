# Issue 286 implementation plan

**Goal:** deliver [UnrealCortex#286](https://github.com/etelyatn/UnrealCortex/issues/286) per
`2026-12-01-issue286-set-class-defaults-save-design.md`.

**Execution:** inline TDD on branch `fix/286-set-class-defaults-save`: tests first (RED build with the production change
stashed), then the fix (GREEN build), then evidence, docs, version bump, review, PR and merge.

| Change | Files | Test |
|---|---|---|
| `save` defaults to `false`; schema states `compile` (true) and `save` (false) defaults | `CortexBPClassDefaultsOps.cpp` (`SetSingleClassDefaults`), `CortexBPCommandHandler.cpp` | `Cortex.Blueprint.ClassDefaults.Set.DefaultLeavesUnsaved` |
| Refusal restores the package dirty flag (captured before `CDO->Modify()`, restored by `RollbackAppliedChanges`) | `CortexBPClassDefaultsOps.cpp` | `Cortex.Blueprint.ClassDefaults.Set.RefusalRestoresPackage` |
| Blocked-asset guard refusal reports `details.saved: false` (review finding; shared Blueprint mutation guard) | `CortexBPCommandHandler.cpp` (`RejectBlockedBlueprintMutation`) | `Cortex.Blueprint.Compile.BlockedMutationDispatch` |
| A rollback that cannot restore a value keeps the package dirty (review finding) | `CortexBPClassDefaultsOps.cpp` (`RollbackAppliedChanges`) | — (no deterministic restore failure; source rule matches `CortexBPGuardedRun`) |
| `SetClassDefaults` dispatches batch mode, otherwise wraps the new private `SetSingleClassDefaults` and adds `details.saved: false` to a refusal (single and fingerprint-guarded) | `CortexBPClassDefaultsOps.{h,cpp}` | same |
| Every batch `per_item` entry reports `saved` | `CortexBPClassDefaultsOps.cpp` (`BuildClassDefaultsBatchResponseData`) | same |

Tests drive `FCortexBPCommandHandler::Execute` on an in-memory fixture package, count
`UPackage::PackageSavedWithContextEvent` for that package, and assert the dirty flag and the reported `saved`.

## Integration

1. RED: production change stashed, `Cortex.Blueprint.ClassDefaults.Set+` → the two new tests fail on the saved/dirty
   assertions. GREEN: `Cortex.Blueprint.ClassDefaults.Set+`, then `Cortex.Blueprint+`.
2. MCP: parameter names and types are unchanged, so the capabilities fixture and generated fallback stay as they are.
3. Toolkit: document the new default and the `saved` contract (`resources/blueprint-development.md`,
   `resources/blueprint-patterns.md`, `resources/bp-migration-executor.md`, `resources/mcp-tool-reference.md`,
   `skills/cortex-bp-migrate/SKILL.md`).
4. Live MCP smoke on a task-owned editor, Clang syntax gate, patch version bumps, review, PRs, merge.
