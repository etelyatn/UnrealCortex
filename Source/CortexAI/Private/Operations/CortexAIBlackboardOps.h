#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

struct FCortexAIBlackboardOps
{
	static FCortexCommandResult Get(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult AddKey(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult UpdateKey(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult RemoveKey(const TSharedPtr<FJsonObject>& Params);
};
