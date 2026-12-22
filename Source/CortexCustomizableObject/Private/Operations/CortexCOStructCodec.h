#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonValue.h"
#include "StructUtils/InstancedStruct.h"

namespace CortexCO
{
	/** An external-type (InstancedStruct) parameter value as a JSON object of its struct fields. */
	bool InstancedStructToJson(const FInstancedStruct& Value, TSharedPtr<FJsonValue>& OutJson);

	/**
	 * Parse a JSON object over a copy of Seed: fields the JSON omits keep the seed's values. Non-objects, unknown keys
	 * and values that do not convert fail with OutReason. The struct type is always the seed's.
	 */
	bool ParseInstancedStructJson(
		const FInstancedStruct& Seed,
		const TSharedPtr<FJsonValue>& Json,
		FInstancedStruct& OutValue,
		FString& OutReason);

	bool InstancedStructEquals(const FInstancedStruct& A, const FInstancedStruct& B);
}
