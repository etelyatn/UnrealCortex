#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

namespace CortexCO
{
	class FCortexCOJobRegistry;

	FCortexCommandResult Bake(const TSharedPtr<FJsonObject>& Params, FCortexCOJobRegistry& Registry);
}
