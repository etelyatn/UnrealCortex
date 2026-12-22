#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

struct FCortexAITreeReadOps
{
	static FCortexCommandResult List(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult Get(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult Validate(const TSharedPtr<FJsonObject>& Params);
};
