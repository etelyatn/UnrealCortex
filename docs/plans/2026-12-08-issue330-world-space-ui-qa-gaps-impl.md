# Issue 330 implementation guide

Design: [2026-12-08-issue330-world-space-ui-qa-gaps-design.md](2026-12-08-issue330-world-space-ui-qa-gaps-design.md).

1. **Part 1 — `qa.interact_widget` (CortexQA):**
   - Add `"UMG"` to `PrivateDependencyModuleNames` in `Source/CortexQA/CortexQA.Build.cs`.
   - Create `Source/CortexQA/Private/Operations/CortexQAWidgetOps.h` and `.cpp`; bind virtual-user cleanup on `FEditorDelegates::EndPIE` and invoke shutdown cleanup from `Source/CortexQA/Private/CortexQAModule.cpp`.
   - Register `interact_widget` with `StrictParams` in `Source/CortexQA/Private/CortexQACommandHandler.cpp`.
   - TDD: add `Source/CortexQA/Private/Tests/CortexQAWidgetInteractTest.cpp` (and `CortexQAWidgetTestTypes.h`) covering all positive, coordinate, capture/release, scroll, EndPIE cleanup, and negative cases.

2. **Part 2 — Non-default properties in `umg.get_widget` & `umg.get_tree` (CortexUMG):**
   - Add `BuildNonDefaultPropertiesJson(const UWidget*, bool bCompactForTree)` in `Source/CortexUMG/Private/Operations/CortexUMGWidgetTreeOps.cpp` and wire into `BuildWidgetTreeJson` (when `!bNamesOnly` and non-empty) and `GetWidget`.
   - Update `CortexUMGCommandHandler.cpp` descriptions for `get_widget` and `get_tree`.
   - TDD: add `Source/CortexUMG/Private/Tests/CortexUMGNonDefaultPropertiesTest.cpp` covering `USizeBox` overrides, cleared/zero overrides, `UTextBlock`, unsupported property exclusion, `names_only`, and default-widget omission.

3. **Part 3 — Live widget `render_scale`, CommonUI transition flagging, and `wait_for_transitions` (CortexUMG + MCP):**
   - Extend `Source/CortexUMG/Private/Operations/CortexUMGLiveWidgetOps.h` & `.cpp` and `CortexUMGCommandHandler.cpp` (forward `DeferredCallback`, declare `wait_for_transitions` and `transition_timeout`, shared completion callback for `get_live_widgets` and `snapshot_live_widgets`).
   - Update `_dispatch_timeout` in `MCP/src/cortex_mcp/tools/routers.py` for `umg.get_live_widgets` and `umg.snapshot_live_widgets`.
   - TDD: extend `Source/CortexUMG/Private/Tests/CortexUMGLiveWidgetTest.cpp` (and `CortexUMGLiveWidgetTestTypes.h`) for `render_scale` (scale+rotation+zero), CommonUI switcher/stack transition detection, `wait_for_transitions` wait + timeout + `PIE_TERMINATED`, and old v2 snapshot diff compatibility; add `_dispatch_timeout` unit tests in `MCP/tests/test_routers.py`.

4. **Part 4 — `blueprint.set_component_defaults` native/inherited component error hint (CortexBlueprint):**
   - Add `BuildComponentNotFoundErrorMessage` in `Source/CortexBlueprint/Private/Operations/CortexBPComponentOps.cpp` and use in both `PreflightSetComponentDefaults` and `SetComponentDefaults`.
   - TDD: extend `Source/CortexBlueprint/Private/Tests/CortexBPComponentDefaultsTest.cpp` for native component (subobject name & property name), inherited SCS component, unknown component, and `expected_fingerprint` preflight path.

5. **Verification, docs, toolkit sync & delivery:**
   - Build `CortexSandboxEditor` via `UnrealBuildTool.exe`.
   - Run UE tests: `Cortex.QA+`, `Cortex.UMG+`, `Cortex.Blueprint+` via `cli/Testing/RunTests.ps1`.
   - Run Clang syntax gate (`cli/clang/clang-syntax-check.py`) and Python pytest non-e2e suite.
   - Update docs (`Plugins/UnrealCortex/README.md`, `docs/systems/cortex-*.md`, `Plugins/UnrealCortex/docs/verification/2026-12-08-issue330.md`) and run `cortex-sync-toolkit`.
   - Run final Codex review (`codex exec -s read-only`), resolve any supported findings, re-verify affected checks, bump patch version, push branch, and open PR (per user's `full delivery to PR` request).
