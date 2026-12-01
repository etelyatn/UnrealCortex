# Issue 305 implementation plan: PIE input and readback gaps

Design: `docs/plans/2026-12-01-issue305-pie-input-readback-design.md`.

## Files

- Modify: `Source/CortexEditor/Private/Operations/CortexEditorCursorOps.h/.cpp` (shared screen-position placement and restore session)
- Modify: `Source/CortexEditor/Private/Operations/CortexEditorInputOps.cpp` (`inject_mouse move`)
- Modify: `Source/CortexEditor/Private/CortexEditorCommandHandler.cpp` (`inject_mouse`, `wait_ready` docs; command info)
- Modify: `Source/CortexEditor/Private/Operations/CortexEditorTurnaroundOps.cpp` (`timeout_s` alias)
- Modify: `Source/CortexEditor/Private/Tests/CortexEditorInputPIETest.cpp` (hover test)
- Modify: `Source/CortexEditor/Private/Tests/CortexEditorTurnaroundTest.cpp` (alias/ambiguity tests)
- Modify: `Source/CortexBlueprint/Private/Operations/CortexBPSearchOps.h/.cpp` (nodes scope, `searched`)
- Modify: `Source/CortexBlueprint/Private/CortexBPCommandHandler.cpp` (`search` docs)
- Modify: `Source/CortexBlueprint/Private/Tests/CortexBPSearchTest.cpp` (invalid scope, call nodes, searched)
- Modify: `Source/CortexBlueprint/Private/Tests/CortexBPVariableReferencesTest.cpp` (nodes scope)
- Modify: `Source/CortexUMG/Private/Operations/CortexUMGLiveWidgetOps.cpp` (geometry, format version)
- Modify: `Source/CortexUMG/Private/CortexUMGCommandHandler.cpp` (`get_live_widgets`/`snapshot_live_widgets` docs)
- Modify: `Source/CortexUMG/Private/Tests/CortexUMGLiveWidgetTest.cpp` (geometry, format fixtures)
- Modify: `MCP/src/cortex_mcp/tools/routers.py` (`_dispatch_timeout` alias)
- Modify: `MCP/tests/test_routers.py` (alias window)
- Docs: this design/impl pair, `docs/verification/2026-12-01-issue305.md`
- Version: `UnrealCortex.uplugin` (61 → 62, 0.4.40 → 0.4.41), `README.md` status line, `MCP/pyproject.toml` (0.2.34 → 0.2.35), `MCP/uv.lock`

## Task 1: RED tests

Write the tests first; they compile against the current API and fail on behavior.

