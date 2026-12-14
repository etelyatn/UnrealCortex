#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

class UCustomizableObject;

namespace CortexCO
{
	class FCortexCOJobRegistry;
	struct FCortexCOJob;

	FCortexCommandResult Compile(const TSharedPtr<FJsonObject>& Params, FCortexCOJobRegistry& Registry);

	bool EnqueueCompileForJob(
		UCustomizableObject* Root,
		const TSharedPtr<FCortexCOJob>& Job,
		bool bHighQualityTextureCompression,
		FString& OutErrorCode,
		FString& OutError);
}
