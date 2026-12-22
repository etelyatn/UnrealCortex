#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

namespace CortexCO
{
	class FCortexCOJobRegistry;

	FCortexCommandResult ListInstances(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult GetInstance(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult SetParameter(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult ListParameters(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult SetInstanceState(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult UpdateInstance(const TSharedPtr<FJsonObject>& Params, FCortexCOJobRegistry& Registry);
}
