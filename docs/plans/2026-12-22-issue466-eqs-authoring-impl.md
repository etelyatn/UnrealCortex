# Issue #466: EQS query authoring - implementation

Design: `2026-12-22-issue466-eqs-authoring-design.md`.

## Steps

1. Red: `CortexAIQueryWriteTest.cpp` (author, save, reload, open in editor; undo/redo; guards and
   refusals), registration contract, `test_ai_domain.py`.
2. `CortexAIAsset`: move class resolution to `CortexAI::ResolveClass`; switch the tree writes to it.
3. `CortexAIQueryOps`: node ids, `has_graph` and fingerprint in `get_query`; the five write commands.
4. `CortexAICommandHandler`: declare and route them.
5. MCP: guide, router description, fixture and generated fallback.
6. README, cortex-toolkit (skill, guide, reference, template, surface fixture), sandbox system doc.

## Verification

| Criterion | Proof |
|---|---|
| Built query reads back through `get_query` | `Cortex.AI.Query.AuthorFromEmpty`, live `ai_cmd` flow |
| Survives save and reload | same test: unload, load, equal options and content hash |
| Opens in the EQS editor with the same options and tests | same test opens the asset editor; live flow |
| Guards: fingerprint, `dry_run`, one transaction, explicit `save` | `GuardsAndRefusals`, `Undo` |
| Context class references | native and Blueprint contexts, wrong-family refusal |
