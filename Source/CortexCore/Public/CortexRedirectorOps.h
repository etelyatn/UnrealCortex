#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

/** Neutral redirector asset operations shared by core and the Blueprint compatibility alias. */
class CORTEXCORE_API FCortexRedirectorOps
{
public:
	/**
	 * Fix up redirectors under a content path.
	 * Params: path (string, required), recursive (boolean, optional, default true),
	 * dry_run (boolean, optional, default false).
	 * Real fixup refuses referenced redirectors before mutation (interactive engine dialog).
	 */
	static FCortexCommandResult FixupRedirectors(const TSharedPtr<FJsonObject>& Params);
};
