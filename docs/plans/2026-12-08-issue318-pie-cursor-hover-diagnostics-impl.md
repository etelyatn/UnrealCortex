# Issue 318 implementation guide

Design: [2026-12-08-issue318-pie-cursor-hover-diagnostics-design.md](2026-12-08-issue318-pie-cursor-hover-diagnostics-design.md).

1. **Build config:** `Source/CortexEditor/CortexEditor.Build.cs`: link `CoreGraphics` framework when `Target.Platform == UnrealTargetPlatform.Mac`.
2. **Shared diagnostics:** `Source/CortexEditor/Private/Operations/CortexEditorCursorOps.h` and `.cpp`:
   - Add `FCortexPIEWindowDiagnostics`, `FCortexPIEHoverDiagnostics`, `InspectPIEWindowState()`, `EvaluatePIEHoverAtScreenPosition()`, `WritePIEWindowDiagnostics()`, and `WritePIEHoverDiagnostics()`.
   - Add `IsSessionScreenLocked()` with `#if PLATFORM_MAC` (`CGSessionCopyCurrentDictionary` / `CGSSessionScreenIsLocked`), `#elif PLATFORM_WINDOWS` (`OpenInputDesktop` / `UOI_NAME != "Default"`), and `#if WITH_DEV_AUTOMATION_TESTS` override helpers.
3. **Command handlers & metadata:**
   - `CortexEditorCursorOps.cpp` (`SetPIECursor`): call `EvaluatePIEHoverAtScreenPosition(GCursorSession.PlacedPosition)` and `WritePIEHoverDiagnostics`.
   - `CortexEditorInputOps.cpp` (`InjectMouse`): call `EvaluatePIEHoverAtScreenPosition(ScreenPos)` and `WritePIEHoverDiagnostics` for `click`, `move`, and `scroll`.
   - `CortexEditorPIEOps.cpp` (`GetPIEState`): call `WritePIEWindowDiagnostics` with `InspectPIEWindowState()`.
   - `CortexEditorViewportOps.cpp` (`GetViewportInfo`): call `WritePIEWindowDiagnostics` with `InspectPIEWindowState()` (including early no-viewport return).
   - `CortexEditorCommandHandler.cpp`: update descriptions of `get_pie_state`, `get_viewport_info`, `inject_mouse`, `set_pie_cursor`.
4. **TDD Red -> Green:**
   - Add `Source/CortexEditor/Private/Tests/CortexEditorHoverDiagnosticsTest.cpp` testing all criteria first, confirm RED failure, then implement steps 1-3 and confirm GREEN pass.
5. **Verification & Docs:**
   - Run `Cortex.Editor+`, `clang-syntax-check.py`, Python pytest non-e2e suite, live editor MCP smoke, and `cortex-toolkit` validation.
   - Update `Plugins/UnrealCortex/README.md`, `docs/systems/cortex-editor.md`, `Plugins/UnrealCortex/docs/verification/2026-12-08-issue318.md`, and `cortex-toolkit/` references.
   - Run independent candidate review with Codex CLI (`codex`) and resolve any supported findings.
