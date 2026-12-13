#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

namespace CortexMetaSound
{
	FCortexCommandResult CreateSource(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult CreatePatch(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult AddNode(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult Connect(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult SetInput(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult AddGraphInput(const TSharedPtr<FJsonObject>& Params);
	FCortexCommandResult AddGraphOutput(const TSharedPtr<FJsonObject>& Params);
} // namespace CortexMetaSound
