#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class UStateTreeSchema;

class FCortexSTAssetOps
{
public:
	static FCortexCommandResult ListAssets(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult CreateAsset(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult DuplicateAsset(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult DeleteAsset(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SaveAsset(const FString& AssetPath);
	/** The default object of a schema class a new asset could use; refuses exactly what CreateAsset refuses. */
	static bool ResolveCreatableSchema(const FString& SchemaClassPath, const UStateTreeSchema*& OutSchema, FCortexCommandResult& OutError);
};
