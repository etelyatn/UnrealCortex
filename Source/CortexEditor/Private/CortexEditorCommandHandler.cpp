#include "CortexEditorCommandHandler.h"
#include "CortexEditorModule.h"
#include "CortexCommandRouter.h"
#include "CortexEditorPIEState.h"
#include "CortexEditorLogCapture.h"
#include "Operations/CortexEditorPIEOps.h"
#include "Operations/CortexEditorInputOps.h"
#include "Operations/CortexEditorBlueprintDebuggerOps.h"
#include "Operations/CortexEditorCursorOps.h"
#include "Operations/CortexEditorTurnaroundOps.h"
#include "Operations/CortexEditorUtilityOps.h"
#include "Operations/CortexEditorViewportOps.h"
#include "Operations/CortexEditorStatsOps.h"
#include "Operations/CortexEditorPerfOps.h"

FCortexEditorCommandHandler::FCortexEditorCommandHandler()
{
	PIEState = MakeShared<FCortexEditorPIEState>();
	PIEState->BindDelegates();
	LogCapture = MakeUnique<FCortexEditorLogCapture>(5000);
	LogCapture->StartCapture();
}

FCortexEditorCommandHandler::~FCortexEditorCommandHandler()
{
	if (LogCapture.IsValid())
	{
		LogCapture->StopCapture();
	}
}

FCortexCommandResult FCortexEditorCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	(void)Params;
	(void)DeferredCallback;

	TOptional<FCortexEditorPIEState::FInputClientScope> ClientScope;
	if (PIEState.IsValid() && ClientIdProvider)
	{
		ClientScope.Emplace(*PIEState, ClientIdProvider());
	}

	if (PIEState.IsValid() && Command == TEXT("get_pie_state"))
	{
		return FCortexEditorPIEOps::GetPIEState(*PIEState);
	}
	if (PIEState.IsValid() && Command == TEXT("start_pie"))
	{
		return FCortexEditorPIEOps::StartPIE(*PIEState, Params, MoveTemp(DeferredCallback));
	}
	if (PIEState.IsValid() && Command == TEXT("stop_pie"))
	{
		return FCortexEditorPIEOps::StopPIE(*PIEState, MoveTemp(DeferredCallback));
	}
	if (PIEState.IsValid() && Command == TEXT("pause_pie"))
	{
		return FCortexEditorPIEOps::PausePIE(*PIEState);
	}
	if (PIEState.IsValid() && Command == TEXT("resume_pie"))
	{
		return FCortexEditorPIEOps::ResumePIE(*PIEState);
	}
	if (PIEState.IsValid() && Command == TEXT("restart_pie"))
	{
		return FCortexEditorPIEOps::RestartPIE(*PIEState, Params, MoveTemp(DeferredCallback));
	}
	if (PIEState.IsValid() && Command == TEXT("inject_key"))
	{
		return FCortexEditorInputOps::InjectKey(PIEState, Params);
	}
	if (PIEState.IsValid() && Command == TEXT("inject_mouse"))
	{
		return FCortexEditorInputOps::InjectMouse(PIEState, Params, MoveTemp(DeferredCallback));
	}
	if (Command == TEXT("set_pie_cursor"))
	{
		return FCortexEditorCursorOps::SetPIECursor(Params);
	}
	if (PIEState.IsValid() && Command == TEXT("inject_input_action"))
	{
		return FCortexEditorInputOps::InjectInputAction(PIEState, Params);
	}
	if (PIEState.IsValid() && Command == TEXT("inject_input_continuous"))
	{
		return FCortexEditorInputOps::InjectInputContinuous(PIEState, Params);
	}
	if (PIEState.IsValid() && Command == TEXT("inject_input_sequence"))
	{
		return FCortexEditorInputOps::InjectInputSequence(PIEState, Params, MoveTemp(DeferredCallback));
	}
	if (PIEState.IsValid() && Command == TEXT("get_editor_state"))
	{
		return FCortexEditorUtilityOps::GetEditorState(*PIEState);
	}
	if (PIEState.IsValid() && Command == TEXT("execute_console_command"))
	{
		return FCortexEditorUtilityOps::ExecuteConsoleCommand(*PIEState, Params);
	}
	if (Command == TEXT("get_cvar"))
	{
		return FCortexEditorUtilityOps::GetCVar(Params);
	}
	if (Command == TEXT("set_cvar"))
	{
		return FCortexEditorUtilityOps::SetCVar(Params);
	}
	if (Command == TEXT("list_cvars"))
	{
		return FCortexEditorUtilityOps::ListCVars(Params);
	}
	if (PIEState.IsValid() && Command == TEXT("set_time_dilation"))
	{
		return FCortexEditorUtilityOps::SetTimeDilation(*PIEState, Params);
	}
	if (PIEState.IsValid() && Command == TEXT("get_world_info"))
	{
		return FCortexEditorUtilityOps::GetWorldInfo(*PIEState);
	}
	if (LogCapture.IsValid() && Command == TEXT("get_recent_logs"))
	{
		LogCapture->EnsureCapturing();
		return FCortexEditorUtilityOps::GetRecentLogs(*LogCapture, Params);
	}
	if (Command == TEXT("get_viewport_info"))
	{
		return FCortexEditorViewportOps::GetViewportInfo(Params);
	}
	if (Command == TEXT("capture_screenshot"))
	{
		return FCortexEditorViewportOps::CaptureScreenshot(Params);
	}
	if (Command == TEXT("capture_editor_panel"))
	{
		return FCortexEditorViewportOps::CaptureEditorPanel(Params);
	}
	if (Command == TEXT("set_viewport_camera"))
	{
		return FCortexEditorViewportOps::SetViewportCamera(Params);
	}
	if (Command == TEXT("focus_actor"))
	{
		return FCortexEditorViewportOps::FocusActor(Params);
	}
	if (Command == TEXT("focus_node"))
	{
		return FCortexEditorViewportOps::FocusNode(Params);
	}
	if (Command == TEXT("set_viewport_mode"))
	{
		return FCortexEditorViewportOps::SetViewportMode(Params);
	}
	if (Command == TEXT("run_python"))
	{
		return FCortexEditorUtilityOps::RunPython(Params, MoveTemp(DeferredCallback));
	}
	if (Command == TEXT("live_coding_compile"))
	{
		return FCortexEditorTurnaroundOps::LiveCodingCompile(Params, MoveTemp(DeferredCallback));
	}
	if (Command == TEXT("wait_ready"))
	{
		return FCortexEditorTurnaroundOps::WaitReady(Params, MoveTemp(DeferredCallback));
	}
	if (Command == TEXT("list_blueprint_breakpoints"))
	{
		return FCortexEditorBlueprintDebuggerOps::ListBreakpoints();
	}
	if (Command == TEXT("set_blueprint_breakpoints_enabled"))
	{
		return FCortexEditorBlueprintDebuggerOps::SetBreakpointsEnabled(Params);
	}
	if (Command == TEXT("resume_blueprint_debugger"))
	{
		return FCortexEditorBlueprintDebuggerOps::ResumeDebugger(Params);
	}
	if (Command == TEXT("capture_stats"))
	{
		return FCortexEditorStatsOps::CaptureStats(Params, MoveTemp(DeferredCallback));
	}
	if (Command == TEXT("get_frame_timing"))
	{
		return FCortexEditorPerfOps::GetFrameTiming(Params, MoveTemp(DeferredCallback));
	}
	if (Command == TEXT("capture_gpu"))
	{
		return FCortexEditorPerfOps::CaptureGpu(Params, MoveTemp(DeferredCallback));
	}
	if (Command == TEXT("csv_profile"))
	{
		return FCortexEditorPerfOps::CsvProfile(Params, MoveTemp(DeferredCallback));
	}
	if (Command == TEXT("memory"))
	{
		return FCortexEditorPerfOps::Memory(Params);
	}
	if (Command == TEXT("trace_start"))
	{
		return FCortexEditorPerfOps::TraceStart(Params);
	}
	if (Command == TEXT("trace_stop"))
	{
		return FCortexEditorPerfOps::TraceStop(Params, MoveTemp(DeferredCallback));
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown editor command: %s"), *Command));
}

