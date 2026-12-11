# Issue 387 implementation: replace_entry inventory bounds

Date: 2026-12-11
Design: `2026-12-11-issue387-replace-entry-inventory-budget-design.md`
Issue: https://github.com/etelyatn/UnrealCortex/issues/387

## Changes

| File | Change |
|---|---|
| `Source/CortexGraph/Private/Operations/CortexGraphMigrationOps.cpp` | `MaxInventoryBlueprints` 512 -> 16384 and `MaxInventoryNodes` 8192 -> 1048576; `InventoryNodeBudgetError`/`InventoryBlueprintBudgetError` helpers publish the observed count and the budget; `CollectMemberReferences` and `CollectDeclarationReferences` collect and count loaded Blueprints before any graph traversal. |
| `Source/CortexGraph/Private/Tests/CortexGraphMigrationTest.cpp` | `Cortex.Graph.Authoring.Migration.Replace.LoadedPackageBudget`: 600 rooted transient Blueprints (the old bound was 512) plus the real `replace_entry` fixture; `Preflight` must succeed and publish the external reference count. |
| `UnrealCortex.uplugin`, `README.md`, `MCP/pyproject.toml`, `MCP/uv.lock` | Release bump 0.4.75 -> 0.4.76 (MCP 0.2.68 -> 0.2.69). |

## Verification

- RED: `Cortex.Graph.Authoring.Migration.Replace.LoadedPackageBudget` failed with the reported
  `LIMIT_EXCEEDED` declaration inventory message (`Saved/TestLogs/AutomationTest_2026-12-11_215206.log`).
- GREEN (final head): the same test passed after the change
  (`Saved/TestLogs/AutomationTest_2026-12-11_220559.log`).
- Regression (final head): `Cortex.Graph+` passed 459/459 with no warnings
  (`Saved/TestLogs/AutomationTest_2026-12-11_220624.log`).
- Clang syntax gate (final head): both changed translation units pass with 0 errors and 0 warnings.

The test's 600 transient Blueprints are held with `TStrongObjectPtr` so an editor GC during the
fixture compile cannot collect them before the scan; cleanup marks and releases them.