1. `Cortex.Editor.Input.PIE.InjectMouse.MoveHoverPersists` in `CortexEditorInputPIETest.cpp`:
   - Start PIE, add an `SBorder`/`SButton` probe to the game viewport via `AddViewportWidgetContent`, wait a frame.
   - Save the cursor; skip (`AddInfo`) when there is no platform cursor or PIE viewport. Target = probe geometry center in screen space.
   - Execute `inject_mouse {action: move, x, y}`; expect success, `cursor_moved=true`, and `Slate.GetCursorPos()` within 2 px of the target.
   - Dispatch a `ProcessMouseMoveEvent` at the platform cursor position (the engine's re-sample) and expect the probe `IsHovered()`.
   - Remove the probe, restore the saved cursor if it is still at the target, end PIE.
2. `Cortex.Blueprint.Search.CallNodes` in `CortexBPSearchTest.cpp`:
   - Create the fixture Blueprint, `add_function` `IsNewItem`, compile, add `UK2Node_CallFunction` with `function_name: "IsNewItem"` to EventGraph; add a `KismetSystemLibrary.PrintString` call node.
   - Search default for `IsNewItem`: expect a `call_function` match with the call node id and `graph_name`; search `"Print String"`: expect a `node_title` match for the PrintString node; assert `searched` contains pins, nodes, cdo, widgets.
   - Search `search_in:["nodes"]` for `IsNewItem`: expect the match and `searched == ["nodes"]`.
3. Update `Cortex.Blueprint.Search.InvalidSearchIn` to use `"graphs"` (nodes is now valid).
4. Update `Cortex.Blueprint.Search.VariableNodes` to request `search_in:["nodes"]`; add a `search_in:["pins"]` assertion that the variable member name finds no variable matches.
5. `Cortex.UMG.LiveWidgets.Geometry` in `CortexUMGLiveWidgetTest.cpp`:
   - New PIE sequence: spawn the fixture widget in the viewport and hold Slate, wait ~0.1 s, read `get_live_widgets`.
   - Assert instance and `Title` child `geometry`: `slate_built=true`, `local_size`/`absolute_size` > 0, finite `absolute_position`, `viewport_position` inside `FSceneViewport::GetSizeXY()`.
   - Spawn a second instance without `AddToViewport` and assert its `geometry.slate_built=false`.
   - Assert the snapshot file's `format_version` is 2 in the existing snapshot test.
6. `Cortex.Editor.Turnaround.WaitReady.TimeoutAlias` in `CortexEditorTurnaroundTest.cpp`: `{"timeout_s": 1}` succeeds; `{"timeout": 1, "timeout_s": 1}` is `INVALID_FIELD`; `{"timeout_s": 0}`/`{"timeout_s": 3601}` are `INVALID_FIELD`.
7. `MCP/tests/test_routers.py`: add `("wait_ready", {"timeout_s": 300}, 330.0)` and a non-finite `timeout_s` case to the existing parametrized tests.

Run the native tests (expected RED: missing `cursor_moved`, 0 call-node matches, missing `geometry`/format 2, `INVALID_FIELD` for `timeout_s`) and `uv run pytest tests/test_routers.py -k wait_ready` (expected RED: 150 instead of 330).

## Task 2: native implementation (GREEN)

1. `CortexEditorCursorOps`: extract the hidden-capture check into a helper; add `static bool TryPlaceCursorAtScreenPosition(const FVector2D&, FVector2D& OutPlaced)` that validates the platform cursor and PIE scene viewport, maps screen → viewport pixel (`Viewport->GetCachedGeometry().AbsoluteToLocal`, scaled by `GetSizeXY()/GetLocalSize()`), rejects outside/bounds, reuses the restore recording, calls `Viewport->SetMouse`, sets `OutPlaced = Slate.GetCursorPos()`, and calls `CortexEditorSelfCursorMove::Expect`. `SetPIECursor` uses the same helper for its refusal checks; behavior unchanged.
2. `CortexEditorInputOps::InjectMouse`: for `move`, call the helper; on success dispatch at `OutPlaced` and set `cursor_moved=true`; on fallback dispatch at the requested position and set `cursor_moved=false`. `click`/`scroll` unchanged.
3. `CortexEditorTurnaroundOps::ParseWaitReadyParams`: accept `timeout_s` when `timeout` is absent; both present → `INVALID_FIELD`.
4. `CortexBPSearchOps`: add `nodes` to `ValidSearchAreas`; split the graph scan into pin and node passes (one tree collection); implement the node match priority from the design; emit `searched`. Update `search` command docs.
5. `CortexUMGLiveWidgetOps`: build a viewport geometry context from `World->GetGameViewport()->GetGameViewport()`; add `BuildGeometryJson`; attach to instances and named widgets; bump `SnapshotFormatVersion` to 2 and require `geometry` in `FindMissingInstanceField`. Update command docs.
6. `MCP/src/cortex_mcp/tools/routers.py`: `_dispatch_timeout("editor.wait_ready")` reads `timeout`, else `timeout_s`.

Run the same native tests plus `Cortex.Reflect`-style focused suites for the touched modules (`Cortex.Editor.Input+`, `Cortex.Blueprint.Search+`, `Cortex.UMG.LiveWidgets+`) and the MCP router tests. Expected GREEN with zero warnings.

## Task 3: integration verification and docs

1. Full `Cortex.Editor+`, `Cortex.Blueprint+`, `Cortex.UMG+` suites (UE test runner; `-Timeout 1800`).
2. Python MCP suite for the router; capabilities fixture check if the command descriptions changed (`MCP/tests`).
3. Live MCP smoke on the connected CortexSandbox editor: `editor.inject_mouse move` over a live widget (`umg.get_live_widgets` geometry), `blueprint.search` on a widget Blueprint call node, `umg.get_live_widgets` geometry, `editor.wait_ready {timeout_s: …}`.
4. Update `docs/systems/cortex-editor.md`, `cortex-blueprint.md`, `cortex-umg.md`, `INDEX.md` in the parent CortexSandbox worktree (preserve pre-existing dirty edits); write `docs/verification/2026-12-01-issue305.md` in the plugin.
5. Version bump, commit, push, open the PR, review, merge; sync cortex-toolkit docs and bump its version in a separate PR; reconcile issue 305.