TArray<FCortexCommandInfo> FCortexEditorCommandHandler::GetSupportedCommands() const
{
	return {
		FCortexCommandInfo{ TEXT("start_pie"), TEXT("Start PIE session. Compiles loaded Blueprints with uncompiled changes first, as Play does, without saving them, also when the request is then refused. Refuses with COMPILE_FAILED while a loaded Blueprint has compile errors, because the engine's pre-play compile-errors prompt is modal and would stall the deferred response. Blueprints listed in allow_errored_blueprints, and those whose errors a user already accepted in the editor, do not refuse it") }
			.Optional(TEXT("mode"), TEXT("string"), TEXT("PIE launch mode: selected_viewport (default; plays inside the active level viewport) or new_window (plays in a separate floating window). Any other value is refused with INVALID_FIELD"))
			.Optional(TEXT("disable_blueprint_breakpoints"), TEXT("boolean"), TEXT("Disable every enabled Blueprint breakpoint before the play session is requested (default false). Breakpoints are saved per user and restored on load, so one left by a person in an earlier session pauses the game thread of an automated run (BLUEPRINT_BREAKPOINT_HIT); the change is persisted. editor.list_blueprint_breakpoints first to record what was enabled; editor.set_blueprint_breakpoints_enabled with node_paths restores them. Not applied when the request is refused"))
			.Optional(TEXT("allow_errored_blueprints"), TEXT("array"), TEXT("Asset paths of Blueprints whose compile errors are accepted for play, as answering the engine prompt with yes does (no warning until their next compile). Any other loaded Blueprint with compile errors still refuses the request; paths that are not loaded or have no errors are ignored. A level Blueprint with errors cannot be accepted. The success reply lists the accepted ones in accepted_errored_blueprints"))
			.Optional(TEXT("save_dir"), TEXT("string"), TEXT("Where the session's SaveGame files go: project (default, Saved/SaveGames) or isolated (Saved/Cortex/PlaytestSaves, emptied first; the SaveGame files the game reads and writes through the engine never come from or reach Saved/SaveGames). Isolated replies add save_dir and save_path, and a seeded start save_seed and seeded_files. Refused rather than run on the real saves when it cannot be promised: another save system, Run Under One Process off, or an engine older than 5.8"))
			.Optional(TEXT("save_seed"), TEXT("string"), TEXT("With save_dir isolated: copy the set in <project>/.cortex/save_sets/<save_seed>/ into the isolated folder first. Letters, digits, _ and -")),
		FCortexCommandInfo{ TEXT("stop_pie"), TEXT("Stop PIE session") },
		FCortexCommandInfo{ TEXT("pause_pie"), TEXT("Pause PIE") },
		FCortexCommandInfo{ TEXT("resume_pie"), TEXT("Resume PIE") },
		FCortexCommandInfo{ TEXT("get_pie_state"), TEXT("Get PIE state, plus screen_locked, pie_window_visible, and pie_window_frontmost diagnostics; an isolated session adds save_dir and save_path, and a seeded one save_seed and seeded_files") },
		FCortexCommandInfo{ TEXT("restart_pie"), TEXT("Restart PIE session") }
			.Optional(TEXT("mode"), TEXT("string"), TEXT("PIE launch mode: selected_viewport (default) or new_window (separate floating window). Any other value is refused with INVALID_FIELD before PIE is stopped"))
			.Optional(TEXT("disable_blueprint_breakpoints"), TEXT("boolean"), TEXT("Disable every enabled Blueprint breakpoint before the play session is requested (default false). Breakpoints are saved per user and restored on load, so one left by a person in an earlier session pauses the game thread of an automated run (BLUEPRINT_BREAKPOINT_HIT); the change is persisted. editor.list_blueprint_breakpoints first to record what was enabled; editor.set_blueprint_breakpoints_enabled with node_paths restores them. Not applied when the request is refused"))
			.Optional(TEXT("allow_errored_blueprints"), TEXT("array"), TEXT("Asset paths of Blueprints whose compile errors are accepted for play, as answering the engine prompt with yes does (no warning until their next compile). Any other loaded Blueprint with compile errors still refuses the request; paths that are not loaded or have no errors are ignored. A level Blueprint with errors cannot be accepted. The success reply lists the accepted ones in accepted_errored_blueprints"))
			.Optional(TEXT("save_dir"), TEXT("string"), TEXT("project or isolated, as start_pie. An isolated session stays isolated and keeps its saves across a restart, also when isolated is passed again, so a restart can load what was saved; save_seed empties and reseeds. The reply has the same save fields as start_pie"))
			.Optional(TEXT("save_seed"), TEXT("string"), TEXT("As start_pie: empties the isolated folder and copies this set into it")),
		FCortexCommandInfo{ TEXT("inject_key"), TEXT("Inject keyboard input into PIE. focus=viewport (default) focuses the PIE game viewport before press and release; focus=keep preserves the current Slate keyboard focus so focused widgets receive keys, arrow/Tab navigation, and parent NativeOnKeyDown bubbling, and refuses press and tap with INVALID_OPERATION if keyboard focus is outside the PIE viewport; a release then goes straight to the PIE viewport that has the key down. A key held by press is released when the connection that pressed it closes, unless a later release, press, tap or mapped_keys action took it over. Keys bound to a PlayWorld editor command (Escape stops PIE, F8 ejects, F10 steps) are refused unless allow_editor_shortcut is true, so an injected key cannot silently end or alter the session. Replies press_handled for press and tap, release_handled for release (whether Slate handled the event; tap release lands later and is not reported), plus focused_before (focus on arrival) and focused_after (focus after press/release; for tap, right after press) as {name, class, slate_type} (name/class from nearest UMG owner) or null") }
			.Required(TEXT("key"), TEXT("string"), TEXT("Key to inject"))
			.Optional(TEXT("action"), TEXT("string"), TEXT("tap, press, or release"))
			.Optional(TEXT("duration_ms"), TEXT("number"), TEXT("Press duration in milliseconds"))
			.Optional(TEXT("allow_editor_shortcut"), TEXT("boolean"), TEXT("Dispatch a key whose chord is bound to a PlayWorld editor command (default false refuses it)"))
			.Optional(TEXT("focus"), TEXT("string"), TEXT("viewport (default: move focus to PIE viewport) or keep (preserve current Slate keyboard focus)"))
			.Optional(TEXT("observe"), TEXT("object"), TEXT("After the command, settle and add changes to the reply: added, removed and changed viewport widgets, new errors and warnings. {} or {settle: seconds, default 0.3} or {wait: qa.wait_for params}")),
		FCortexCommandInfo{ TEXT("inject_mouse"), TEXT("Inject Slate mouse input into PIE. click is a real sequence: a move to the point, the press, then the release on a later tick after hold_ms, so a table or list row that selects on the release of a press it captured selects like a real click; the reply waits for the release and reports press_handled and release_handled separately, with press_handler and release_handler naming the widget that handled each (slate_type, and name/class/object_path of the nearest UMG widget) so a click consumed by another widget can be told apart, both omitted when no widget handled it; a click without a deferred reply (core.batch_query runs subcommands that way) is refused with INVALID_OPERATION instead of half-running, and a click cancelled between press and release answers OperationCancelled (closing the connection that sent the click cancels it without an answer; the button is then still released shortly after, which can click the widget). press holds the button down and release lets it up, each answering at once with press_handled or release_handled and its handler; between them move carries the button, so press, move, release drags a widget, in front of other applications or behind them. A release without x/y lets go where the held pointer is, and one with another point moves there first. A held button is released when the connection that pressed it closes, and let go without a button up (nothing is clicked or dropped) when PIE ends. space=viewport takes x/y as PIE viewport pixels (the pixels capture_screenshot counts in width/height) and reports the resolved screen point as x/y plus the requested pixel as viewport_x/viewport_y; space=screen (default) takes Slate screen coordinates. action move places the real OS cursor and the PIE viewport's cached cursor position at the requested screen point when it lies inside the PIE viewport, then dispatches the move, so hover persists across the engine's real-cursor re-sample; the first placement per PIE session records the OS cursor and restores it after PIE if untouched. Outside the viewport, without a PIE player viewport or platform cursor, or under hidden-cursor mouse capture, the Slate move is still dispatched and cursor_moved is false. target=pie_window routes move/click/press/release/scroll inside the PIE window's Slate hierarchy even when another window covers the point; a release keeps the target of its press, as does a move without one; its press focuses the PIE viewport, and its click gives the widgets under the point their hover before the press and again before the release, so a button (which clicks only while hovered) clicks without the real pointer over it. Reports handled for move and scroll, and hover_possible (bool) plus, when false, reason (screen_locked, no_pie_window, pie_window_not_visible, modal_dialog_open, mouse_captured, pie_window_not_under_cursor). Use set_pie_cursor for cursor-driven gameplay") }
			.Required(TEXT("action"), TEXT("string"), TEXT("click, press, release, move, or scroll"))
			.Optional(TEXT("button"), TEXT("string"), TEXT("left (default), right, or middle; used for click, press and release"))
			.Optional(TEXT("x"), TEXT("number"), TEXT("Screen-space X coordinate (default: current cursor X); with space=viewport a PIE viewport pixel, 0 <= x < viewport width"))
			.Optional(TEXT("y"), TEXT("number"), TEXT("Screen-space Y coordinate (default: current cursor Y); with space=viewport a PIE viewport pixel, 0 <= y < viewport height"))
			.Optional(TEXT("delta"), TEXT("number"), TEXT("Scroll delta; required for scroll"))
			.Optional(TEXT("space"), TEXT("string"), TEXT("screen (default: Slate screen coordinates) or viewport (x/y are PIE viewport pixels, the pixels capture_screenshot counts in width/height; a pixel outside the viewport is refused)"))
			.Optional(TEXT("hold_ms"), TEXT("number"), TEXT("click only: milliseconds the press is held before the release tick, 0 to 2000 (default 50); the release always lands on a later tick, so 0 means the next tick"))
			.Optional(TEXT("target"), TEXT("string"), TEXT("auto (default: Slate hit-testing, which a covering window can win) or pie_window (route the pointer event inside the PIE window's Slate hierarchy without moving the OS cursor; a click can focus/capture the PIE viewport as a real click does)"))
			.Optional(TEXT("observe"), TEXT("object"), TEXT("After the command, settle and add changes to the reply: added, removed and changed viewport widgets, new errors and warnings. {} or {settle: seconds, default 0.3} or {wait: qa.wait_for params}")),
		FCortexCommandInfo{ TEXT("set_pie_cursor"), TEXT("Place the real OS cursor, and the PIE viewport's cached cursor position, at a PIE viewport pixel so APlayerController::GetMousePosition (and deprojection from it) keeps reporting it; inject_mouse move also places the real cursor there. The override lasts until the real mouse moves. The first call of a PIE session records the OS cursor and it is restored one tick after PIE ends, only if it is still where this command put it. Replies x, y (applied pixels), viewport_size, player_mouse_position (the player controller's GetMousePosition readback, null when unavailable), hover_possible (bool), and reason when hover_possible is false (screen_locked, no_pie_window, pie_window_not_visible, modal_dialog_open, mouse_captured, pie_window_not_under_cursor). PIE_NOT_ACTIVE without a PIE player viewport; INVALID_FIELD for a position outside the viewport; INVALID_OPERATION while the viewport holds hidden-cursor mouse capture; NOT_AVAILABLE without a platform cursor") }
			.Required(TEXT("x"), TEXT("number"), TEXT("PIE viewport pixel X, 0 <= x < viewport width; not DPI-scaled"))
			.Required(TEXT("y"), TEXT("number"), TEXT("PIE viewport pixel Y, 0 <= y < viewport height; not DPI-scaled"))
			.Optional(TEXT("space"), TEXT("string"), TEXT("viewport (the only value: x/y are always PIE viewport pixels)"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("inject_input_action"), TEXT("Inject Enhanced Input into active PIE. delivery=inject (default) supplies one frame of action value; delivery=mapped_keys presses one selected key currently mapped to the action (keyboard preferred), which is what CommonUI action bindings listen to (plain action injection does not drive them); mapped_keys replies press_handled, whether Slate handled the press") }
			.Required(TEXT("action_name"), TEXT("string"), TEXT("Input action: object path (/Game/Input/IA_Jump.IA_Jump), package path (/Game/Input/IA_Jump), or the name of a loaded action"))
			.Optional(TEXT("value"), TEXT("any"), TEXT("Number or x/y/z numeric object; action type determines axes; defaults to 1 (delivery=inject)"))
			.Optional(TEXT("delivery"), TEXT("string"), TEXT("inject (default: one frame of Enhanced Input) or mapped_keys (press one selected key currently mapped to the action; drives CommonUI action bindings)"))
			.Optional(TEXT("duration_ms"), TEXT("number"), TEXT("Press duration for delivery=mapped_keys in milliseconds (default 100)"))
			.Optional(TEXT("allow_editor_shortcut"), TEXT("boolean"), TEXT("Allow a mapped key whose chord executes a PlayWorld editor command (default false refuses the delivery)")),
		FCortexCommandInfo{ TEXT("inject_input_continuous"), TEXT("Start, update, or stop session-owned Enhanced Input in active PIE") }
			.Required(TEXT("action_name"), TEXT("string"), TEXT("Input action: object path (/Game/Input/IA_Jump.IA_Jump), package path (/Game/Input/IA_Jump), or the name of a loaded action"))
			.Optional(TEXT("value"), TEXT("any"), TEXT("Number or x/y/z numeric object; defaults to 1; unused for stop"))
			.Optional(TEXT("mode"), TEXT("string"), TEXT("start (default), update, or stop; update requires an owned run"))
			.Optional(TEXT("duration_ms"), TEXT("number"), TEXT("Finite positive start duration; the start replies at once with injecting:true and the run stops itself after this time (a later stop reports owned:false). Omitted runs until stop or session cancellation")),
		FCortexCommandInfo{ TEXT("inject_input_sequence"), TEXT("Execute timed input sequence") }
			.Required(TEXT("steps"), TEXT("array"), TEXT("Timed input steps to execute; a mouse step takes the inject_mouse actions, so press, move and release steps drag")),
		FCortexCommandInfo{ TEXT("capture_screenshot"), TEXT("Capture a viewport to PNG with explicit camera provenance. PIE source reads the PIE viewport through Slate, so UMG is included (includes_ui true); editor source redraws the active level viewport, scene only (includes_ui false). region or widget crops the image and the reply reports the applied region. Through editor_cmd the reply also carries the picture, fitted after any crop to max_width (default 800, up to 16384) and max_bytes (default 1 MiB, up to 32 MiB), with inline_scale = inline_width / width: the inject_mouse viewport pixel is image x / inline_scale + region.x, likewise y. Raise both bounds for full size; inline=false returns only the path of the full-size file. In a direct editor_cmd call only: frames (2-16) with interval_ms (default 250) returns one labelled contact sheet; compare_to (absolute path of an earlier capture) returns changed=false with no picture, or changed_region and one before/after picture, counting pixels whose channels differ by more than tolerance (default 16)") }
			.Optional(TEXT("output_path"), TEXT("string"), TEXT("PNG path; relative paths resolve against the project directory (default Saved/CortexScreenshots/cortex_<timestamp>.png)"))
			.Optional(TEXT("source"), TEXT("string"), TEXT("auto (default; the PIE viewport while PIE plays, else the active level viewport; falls back to the scene-only readback, source editor, when the Slate capture is unavailable), editor (active level viewport, scene only), or pie (PIE viewport, UI included; PIE_NOT_ACTIVE without PIE or during Simulate-In-Editor; no fallback). The response reports source and includes_ui"))
			.Optional(TEXT("region"), TEXT("object"), TEXT("Crop to {x, y, width, height} in whole viewport pixels, clipped to the image"))
			.Optional(TEXT("widget"), TEXT("string"), TEXT("Crop to a live widget ref from umg.find_live or get_live_tree (PIE source only, no fallback; not with region)")),
		FCortexCommandInfo{ TEXT("capture_editor_panel"), TEXT("Render an Editor panel to PNG through Slate (no OS screen-capture permission): an asset editor, its Details panel or graph, or a top-level window") }
			.Optional(TEXT("asset_path"), TEXT("string"), TEXT("Asset whose editor is opened or focused and captured; maps are refused. Without it the active top-level window (main frame when the editor is in the background) is the root"))
			.Optional(TEXT("panel"), TEXT("string"), TEXT("editor (default with asset_path; asset editor tab content), window (default without; whole top-level window), details (largest visible Details panel), graph (largest visible graph editor)"))
			.Optional(TEXT("output_path"), TEXT("string"), TEXT("PNG path; relative paths resolve against the project directory (default Saved/CortexScreenshots/cortex_panel_<timestamp>.png)"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("get_viewport_info"), TEXT("Get viewport state for the view a caller is looking at. target auto (default) follows the running PIE session exactly like capture_screenshot source=auto, editor reads the level editor viewport, pie requires a running session (PIE_NOT_ACTIVE otherwise, including Simulate-In-Editor). The reply names source (editor or pie) and pie_active; the PIE branch reports the PIE viewport's pixel resolution, the window's client-area origin in screen space (viewport_origin, the base capture_screenshot pixels map from), the player camera location/rotation (camera_provenance player_camera_manager) and view_mode game. Also reports screen_locked, pie_window_visible, pie_window_frontmost, camera_available and camera_provenance") }
			.Optional(TEXT("target"), TEXT("string"), TEXT("auto (default: the PIE viewport while PIE runs, else the level editor viewport), editor, or pie")),
		FCortexCommandInfo{ TEXT("set_viewport_camera"), TEXT("Position editor viewport camera; possessed PIE requires explicit transient override") }
			.Required(TEXT("location"), TEXT("object"), TEXT("Camera location with numeric x/y/z"))
			.Optional(TEXT("rotation"), TEXT("object"), TEXT("Camera rotation with numeric pitch/yaw/roll"))
			.Optional(TEXT("allow_during_pie"), TEXT("boolean"), TEXT("Allow transient editor-client change during possessed PIE; does not control game camera")),
		FCortexCommandInfo{ TEXT("focus_actor"), TEXT("Frame actor in viewport") }
			.Required(TEXT("actor_path"), TEXT("string"), TEXT("Actor path to frame (alias: actor_name, actor)"))
			.Optional(TEXT("actor_name"), TEXT("string"), TEXT("Alias of actor_path, used when actor_path is absent or empty"))
			.Optional(TEXT("actor"), TEXT("string"), TEXT("Alias of actor_path, used when actor_path and actor_name are absent or empty")),
		FCortexCommandInfo{ TEXT("focus_node"), TEXT("Open Blueprint editor and focus a specific graph node; graph_guid selects the graph when several graphs share a name (graph_guid is published by graph.list_graphs)") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Graph node identifier"))
			.Optional(TEXT("graph_name"), TEXT("string"), TEXT("Optional graph name; with graph_guid it must name that graph (INVALID_FIELD otherwise)"))
			.Optional(TEXT("graph_guid"), TEXT("string"), TEXT("Optional GraphGuid of the graph holding the node, any graph of the Blueprint including nested graphs; GRAPH_NOT_FOUND when unknown, INVALID_FIELD when malformed or shared by several graphs")),
		FCortexCommandInfo{ TEXT("set_viewport_mode"), TEXT("Change view mode") }
			.Required(TEXT("mode"), TEXT("string"), TEXT("Viewport mode name")),
		FCortexCommandInfo{ TEXT("execute_console_command"), TEXT("Run a console command in the PIE world while PIE is active, else in the editor world (EDITOR_NOT_READY only when neither exists). Dispatch order: world Exec, console manager, then in PIE the first local player as the in-game console does (cheat manager, viewport and exec functions of the player controller, pawn and HUD), otherwise engine Exec (handles stat). The response reports world (pie or editor) and route (world_exec, console, local_player, engine_exec)") }
			.Required(TEXT("command"), TEXT("string"), TEXT("Console command to execute")),
		FCortexCommandInfo{ TEXT("get_cvar"), TEXT("Get an editor console variable") }
			.Required(TEXT("name"), TEXT("string"), TEXT("Console variable name")),
		FCortexCommandInfo{ TEXT("set_cvar"), TEXT("Set an editor console variable with ECVF_SetByConsole") }
			.Required(TEXT("name"), TEXT("string"), TEXT("Console variable name"))
			.Required(TEXT("value"), TEXT("string"), TEXT("Value to set; JSON numbers/bools may be represented as strings")),
		FCortexCommandInfo{ TEXT("list_cvars"), TEXT("List editor console variables and commands by name pattern") }
			.Optional(TEXT("pattern"), TEXT("string"), TEXT("Case-insensitive substring or prefix filter"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Maximum results, clamped to 1..500")),
		FCortexCommandInfo{ TEXT("get_recent_logs"), TEXT("Get recent log entries") }
			.Optional(TEXT("severity"), TEXT("string"), TEXT("Minimum severity filter"))
			.Optional(TEXT("since_seconds"), TEXT("number"), TEXT("Only include entries newer than this many seconds; exactly -1 disables time filtering"))
			.Optional(TEXT("since_cursor"), TEXT("number"), TEXT("Resume from a previous cursor"))
			.Optional(TEXT("until_cursor"), TEXT("number"), TEXT("Inclusive end-of-window cursor pinning the window"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Maximum retained entries, 1..2000; omitted uses 200"))
			.Optional(TEXT("count_only"), TEXT("boolean"), TEXT("Return window metadata and matched_count without entry rows"))
			.Optional(TEXT("category"), TEXT("string"), TEXT("Optional log category filter"))
			.Optional(TEXT("contains"), TEXT("string"), TEXT("Case-insensitive substring match on the log message; combines with category and severity")),
		FCortexCommandInfo{ TEXT("set_time_dilation"), TEXT("Set game time scale") }
			.Required(TEXT("factor"), TEXT("number"), TEXT("Global time dilation factor")),
		FCortexCommandInfo{ TEXT("get_editor_state"), TEXT("Get general editor state") },
		FCortexCommandInfo{ TEXT("list_blueprint_breakpoints"), TEXT("Read-only pre-flight: every persisted Blueprint breakpoint (loaded or not) with blueprint_path, node_path, graph_name, node_name, enabled and loaded (node_title/node_class/node_guid when the node is loaded), count and enabled_count, break_on_exceptions, and paused/paused_at while the game thread is stopped in the Blueprint debugger. Breakpoints are saved per user and restored on load, so one left in an earlier session stops an automated PIE run. Answers while the debugger is paused") }
			.SafeWhilePaused(),
		FCortexCommandInfo{ TEXT("set_blueprint_breakpoints_enabled"), TEXT("Enable or disable persisted Blueprint breakpoints, all of them or only node_paths (as reported by list_blueprint_breakpoints; an unknown path refuses the whole call). Persisted to the user's editor settings. Replies changed, changed_node_paths (pass them back with enabled true to restore exactly what was disabled), count and enabled_count. Answers while the debugger is paused") }
			.Required(TEXT("enabled"), TEXT("boolean"), TEXT("true to enable, false to disable"))
			.Optional(TEXT("node_paths"), TEXT("array"), TEXT("Only these breakpoints (node_path values from list_blueprint_breakpoints); default all"))
			.StrictParams()
			.SafeWhilePaused(),
		FCortexCommandInfo{ TEXT("resume_blueprint_debugger"), TEXT("Continue a game thread stopped in the Blueprint debugger, through the engine's own Continue action, for callers that cannot press Resume. INVALID_OPERATION when not paused. Disables every enabled breakpoint first unless disable_breakpoints is false, and replies breakpoints_disabled (node paths). Break-on-exception stops are not breakpoints and can pause again (break_on_exceptions). Answers while the debugger is paused") }
			.Optional(TEXT("disable_breakpoints"), TEXT("boolean"), TEXT("Disable every enabled breakpoint before resuming (default true); false resumes and keeps them armed"))
			.SafeWhilePaused(),
		FCortexCommandInfo{ TEXT("get_world_info"), TEXT("Get PIE world metadata") },
		FCortexCommandInfo{ TEXT("run_python"), TEXT("Run trusted editor Python as a high-trust escape hatch; prefer structured Cortex commands; can mutate assets/files. Use these instead for: live widgets (umg.find_live, umg.get_live_tree, umg.act), waits and sleeps (qa.wait_for), console commands (editor.execute_console_command), screenshots (editor.capture_screenshot)") }
			.Required(TEXT("code"), TEXT("string"), TEXT("Python code to execute inside the local editor process"))
			.Optional(TEXT("run_next_tick"), TEXT("boolean"), TEXT("Run on the next core ticker tick; requires deferred callback")),
		FCortexCommandInfo{ TEXT("live_coding_compile"), TEXT("Trigger a Live Coding patch and answer when it completes (success, no_changes, failure, cancelled, in_progress); NOT_AVAILABLE when the build has no Live Coding or it is not started for this session (it is never started by this command). The patch build blocks the editor until it finishes, so the MCP/transport timeout must cover the compile time (the server allows up to 1800 s). New reflected types (UCLASS/USTRUCT/UPROPERTY changes) need a full editor build instead")}
			.StrictParams(),
		FCortexCommandInfo{ TEXT("wait_ready"), TEXT("Answer once the editor is usable: GEditor valid, Asset Registry finished loading, no asset (shader, texture, mesh) compilation pending; TIMEOUT otherwise. Blueprint compiles run synchronously on the game thread and are never pending between ticks, so they are not a condition. Then opens every reopen_assets path in its asset editor and reports opened and failed (maps are refused, never opened). The transport waits timeout plus a short grace. timeout_s is accepted as an alias when timeout is absent (exactly one of the two). Never restarts the editor") }
			.Optional(TEXT("reopen_assets"), TEXT("array"), TEXT("Asset paths to open in their asset editors once the editor is ready"))
			.Optional(TEXT("timeout"), TEXT("number"), TEXT("Seconds to wait for readiness, greater than 0 and at most 3600 (default 120)"))
			.Optional(TEXT("timeout_s"), TEXT("number"), TEXT("Alias of timeout for callers who use the MCP wrapper's timeout_s name inside params; exactly one of timeout or timeout_s"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("capture_stats"), TEXT("Average the engine stats call tree over N frames and answer once when done (deferred). Per-function cost: Blueprint and native UFunction scopes appear as stats named after the function or its asset. Reply: frame_count, first_frame, last_frame, frame_time_ms {avg, max}, nodes (trees of {name, description, inclusive_ms, exclusive_ms, calls_per_frame, children}, per-frame averages; calls_per_frame is fractional) and truncated. Only one capture runs at a time (INVALID_OPERATION otherwise, also when stats are compiled out). Reaching the deadline answers TIMEOUT and releases the capture. Does not toggle stat groups or Blueprint verbose stats; PIE is not required. MCP callers pass a timeout_s of at least timeout_seconds plus a few seconds") }
			.Optional(TEXT("frames"), TEXT("number"), TEXT("Frames to average, integer 1 to 600 (default 60)"))
			.Optional(TEXT("filter"), TEXT("array"), TEXT("Case-insensitive substrings matched against each stat's short name and description; the reply holds the matching subtrees as roots. Without a filter the roots are the thread nodes"))
			.Optional(TEXT("max_depth"), TEXT("number"), TEXT("Maximum tree depth per root, integer 1 to 64 (default 6); deeper nodes set truncated"))
			.Optional(TEXT("min_ms"), TEXT("number"), TEXT("Drop nodes whose averaged inclusive time per frame is below this many milliseconds, 0 or more (default 0)"))
			.Optional(TEXT("timeout_seconds"), TEXT("number"), TEXT("Capture deadline in seconds, 1 to 300 (default 30); also extends the transport wait. TIMEOUT when fewer than frames frames arrived by then")),
		FCortexCommandInfo{ TEXT("get_frame_timing"), TEXT("Measure per-frame timing over N engine frames and answer once when done (deferred): frame_time_ms {avg, min, p50, p95, p99, max}, fps {avg, min}, game_thread_ms {avg, max}, render_thread_ms {avg, max}, gpu_ms {avg, max} (omitted when no GPU timing), worst_frames (top 5 {frame_index, ms}), frame_count, source and elapsed_seconds. Reports frame distribution and thread/GPU split; use capture_stats for per-function CPU scopes. source auto follows PIE when active; pie requires active PIE (PIE_NOT_ACTIVE otherwise) and answers PIE_TERMINATED if PIE ends; editor works without PIE. Only one frame timing capture runs at a time; reaching timeout_seconds answers TIMEOUT and releases it") }
			.Optional(TEXT("frames"), TEXT("number"), TEXT("Engine frames to sample, integer 1 to 600 (default 60)"))
			.Optional(TEXT("source"), TEXT("string"), TEXT("auto (default: pie while PIE runs, else editor), pie (requires active PIE; PIE_NOT_ACTIVE otherwise), or editor"))
			.Optional(TEXT("timeout_seconds"), TEXT("number"), TEXT("Capture deadline in seconds, 1 to 300 (default 30); TIMEOUT releases the capture")),
		FCortexCommandInfo{ TEXT("capture_gpu"), TEXT("Capture per-queue GPU pass timings from the engine GPU profiler stats over N frames and answer once when done (deferred). Reply: frame_count, queue_count, passes [{name, queue, duration_ms, max_ms}] (sorted by average duration desc; top_n for passes=top or all up to 500), truncated, and output_path when a JSON report was written. Queue Total records are excluded from passes; total-only capture or an RHI/platform without GPU pass stats answers NOT_AVAILABLE. One capture at a time; timeout_seconds answers TIMEOUT and releases the capture after unsubscribing") }
			.Optional(TEXT("frames"), TEXT("number"), TEXT("Frames to average, integer 1 to 600 (default 30)"))
			.Optional(TEXT("passes"), TEXT("string"), TEXT("top (default: top_n passes) or all (up to 500)"))
			.Optional(TEXT("top_n"), TEXT("number"), TEXT("Number of passes for passes=top, integer 1 to 200 (default 20)"))
			.Optional(TEXT("output_path"), TEXT("string"), TEXT("Optional JSON report path (project-relative or under Saved/Content/Config; .json forced)"))
			.Optional(TEXT("timeout_seconds"), TEXT("number"), TEXT("Capture deadline in seconds, 1 to 300 (default 30); TIMEOUT releases the capture")),
		FCortexCommandInfo{ TEXT("csv_profile"), TEXT("Capture the CSV profiler for a duration and answer once the file is written (deferred): output_path, row_count, column_count, columns (up to 64 series names), summary {column: {avg, max, p95}}, truncated and duration_seconds. The CSV footer header is authoritative (late columns included); the file holds every column while the inline columns/summary are capped at 64. categories optionally enables CSV categories for the capture and restores their previous state afterwards; unknown categories are INVALID_FIELD. Refuses when another CSV capture is active/finalizing or csv.CompressionMode=1 forces gzip; timeout_seconds calls EndCapture and stops the capture before replying TIMEOUT") }
			.Optional(TEXT("seconds"), TEXT("number"), TEXT("Capture duration in seconds, 0.5 to 120 (default 2)"))
			.Optional(TEXT("categories"), TEXT("array"), TEXT("Optional CSV category names to enable for this capture (restored afterwards)"))
			.Optional(TEXT("output_path"), TEXT("string"), TEXT("Optional CSV path (project-relative or under Saved/Content/Config; .csv forced)"))
			.Optional(TEXT("timeout_seconds"), TEXT("number"), TEXT("Overall deadline in seconds, 1 to 300 (default 30); timeout stops the capture and replies TIMEOUT")),
		FCortexCommandInfo{ TEXT("memory"), TEXT("Return process memory totals and, for detail classes or assets, the top-N entries by exclusive UObject resource size plus a JSON report containing the full ranked entries. Reply: detail, total_used_mb, total_physical_mb, available_physical_mb, peak_used_mb, top_n, top_entries [{name, mb, count}], total_entries, report_path, truncated. detail summary returns totals with an empty top_entries. Synchronous snapshot") }
			.Optional(TEXT("detail"), TEXT("string"), TEXT("classes (default: by UClass name), assets (by outermost package name), or summary (totals only)"))
			.Optional(TEXT("top_n"), TEXT("number"), TEXT("Inline top entries, integer 1 to 100 (default 20)"))
			.Optional(TEXT("output_path"), TEXT("string"), TEXT("Optional JSON report path (project-relative or under Saved/Content/Config; .json forced; default Saved/CortexPerf/memory_<timestamp>.json)"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("trace_start"), TEXT("Start an Unreal Insights trace to a .utrace file owned by Cortex (one at a time). Reply: trace_id, path (the engine's effective path), channels and started_at_seconds. Refuses NOT_AVAILABLE when trace support is compiled out/disabled, INVALID_OPERATION when any trace is already active/pending or the destination file exists, and never truncates or overwrites. Pass the returned trace_id to trace_stop; channels are restored to the previous active set when the trace stops") }
			.Optional(TEXT("channels"), TEXT("array"), TEXT("Optional channel names/preset (1 to 32 tokens of [A-Za-z0-9_], e.g. default, cpu, gpu, frame, bookmark); omitted uses default"))
			.Optional(TEXT("output_path"), TEXT("string"), TEXT("Optional trace path (project-relative or under Saved/Content/Config; .utrace forced; default Saved/CortexPerf/trace_<timestamp>.utrace)"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("trace_stop"), TEXT("Stop the Cortex-owned trace identified by trace_id and answer once the writer has flushed (deferred): trace_id, path, size_bytes and duration_seconds. Wrong ids are INVALID_FIELD and never stop the active trace; INVALID_OPERATION when no owned trace is active or the engine destination no longer matches. Retries a still-pending stop on the ticker and answers TIMEOUT if flushing exceeds timeout_seconds (the trace is already stopped)") }
			.Required(TEXT("trace_id"), TEXT("string"), TEXT("trace_id returned by trace_start"))
			.Optional(TEXT("timeout_seconds"), TEXT("number"), TEXT("Stop/flush deadline in seconds, 1 to 120 (default 15)"))
			.StrictParams(),
	};
}

void FCortexEditorCommandHandler::SetClientIdProvider(TFunction<uint32()> Provider)
{
	ClientIdProvider = MoveTemp(Provider);
}

void FCortexEditorCommandHandler::OnTcpClientDisconnected(const uint32 ClientId)
{
	if (PIEState.IsValid())
	{
		UE_LOG(LogCortexEditor, Log, TEXT("TCP client %u disconnected — cancelling its pending input"), ClientId);
		PIEState->CancelInputForClosedConnection(ClientId);
	}
}
