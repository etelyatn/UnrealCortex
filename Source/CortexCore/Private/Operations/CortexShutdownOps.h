#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Operations/CortexDirtyPackageOps.h"

/**
 * core.shutdown's exit tick. An accepted non-forced shutdown must not discard a package that became dirty
 * after the request, so the dirty check, the answer and the guard transition are repeated on the tick that
 * requests the exit.
 */
class FCortexShutdownOps
{
public:
	/** UNSAVED_CHANGES response listing the packages; shared by the request-time check and the exit tick. */
	static FCortexCommandResult BuildUnsavedChangesRefusal(const TArray<FCortexDirtyPackageEntry>& DirtyPackages);

	/** Arms the single pending exit; false when one is already armed. */
	static bool TryArmExit();

	/** Drops the pending exit after the exit tick refused it. */
	static void DisarmExit();

	static bool IsExitArmed();

	/**
	 * Exit tick: ends a running play session, re-collects dirty packages, clears them for force=true, and answers
	 * the deferred request.
	 * Returns true when the caller must request the engine exit; the success response was delivered first.
	 * A refusal disarms the exit so a later core.shutdown can retry.
	 */
	static bool RunExitTick(bool bForce, const FDeferredResponseCallback& DeferredCallback);

	/**
	 * Ends a play or simulate session that runs in the editor process. The engine otherwise ends it during
	 * editor teardown, where UEditorEngine::EndPlayMap uses subsystems that are already gone and crashes.
	 */
	static void EndPlaySession();
};
