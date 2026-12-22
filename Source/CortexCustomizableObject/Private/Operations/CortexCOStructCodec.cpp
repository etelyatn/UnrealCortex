#include "Operations/CortexCOStructCodec.h"

#include "CortexEngineCompat.h"
#include "Dom/JsonObject.h"
#include "JsonObjectConverter.h"
#include "UObject/Class.h"

namespace CortexCO
{
	namespace
	{
		/** Does `Actual` carry every value `Supplied` asked for? Objects are compared on the supplied keys only, numbers within float precision. */
		bool IsSuppliedValueApplied(const TSharedPtr<FJsonValue>& Supplied, const TSharedPtr<FJsonValue>& Actual)
		{
			if (!Supplied.IsValid() || !Actual.IsValid() || Supplied->Type != Actual->Type)
			{
				return false;
			}
			switch (Supplied->Type)
			{
			case EJson::Number:
			{
				const double A = Supplied->AsNumber();
				const double B = Actual->AsNumber();
				// Float precision at most: a stored value differing by more than one single-precision rounding
				// (a rounded or truncated integer field) was not applied.
				const double Tolerance = static_cast<double>(FLT_EPSILON) * FMath::Max(1.0, FMath::Abs(A));
				return FMath::IsNearlyEqual(A, B, Tolerance);
			}
			case EJson::Object:
			{
				const TSharedPtr<FJsonObject> SuppliedObject = Supplied->AsObject();
				const TSharedPtr<FJsonObject> ActualObject = Actual->AsObject();
				for (const auto& Pair : SuppliedObject->Values)
				{
					if (!IsSuppliedValueApplied(Pair.Value, ActualObject->TryGetField(CortexEngineCompat::JsonKeyToString(Pair.Key))))
					{
						return false;
					}
				}
				return true;
			}
			case EJson::Array:
			{
				const TArray<TSharedPtr<FJsonValue>>& SuppliedArray = Supplied->AsArray();
				const TArray<TSharedPtr<FJsonValue>>& ActualArray = Actual->AsArray();
				if (SuppliedArray.Num() != ActualArray.Num())
				{
					return false;
				}
				for (int32 Index = 0; Index < SuppliedArray.Num(); ++Index)
				{
					if (!IsSuppliedValueApplied(SuppliedArray[Index], ActualArray[Index]))
					{
						return false;
					}
				}
				return true;
			}
			default:
				return FJsonValue::CompareEqual(*Supplied, *Actual);
			}
		}
	}

	bool InstancedStructToJson(const FInstancedStruct& Value, TSharedPtr<FJsonValue>& OutJson)
	{
		OutJson.Reset();
		const UScriptStruct* Struct = Value.GetScriptStruct();
		if (Struct == nullptr)
		{
			return false;
		}
		TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
		if (!FJsonObjectConverter::UStructToJsonObject(Struct, Value.GetMemory(), Object, 0, 0))
		{
			return false;
		}
		OutJson = MakeShared<FJsonValueObject>(Object);
		return true;
	}

	bool ParseInstancedStructJson(
		const FInstancedStruct& Seed,
		const TSharedPtr<FJsonValue>& Json,
		FInstancedStruct& OutValue,
		FString& OutReason)
	{
		const UScriptStruct* Struct = Seed.GetScriptStruct();
		if (Struct == nullptr)
		{
			OutReason = TEXT("The parameter has no external struct type");
			return false;
		}
		const TSharedPtr<FJsonObject>* Object = nullptr;
		if (!Json.IsValid() || Json->Type != EJson::Object || !Json->TryGetObject(Object) || Object == nullptr || !Object->IsValid())
		{
			OutReason = FString::Printf(TEXT("Value must be a JSON object of %s fields"), *Struct->GetName());
			return false;
		}

		// The converter ignores keys it does not know; refuse them so a typo is not silently dropped.
		TSharedPtr<FJsonValue> SeedJson;
		const TSharedPtr<FJsonObject>* SeedObject = nullptr;
		if (!InstancedStructToJson(Seed, SeedJson) || !SeedJson->TryGetObject(SeedObject) || SeedObject == nullptr)
		{
			OutReason = FString::Printf(TEXT("%s cannot be represented as JSON"), *Struct->GetName());
			return false;
		}
		for (const auto& Pair : (*Object)->Values)
		{
			const FString Key = CortexEngineCompat::JsonKeyToString(Pair.Key);
			if (!(*SeedObject)->HasField(Key))
			{
				OutReason = FString::Printf(TEXT("%s has no field '%s'"), *Struct->GetName(), *Key);
				return false;
			}
		}

		// The converter is lenient (a number given an object imports as 0 and only logs), so the staged struct is
		// converted back and every supplied value must have been applied before it is accepted.
		FInstancedStruct Staged = Seed;
		TSharedPtr<FJsonValue> StagedJson;
		bool bApplied = FJsonObjectConverter::JsonObjectToUStruct(Object->ToSharedRef(), Struct, Staged.GetMutableMemory(), 0, 0)
			&& InstancedStructToJson(Staged, StagedJson);
		if (bApplied)
		{
			for (const auto& Pair : (*Object)->Values)
			{
				const FString Key = CortexEngineCompat::JsonKeyToString(Pair.Key);
				if (!IsSuppliedValueApplied(Pair.Value, StagedJson->AsObject()->TryGetField(Key)))
				{
					OutReason = FString::Printf(TEXT("Field '%s' of %s has a value of the wrong type or out of range"), *Key, *Struct->GetName());
					return false;
				}
			}
		}
		if (!bApplied)
		{
			OutReason = FString::Printf(TEXT("A field of %s has a value of the wrong type"), *Struct->GetName());
			return false;
		}
		OutValue = MoveTemp(Staged);
		return true;
	}

	bool InstancedStructEquals(const FInstancedStruct& A, const FInstancedStruct& B)
	{
		const UScriptStruct* Struct = A.GetScriptStruct();
		return Struct != nullptr && Struct == B.GetScriptStruct()
			&& Struct->CompareScriptStruct(A.GetMemory(), B.GetMemory(), PPF_None);
	}
}
