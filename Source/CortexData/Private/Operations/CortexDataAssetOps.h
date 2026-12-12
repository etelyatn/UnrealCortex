
#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

class UDataAsset;
class FCortexDataMutationHelpers;

class FCortexDataAssetOps
{
public:
	static FCortexCommandResult ListDataAssets(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult ListDataAssetClasses(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetDataAsset(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult UpdateDataAsset(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult CreateDataAsset(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult DeleteDataAsset(const TSharedPtr<FJsonObject>& Params);

private:
	friend class FCortexDataMutationHelpers;

	/** Load a DataAsset by asset path, returns nullptr and sets OutError if not found */
	static UDataAsset* LoadDataAsset(const FString& AssetPath, FCortexCommandResult& OutError);

	/** Resolve class name (short name or full path) to a concrete UDataAsset subclass. */
	static UClass* ResolveDataAssetClass(const FString& ClassName, FCortexCommandResult& OutError);

	/** Loaded UDataAsset subclasses that create_data_asset can resolve, filtered and sorted.
	 *  Adds UDataAsset itself when bIncludeAbstract. */
	static TArray<UClass*> CollectDataAssetClasses(bool bIncludeAbstract, const FString& PathFilter);
};
