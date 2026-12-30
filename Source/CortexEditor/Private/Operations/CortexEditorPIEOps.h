#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FCortexEditorPIEState;

class FCortexEditorPIEOps
{
public:
	static FCortexCommandResult GetPIEState(const FCortexEditorPIEState& PIEState);
	/** bKeepIsolatedSaves restarts an isolated playtest: it stays isolated and keeps its saves unless Params say otherwise. */
	static FCortexCommandResult StartPIE(
		FCortexEditorPIEState& PIEState,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback,
		bool bKeepIsolatedSaves = false);
	static FCortexCommandResult StopPIE(
		FCortexEditorPIEState& PIEState,
		FDeferredResponseCallback DeferredCallback);
	static FCortexCommandResult PausePIE(FCortexEditorPIEState& PIEState);
	static FCortexCommandResult ResumePIE(FCortexEditorPIEState& PIEState);
	static FCortexCommandResult RestartPIE(
		FCortexEditorPIEState& PIEState,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback);
};
