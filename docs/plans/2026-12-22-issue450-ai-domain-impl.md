# Issue #450: `ai` domain - implementation

## Files

`Source/CortexAI/`
- `Public/CortexAIModule.h`, `Private/CortexAIModule.cpp` - register `ai`.
- `Private/CortexAICommandHandler.{h,cpp}` - command table and schema.
- `Private/Operations/CortexAIAsset.{h,cpp}` - load, list, fingerprint, write gate, save.
- `Private/Operations/CortexAIKeyRefs.{h,cpp}` - key reference walk and consumer discovery.
- `Private/Operations/CortexAIBlackboardOps.{h,cpp}`
- `Private/Operations/CortexAITreeModel.{h,cpp}` - graph/runtime traversal shared by read, write, validate.
- `Private/Operations/CortexAITreeReadOps.{h,cpp}` - `list_trees`, `get_tree`, `validate`.
- `Private/Operations/CortexAITreeWriteOps.{h,cpp}` - node writes.
- `Private/Operations/CortexAIQueryOps.{h,cpp}` - EQS readback.
- `Private/Tests/`

MCP: `capabilities.py` (core domain, summary, toolset), `tool_guides.py`, `_fallback_generated.py`
and `tests/fixtures/capabilities_cache_full.json` (from the live editor), `tests/test_ai_domain.py`,
count assertions in the capability and surface-budget tests. `UnrealCortex.uplugin` module entry.

## Order (test first per slice)

1. Module skeleton + registration contract test.
2. Blackboard: read, add, update, remove with reference refusal (loaded and unloaded consumers).
3. Tree read: hierarchy with decorators/services/tasks and blackboard.
4. Tree writes: add (native and Blueprint), remove, move, set properties, validate; SimpleParallel;
   fingerprint and dry-run refusals; save and reload.
5. EQS list/get including disabled test and unknown asset.
6. MCP exposure, Python tests.
7. Live verification through the MCP router against a running editor.

## Verification

| Acceptance criterion | Proof |
|---|---|
| `get_tree` returns hierarchy, decorators, services, tasks, blackboard | native test + live call |
| add key, add native/Blueprint task or decorator using it, `validate` clean, tree compiles | native test (both class origins) + live call, runtime `RootNode` inspected |
| removing a used key refused unless forced | native test, loaded and unloaded consumer |
| `get_query` returns generator, tests, contexts; unknown asset errors | native test + live call |
| all writes guarded by `expected_fingerprint`, support `dry_run` | native test over every write command: missing, stale, dry-run leaves asset unchanged |

Gates: editor build, `Cortex.AI+` with zero warnings, Python unit suite, Clang syntax check.
