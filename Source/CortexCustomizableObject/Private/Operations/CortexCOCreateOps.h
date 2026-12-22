#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

namespace CortexCO
{
	/** Create a CustomizableObject with its factory graph (base Object node). */
	FCortexCommandResult CreateObject(const TSharedPtr<FJsonObject>& Params);

	/** Create a CustomizableObjectInstance owned by an existing CustomizableObject. */
	FCortexCommandResult CreateInstance(const TSharedPtr<FJsonObject>& Params);
}
