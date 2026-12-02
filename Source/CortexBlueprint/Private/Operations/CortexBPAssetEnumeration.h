#pragma once

#include "CoreMinimal.h"
#include "AssetRegistry/AssetData.h"
#include "CortexCommandRouter.h"
#include "CortexSafeFileContract.h"

class FJsonObject;

/**
 * Validated request shared by the bulk Blueprint commands (blueprint.compile_all, blueprint.export_migration_analysis):
 * exactly one of path_prefix / paths, an optional types filter and an optional resolved out_path. OutPath is empty
 * when the caller omitted it and the command supports an inline result.
 */
struct FCortexBPEnumerationRequest
{
	bool bHasPrefix = false;
	/** Normalised mounted folder without a trailing slash (bHasPrefix). */
	FString Prefix;
	/** Asset paths exactly as the caller spelled them (!bHasPrefix). */
	TArray<FString> RequestedPaths;
	bool bTypeFilter = false;
	/** Canonical names from FCortexBPAssetOps::GetBlueprintTypeNames. */
	TSet<FString> Types;
	FCortexResolvedFilePath OutPath;
};

struct FCortexBPEnumeratedAsset
{
	FAssetData Asset;
	/** Blueprint type from the registry tags (no load). */
	FString Type;
};

struct FCortexBPEnumeration
{
	/** Matching Blueprints sorted by object path; level script Blueprints never appear. */
	TArray<FCortexBPEnumeratedAsset> Assets;
	/** Requested paths with no registered Blueprint, in request order. */
	TArray<FString> NotFound;
	/** Found Blueprints dropped by the types filter. */
	int32 ExcludedByType = 0;
	/** Blueprints the registry holds under the requested folder before the types filter (path_prefix requests only). */
	int32 MatchedAssets = 0;
};

/** Request validation and Asset Registry enumeration (nothing is loaded) of the bulk Blueprint commands. */
class FCortexBPAssetEnumeration
{
public:
	/**
	 * Validate Params: exactly one of path_prefix (folder) / paths (asset paths), optional types (shared Blueprint type
	 * vocabulary, case-insensitive) and out_path (FCortexSafeFileContract::ResolveWritePath). bRequireOutPath keeps
	 * compile_all's required report file; when false an absent out_path leaves OutPath empty for an inline result.
	 * A present but empty out_path is always INVALID_FIELD. On failure OutError carries the refusal and nothing has
	 * been touched.
	 */
	static bool ParseRequest(
		const TSharedPtr<FJsonObject>& Params, FCortexBPEnumerationRequest& OutRequest, FCortexCommandResult& OutError,
		bool bRequireOutPath = true);

	/** Enumerate the request through the Asset Registry, scanning the folder or the missing packages on demand. */
	static FCortexBPEnumeration Enumerate(const FCortexBPEnumerationRequest& Request);

	/** Echo path_prefix / paths / types of the request into a report document. */
	static void WriteRequestFields(const FCortexBPEnumerationRequest& Request, FJsonObject& Report);
};
