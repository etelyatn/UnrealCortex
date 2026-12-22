#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

class UWorld;

/** Read-only inventory of the navigation system, nav data and nav bounds volumes of a world. */
class FCortexNavInfoOps
{
public:
	static FCortexCommandResult GetInfo(UWorld& World, const FString& WorldLabel, const TSharedPtr<FJsonObject>& Params);
};
