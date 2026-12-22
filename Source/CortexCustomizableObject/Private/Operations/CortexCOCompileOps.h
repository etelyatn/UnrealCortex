#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Operations/CortexCOOptions.h"

class UCustomizableObject;

namespace CortexCO
{
	class FCortexCOJobRegistry;
	struct FCortexCOJob;

	FCortexCommandResult Compile(const TSharedPtr<FJsonObject>& Params, FCortexCOJobRegistry& Registry);

	bool EnqueueCompileForJob(
		UCustomizableObject* Root,
		const TSharedPtr<FCortexCOJob>& Job,
		const FCompileOverrides& Overrides,
		FString& OutErrorCode,
		FString& OutError);
}
