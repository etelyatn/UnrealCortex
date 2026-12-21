#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

class UWorld;

/**
 * Read-only navigation queries. Each operation runs against the given world (editor or PIE) and never creates nav
 * data, rebuilds the navmesh, opens a transaction or dirties a package. A negative answer (off-mesh point, no path) is
 * a successful reply with valid/reachable false and a machine `reason`; only invalid calls are errors.
 */
class FCortexNavQueryOps
{
public:
	static FCortexCommandResult ProjectPoint(UWorld& World, const FString& WorldLabel, const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult FindPath(UWorld& World, const FString& WorldLabel, const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult RandomPoint(UWorld& World, const FString& WorldLabel, const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult TestReachable(UWorld& World, const FString& WorldLabel, const TSharedPtr<FJsonObject>& Params);
};
