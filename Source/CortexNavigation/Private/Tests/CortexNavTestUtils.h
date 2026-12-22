#pragma once

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace CortexNavTest
{
	inline TSharedRef<FJsonValue> Vec(double X, double Y, double Z)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Add(MakeShared<FJsonValueNumber>(X));
		Values.Add(MakeShared<FJsonValueNumber>(Y));
		Values.Add(MakeShared<FJsonValueNumber>(Z));
		return MakeShared<FJsonValueArray>(MoveTemp(Values));
	}

	inline TSharedPtr<FJsonObject> Params()
	{
		return MakeShared<FJsonObject>();
	}

	inline FVector ReadVec(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (Object.IsValid() && Object->TryGetArrayField(Field, Values) && Values != nullptr && Values->Num() == 3)
		{
			return FVector((*Values)[0]->AsNumber(), (*Values)[1]->AsNumber(), (*Values)[2]->AsNumber());
		}
		return FVector(TNumericLimits<double>::Max());
	}

	inline bool BoolField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		bool bValue = false;
		return Object.IsValid() && Object->TryGetBoolField(Field, bValue) && bValue;
	}

	inline FString StringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		FString Value;
		if (Object.IsValid())
		{
			Object->TryGetStringField(Field, Value);
		}
		return Value;
	}

	inline double NumberField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, double Fallback = -1.0)
	{
		double Value = Fallback;
		if (Object.IsValid())
		{
			Object->TryGetNumberField(Field, Value);
		}
		return Value;
	}
}

#endif // WITH_DEV_AUTOMATION_TESTS
