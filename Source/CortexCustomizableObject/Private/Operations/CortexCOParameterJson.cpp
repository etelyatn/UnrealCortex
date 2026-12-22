#include "Operations/CortexCOParameterJson.h"

#include "CortexEngineCompat.h"
#include "Dom/JsonObject.h"
#include "UObject/Class.h"

namespace CortexCO
{
	namespace
	{
		bool TryReadVector3(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, FVector& OutVector)
		{
			const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
			if (!Obj.IsValid() || !Obj->TryGetArrayField(Field, Values) || Values == nullptr || Values->Num() != 3)
			{
				return false;
			}
			double Components[3] = {};
			for (int32 Index = 0; Index < 3; ++Index)
			{
				const TSharedPtr<FJsonValue>& Value = (*Values)[Index];
				if (!Value.IsValid() || Value->Type != EJson::Number || !Value->TryGetNumber(Components[Index])
					|| !FMath::IsFinite(Components[Index]))
				{
					return false;
				}
			}
			OutVector = FVector(Components[0], Components[1], Components[2]);
			return true;
		}

		/** Does the object carry only the listed keys? A misspelt key must not be silently ignored. */
		bool HasOnlyKeys(const TSharedPtr<FJsonObject>& Obj, std::initializer_list<const TCHAR*> Allowed)
		{
			for (const auto& Pair : Obj->Values)
			{
				const FString Key = CortexEngineCompat::JsonKeyToString(Pair.Key);
				bool bKnown = false;
				for (const TCHAR* Name : Allowed)
				{
					bKnown = bKnown || Key == Name;
				}
				if (!bKnown)
				{
					return false;
				}
			}
			return true;
		}

		bool TryReadFiniteNumber(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, double& OutNumber)
		{
			const TSharedPtr<FJsonValue> Value = Obj.IsValid() ? Obj->TryGetField(Field) : nullptr;
			return Value.IsValid() && Value->Type == EJson::Number && Value->TryGetNumber(OutNumber) && FMath::IsFinite(OutNumber);
		}
	}

	bool TryParseTransformJson(const TSharedPtr<FJsonValue>& JsonValue, FTransform& OutTransform)
	{
		const TSharedPtr<FJsonObject>* Obj = nullptr;
		FVector Location;
		FVector Rotation;
		FVector Scale;
		if (!JsonValue.IsValid() || JsonValue->Type != EJson::Object || !JsonValue->TryGetObject(Obj) || Obj == nullptr
			|| !HasOnlyKeys(*Obj, { TEXT("location"), TEXT("rotation"), TEXT("scale") })
			|| !TryReadVector3(*Obj, TEXT("location"), Location)
			|| !TryReadVector3(*Obj, TEXT("rotation"), Rotation)
			|| !TryReadVector3(*Obj, TEXT("scale"), Scale))
		{
			return false;
		}
		OutTransform = FTransform(FRotator(Rotation.X, Rotation.Y, Rotation.Z), Location, Scale);
		return true;
	}

	bool TryParseProjectorJson(
		const TSharedPtr<FJsonValue>& JsonValue,
		ECustomizableObjectProjectorType StoredType,
		FCustomizableObjectProjector& OutProjector,
		bool& bOutTypeMismatch)
	{
		bOutTypeMismatch = false;
		const TSharedPtr<FJsonObject>* Obj = nullptr;
		FVector Position;
		FVector Direction;
		FVector Up;
		FVector Scale;
		double Angle = 0.0;
		if (!JsonValue.IsValid() || JsonValue->Type != EJson::Object || !JsonValue->TryGetObject(Obj) || Obj == nullptr
			|| !HasOnlyKeys(*Obj, { TEXT("position"), TEXT("direction"), TEXT("up"), TEXT("scale"), TEXT("angle"), TEXT("type") })
			|| !TryReadVector3(*Obj, TEXT("position"), Position)
			|| !TryReadVector3(*Obj, TEXT("direction"), Direction)
			|| !TryReadVector3(*Obj, TEXT("up"), Up)
			|| !TryReadVector3(*Obj, TEXT("scale"), Scale)
			|| !TryReadFiniteNumber(*Obj, TEXT("angle"), Angle))
		{
			return false;
		}
		ECustomizableObjectProjectorType Type = StoredType;
		if ((*Obj)->HasField(TEXT("type")))
		{
			FString TypeName;
			const UEnum* TypeEnum = StaticEnum<ECustomizableObjectProjectorType>();
			if (!(*Obj)->TryGetStringField(TEXT("type"), TypeName) || TypeEnum == nullptr)
			{
				return false;
			}
			const int64 Value = TypeEnum->GetValueByNameString(TypeName);
			if (Value == INDEX_NONE)
			{
				return false;
			}
			Type = static_cast<ECustomizableObjectProjectorType>(Value);
			bOutTypeMismatch = Type != StoredType;
		}
		OutProjector.Position = FVector3f(Position);
		OutProjector.Direction = FVector3f(Direction);
		OutProjector.Up = FVector3f(Up);
		OutProjector.Scale = FVector3f(Scale);
		OutProjector.Angle = static_cast<float>(Angle);
		OutProjector.ProjectionType = Type;

		// The projector stores single precision: a value finite as a double can still overflow here.
		const FVector3f* Vectors[] = { &OutProjector.Position, &OutProjector.Direction, &OutProjector.Up, &OutProjector.Scale };
		for (const FVector3f* Vector : Vectors)
		{
			if (!FMath::IsFinite(Vector->X) || !FMath::IsFinite(Vector->Y) || !FMath::IsFinite(Vector->Z))
			{
				return false;
			}
		}
		return FMath::IsFinite(OutProjector.Angle);
	}
}
