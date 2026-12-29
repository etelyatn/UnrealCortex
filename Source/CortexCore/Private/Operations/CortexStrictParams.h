#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace CortexStrictParams
{
	/** Reads an optional boolean param. A value of any other JSON type is refused, not coerced. */
	inline bool ReadStrictBool(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		const bool DefaultValue,
		bool& OutValue,
		FCortexCommandResult& OutError)
	{
		OutValue = DefaultValue;
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}
		const TSharedPtr<FJsonValue> Value = Params->TryGetField(Field);
		bool bParsed = false;
		if (!Value.IsValid() || Value->Type != EJson::Boolean || !Value->TryGetBool(bParsed))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("'%s' must be a boolean"), Field));
			return false;
		}
		OutValue = bParsed;
		return true;
	}
}
