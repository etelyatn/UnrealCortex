#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

class UMaterialFunction;

/**
 * Material function asset lifecycle: create, list, inspect, update, publish and delete a
 * UMaterialFunction. Graph authoring stays in FCortexMaterialGraphOps.
 */
class FCortexMaterialFunctionOps
{
public:
	static FCortexCommandResult CreateFunction(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult ListFunctions(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetFunction(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult UpdateFunction(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult PublishFunction(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult DeleteFunction(const TSharedPtr<FJsonObject>& Params);

private:
	static UMaterialFunction* LoadFunction(const FString& AssetPath, FCortexCommandResult& OutError);
};
