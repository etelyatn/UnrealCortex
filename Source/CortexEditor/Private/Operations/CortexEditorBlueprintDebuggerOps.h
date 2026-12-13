#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

/**
 * Blueprint debugger support (issue 351): the persisted breakpoints, the pause location, and the way
 * out of a pause when nobody can press Resume.
 *
 * list/set/resume answer while the game thread is paused at a breakpoint (their declarations opt in with
 * SafeWhilePaused()). They therefore touch only the breakpoint settings and the engine's own Continue
 * action - never assets, worlds, PIE or batch state.
 */
class FCortexEditorBlueprintDebuggerOps
{
public:
	/** Every persisted breakpoint (loaded or not), whether the debugger is paused, and where. */
	static FCortexCommandResult ListBreakpoints();

	/** Enables or disables persisted breakpoints: all of them, or only the listed node_paths. */
	static FCortexCommandResult SetBreakpointsEnabled(const TSharedPtr<FJsonObject>& Params);

	/** Continues a paused Blueprint debugger through the engine's Continue action. INVALID_OPERATION when not paused. */
	static FCortexCommandResult ResumeDebugger(const TSharedPtr<FJsonObject>& Params);

	/** Disables every breakpoint the user has enabled and returns the node paths it changed. */
	static TArray<FString> DisableAllBreakpoints();

	/**
	 * Where the debugger holds the game thread, as the optional string fields BLUEPRINT_BREAKPOINT_HIT
	 * refusals carry (reason, blueprint_*, graph_name, node_*). Null when the debugger is not paused.
	 */
	static TSharedPtr<FJsonObject> DescribePauseLocation();

	/** Adds blueprint_breakpoints {count, enabled_count} to editor state replies. */
	static void WriteBreakpointSummary(const TSharedPtr<FJsonObject>& Data);

	/** Reads an optional boolean param; INVALID_FIELD when present but not a boolean. */
	static bool TryReadBoolParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Name,
		bool bDefault,
		bool& OutValue,
		FCortexCommandResult& OutError);
};
