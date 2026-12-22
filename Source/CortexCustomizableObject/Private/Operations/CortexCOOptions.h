#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

struct FBakingConfiguration;
struct FCompilationOptions;

namespace CortexCO
{
	/** Parsed `options` of compile; unset members leave the object's own compilation options untouched. */
	struct FCompileOverrides
	{
		TOptional<int32> OptimizationLevel;
		TOptional<uint8> TextureCompression;
		TOptional<int64> EmbeddedDataBytesLimit;
		TOptional<int32> MinDiskMips;
		TOptional<bool> GatherReferences;

		bool IsEmpty() const
		{
			return !OptimizationLevel && !TextureCompression && !EmbeddedDataBytesLimit && !MinDiskMips && !GatherReferences;
		}
	};

	/** Parse compile `options`. INVALID_FIELD for a non-object or unknown key, INVALID_VALUE for a bad value. */
	bool ParseCompileOptions(const TSharedPtr<FJsonObject>& Params, FCompileOverrides& OutOverrides, FCortexCommandResult& OutError);

	void ApplyCompileOverrides(FCompilationOptions& InOutOptions, const FCompileOverrides& Overrides);

	/** The options a compile request actually carries. */
	TSharedPtr<FJsonObject> CompileOptionsToJson(const FCompilationOptions& Options);

	/** Parse bake `options` over `InOutConfig` (prefixes are validated: non-empty, [A-Za-z0-9_]+, bounded). */
	bool ParseBakeOptions(const TSharedPtr<FJsonObject>& Params, FBakingConfiguration& InOutConfig, FCortexCommandResult& OutError);

	/** The output options a bake actually uses. */
	TSharedPtr<FJsonObject> BakeOptionsToJson(const FBakingConfiguration& Config);

	bool CompileOptionsJsonEqual(const TSharedPtr<FJsonObject>& A, const TSharedPtr<FJsonObject>& B);
}
