#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

struct FCortexSequencerValidateOps
{
	static FCortexCommandResult Validate(const TSharedPtr<FJsonObject>& Params);
};
