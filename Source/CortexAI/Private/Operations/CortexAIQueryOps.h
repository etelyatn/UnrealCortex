#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

struct FCortexAIQueryOps
{
	static FCortexCommandResult List(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult Get(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult AddOption(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult RemoveOption(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult AddTest(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult RemoveTest(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SetNodeProperties(const TSharedPtr<FJsonObject>& Params);
};
