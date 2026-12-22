#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

struct FCortexAITreeWriteOps
{
	static FCortexCommandResult AddNode(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult RemoveNode(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult MoveNode(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SetNodeProperties(const TSharedPtr<FJsonObject>& Params);
};
