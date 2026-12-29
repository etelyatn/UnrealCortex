#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "CortexTypes.h"

/** Commands on live objects: object.find and object.call. */
class FCortexObjectLiveOps
{
public:
	static FCortexCommandResult Find(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult Call(const TSharedPtr<FJsonObject>& Params);
};
