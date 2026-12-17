#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

/** Neutral asset-hygiene commands: validation, registry metadata/tags and structured diff. */
class FCortexAssetHygieneOps
{
public:
	static FCortexCommandResult ValidateAssets(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetAssetMetadata(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SetAssetMetadata(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult DiffAsset(const TSharedPtr<FJsonObject>& Params);
};
