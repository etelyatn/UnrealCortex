#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "CortexTypes.h"

/**
 * Generic reflected-property access commands:
 * object.describe, object.get and object.set.
 */
class CORTEXCORE_API FCortexObjectPropertyOps
{
public:
	static FCortexCommandResult Describe(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult Get(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult Set(const TSharedPtr<FJsonObject>& Params);
};
