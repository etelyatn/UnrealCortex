#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

struct FCortexSequencerReadOps
{
	static FCortexCommandResult Get(const TSharedPtr<FJsonObject>& Params);
};
