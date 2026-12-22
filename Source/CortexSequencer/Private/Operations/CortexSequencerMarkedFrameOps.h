#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

struct FCortexSequencerMarkedFrameOps
{
	static FCortexCommandResult Add(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult Remove(const TSharedPtr<FJsonObject>& Params);
};
