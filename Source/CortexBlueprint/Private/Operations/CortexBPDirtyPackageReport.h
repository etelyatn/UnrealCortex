#pragma once

#include "CoreMinimal.h"

/**
 * Packages one Blueprint operation newly dirtied.
 *
 * The engine dirty set is snapshotted on construction and compared after the operation, so a package that
 * was already dirty before the command is never attributed to it. Callers publish the result so the caller
 * can discard those packages deliberately instead of meeting them again at editor shutdown.
 */
class FCortexBPDirtyPackageReport
{
public:
	FCortexBPDirtyPackageReport();

	/** Sorted package names that became dirty after construction. */
	TArray<FString> GetNewlyDirtyPackageNames() const;

private:
	TSet<FString> DirtyPackageNamesBefore;
};
