#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

/** Parameter parsing and JSON writers shared by the nav commands. Field refusals use INVALID_FIELD / INVALID_VALUE. */
namespace CortexNavParams
{
	/** Maximum number of path points returned by find_path; path_length/point_count always describe the full path. */
	constexpr int32 MaxPathPoints = 512;
	/** Maximum number of nav bounds volumes listed by get_info. */
	constexpr int32 MaxBoundsVolumes = 100;
	/**
	 * Upper bound (cm) for every extent component and for random_point radius. The engine scans every tile coordinate in
	 * the query box, so an unbounded box would hold the game thread for minutes.
	 */
	constexpr double MaxQueryDistance = 100000.0;

	/** Required [x, y, z] array of finite numbers. */
	bool ParseRequiredVector(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		FVector& OutVector,
		FCortexCommandResult& OutError);

	/** Optional [x, y, z] extent; every component must be finite, > 0 (a zero extent would silently become the engine default) and <= MaxQueryDistance. */
	bool ParseOptionalExtent(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		TOptional<FVector>& OutExtent,
		FCortexCommandResult& OutError);

	/** Required finite number. bMustBePositive: > 0, otherwise >= 0. Values above MaxValue are refused. */
	bool ParseRequiredNumber(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		bool bMustBePositive,
		double& OutValue,
		FCortexCommandResult& OutError,
		double MaxValue = TNumericLimits<double>::Max());

	/** Optional finite number >= 0 with a default. */
	bool ParseOptionalNonNegativeNumber(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		double DefaultValue,
		double& OutValue,
		FCortexCommandResult& OutError);

	/** Optional strict boolean with a default; a present non-boolean is refused. */
	bool ParseOptionalBool(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		bool bDefaultValue,
		bool& OutValue,
		FCortexCommandResult& OutError);

	/** Optional non-empty string. OutPresent reports whether the field was supplied. */
	bool ParseOptionalString(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		FString& OutValue,
		bool& bOutPresent,
		FCortexCommandResult& OutError);

	/** Round to 0.001 so replies stay small and stable. */
	double Round3(double Value);

	TSharedRef<FJsonValue> VectorValue(const FVector& Vector);
	TSharedRef<FJsonObject> BoundsObject(const FBox& Box);
	void SetVector(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, const FVector& Vector);
}
