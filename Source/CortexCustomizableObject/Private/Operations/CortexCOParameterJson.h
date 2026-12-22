#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonValue.h"
#include "MuCO/CustomizableObjectParameterTypeDefinitions.h"

namespace CortexCO
{
	/** {location:[x,y,z], rotation:[pitch,yaw,roll], scale:[x,y,z]}: the shape get_instance reads. All three are required. */
	bool TryParseTransformJson(const TSharedPtr<FJsonValue>& JsonValue, FTransform& OutTransform);

	/**
	 * {position, direction, up, scale: [x,y,z], angle: number, type?: string}. The engine keeps the compiled projection
	 * type, so a `type` that differs from StoredType is reported through bOutTypeMismatch (the parse itself succeeds).
	 */
	bool TryParseProjectorJson(
		const TSharedPtr<FJsonValue>& JsonValue,
		ECustomizableObjectProjectorType StoredType,
		FCustomizableObjectProjector& OutProjector,
		bool& bOutTypeMismatch);
}
