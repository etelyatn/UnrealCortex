# Implementation: asset import and reimport (issue #509)

Design: `2026-12-29-issue509-asset-import-design.md`.

1. Tests first: `Source/CortexCore/Private/Tests/CortexAssetImportTest.cpp`
   (`Cortex.Core.AssetImport.*`): texture, sound and FBX import from generated files, options,
   collisions, refusals, save, reimport and its refusals.
2. `Private/Operations/CortexAssetImportOps.{h,cpp}`; register both commands in
   `CortexCoreCommandHandler`; `Build.cs` gains `AssetTools`, `InterchangeCore`,
   `InterchangeEngine`, `ImageCore`.
3. MCP: one-shot dispatch in `tools/routers.py`, long window in `timeouts.py`, pytest.
4. Regenerate the capabilities fallback and fixture; update the wiki within its budgets.
5. Sandbox repository: `docs/systems/cortex-core.md`.

Verification: the new Unreal tests, `Cortex.Core+`, the Python suite, a live smoke through MCP.
