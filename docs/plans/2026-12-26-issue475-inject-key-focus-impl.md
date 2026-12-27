# Implementation Guide: `editor.inject_key` `focus=viewport|keep` (Issue #475)

## Native C++ (`CortexEditor`)

1. **`Source/CortexEditor/Private/Operations/CortexEditorInputOps.cpp`:**
   - Include `"Types/ReflectionMetadata.h"` (from `SlateCore`, already a public dependency).
   - Add `IsKeyboardFocusInsidePIEViewport()` to walk `GetParentWidget()` from `Slate.GetUserFocusedWidget(Slate.GetUserIndexForKeyboard())` and match any active PIE `GameViewport->GetGameViewportWidget()`.
   - Extend `DispatchKeyEvent(const FKey&, EInputEvent, bool bKeepFocus = false)` to call `EnsurePIEViewportFocus()` only when `!bKeepFocus`.
   - Add `CaptureKeyboardFocusedWidgetJson()` returning `null` or `{name, class, slate_type}` using `FReflectionMetaData` on the focused widget or nearest ancestor with metadata.
   - Add `TryParseInjectKeyFocusMode(Params, bOutKeepFocus, OutError)` validating strict string `"viewport"` | `"keep"`.
   - In `InjectKey`:
     - Parse `focus` before PIE active check (`INVALID_FIELD` on invalid value/type).
     - After PlayWorld shortcut check, if `bKeepFocus && !IsKeyboardFocusInsidePIEViewport()`, return `INVALID_OPERATION` for `press` and `tap`.
     - Capture `focused_before`, dispatch key event, capture `focused_after`, and in `tap`'s `FTSTicker` lambda capture `bKeepFocus`; if focus left PIE by then, `DispatchKeyEvent` sends the release straight to the PIE viewport that has the key down.
   - In `InjectInputSequence`: preflight `kind == "key"` steps with `TryParseInjectKeyFocusMode`.

2. **`Source/CortexEditor/Private/CortexEditorCommandHandler.cpp`:**
   - Declare `.Optional(TEXT("focus"), TEXT("string"), ...)` on `inject_key` and update description with `focus=viewport|keep`, `INVALID_OPERATION` outside-PIE refusal, `focused_before`/`focused_after` timing, and nearest-UMG-owner resolution.

3. **Tests:**
   - `Source/CortexEditor/Private/Tests/CortexEditorInputTest.cpp`: invalid `focus` string/type on `inject_key` and `inject_input_sequence` key step.
   - `Source/CortexEditor/Private/Tests/CortexEditorIssue475Test.cpp`: Slate `SButton` navigation + Enter click (`focus="keep"`), default `focus="viewport"` moving focus back to `SViewport`, PlayWorld shortcut refusal with `focus="keep"`, and outside-PIE window focus refusal with `focus="keep"`.
   - `Source/CortexUMG/Private/Tests/CortexUMGLiveInteractionTestTypes.h` & `CortexUMGLiveInteractionTest.cpp`: `UUserWidget` with two focusable `UButton`s (`Down` navigation + `Enter` click) and parent `NativeOnKeyDown` bubbling via `FCortexCoreModule::GetCommandRouter()`.

## MCP & Documentation

- Update `MCP/src/tools/editor/composites.py` (`press_key` `focus` arg + docs, `run_input_sequence` key step docs) and `MCP/tests/test_issue475_inject_key.py`.
- Update `MCP/tests/fixtures/capabilities_cache_full.json` and regenerate `MCP/src/cortex_mcp/_fallback_generated.py` via `scripts/sync_fallback.py --from-fixture`.
- Sync `cortex-toolkit` (`resources/mcp-tool-reference.md`, `resources/qa-engineering.md`, `resources/qa-patterns.md`, `tests/fixtures/cortex-mcp-surface.json`).
- Update `docs/systems/cortex-editor.md` and `docs/tech-debt/cortex-editor-tech-debt.md` (`TD-EDITOR-009`).
