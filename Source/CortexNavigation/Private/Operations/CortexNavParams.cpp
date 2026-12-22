#include "Operations/CortexNavParams.h"

#include "CortexCommandRouter.h"
#include "Dom/JsonValue.h"

namespace CortexNavParams
{
	namespace
	{
		bool ReadFiniteNumber(const TSharedPtr<FJsonValue>& Value, double& OutNumber)
		{
			double Number = 0.0;
			if (!Value.IsValid() || !Value->TryGetNumber(Number) || !FMath::IsFinite(Number))
			{
				return false;
			}
			// Only JSON numbers are accepted: TryGetNumber also converts numeric strings (and booleans), the type check refuses them.
			if (Value->Type != EJson::Number)
			{
				return false;
			}
			OutNumber = Number;
			return true;
		}

		bool ReadVector(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, FVector& OutVector)
		{
			const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
			if (!Params->TryGetArrayField(Field, Values) || Values == nullptr || Values->Num() != 3)
			{
				return false;
			}
			double X = 0.0;
			double Y = 0.0;
			double Z = 0.0;
			if (!ReadFiniteNumber((*Values)[0], X) || !ReadFiniteNumber((*Values)[1], Y) || !ReadFiniteNumber((*Values)[2], Z))
			{
				return false;
			}
			OutVector = FVector(X, Y, Z);
			return true;
		}
	}

	bool ParseRequiredVector(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		FVector& OutVector,
		FCortexCommandResult& OutError)
	{
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Missing required field '%s' ([x, y, z])"), Field));
			return false;
		}
		if (!ReadVector(Params, Field, OutVector))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidValue,
				FString::Printf(TEXT("'%s' must be an array of three finite numbers [x, y, z]"), Field));
			return false;
		}
		return true;
	}

	bool ParseOptionalExtent(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		TOptional<FVector>& OutExtent,
		FCortexCommandResult& OutError)
	{
		OutExtent.Reset();
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}
		FVector Extent = FVector::ZeroVector;
		if (!ReadVector(Params, Field, Extent)
			|| Extent.X <= 0.0 || Extent.Y <= 0.0 || Extent.Z <= 0.0
			|| Extent.X > MaxQueryDistance || Extent.Y > MaxQueryDistance || Extent.Z > MaxQueryDistance)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidValue,
				FString::Printf(TEXT("'%s' must be an array of three finite numbers in (0, %.0f] [x, y, z]"), Field, MaxQueryDistance));
			return false;
		}
		OutExtent = Extent;
		return true;
	}

	bool ParseRequiredNumber(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		bool bMustBePositive,
		double& OutValue,
		FCortexCommandResult& OutError,
		double MaxValue)
	{
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Missing required field '%s' (number)"), Field));
			return false;
		}
		double Number = 0.0;
		if (!ReadFiniteNumber(Params->TryGetField(Field), Number) || (bMustBePositive ? Number <= 0.0 : Number < 0.0) || Number > MaxValue)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidValue,
				FString::Printf(
					TEXT("'%s' must be a finite number %s%s"),
					Field,
					bMustBePositive ? TEXT("> 0") : TEXT(">= 0"),
					MaxValue < TNumericLimits<double>::Max() ? *FString::Printf(TEXT(" and <= %.0f"), MaxValue) : TEXT("")));
			return false;
		}
		OutValue = Number;
		return true;
	}

	bool ParseOptionalNonNegativeNumber(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		double DefaultValue,
		double& OutValue,
		FCortexCommandResult& OutError)
	{
		OutValue = DefaultValue;
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}
		return ParseRequiredNumber(Params, Field, false, OutValue, OutError);
	}

	bool ParseOptionalBool(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		bool bDefaultValue,
		bool& OutValue,
		FCortexCommandResult& OutError)
	{
		OutValue = bDefaultValue;
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}
		const TSharedPtr<FJsonValue> Value = Params->TryGetField(Field);
		if (!Value.IsValid() || Value->Type != EJson::Boolean)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidValue,
				FString::Printf(TEXT("'%s' must be a boolean"), Field));
			return false;
		}
		OutValue = Value->AsBool();
		return true;
	}

	bool ParseOptionalString(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		FString& OutValue,
		bool& bOutPresent,
		FCortexCommandResult& OutError)
	{
		OutValue.Reset();
		bOutPresent = false;
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}
		const TSharedPtr<FJsonValue> Value = Params->TryGetField(Field);
		if (!Value.IsValid() || Value->Type != EJson::String || Value->AsString().IsEmpty())
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidValue,
				FString::Printf(TEXT("'%s' must be a non-empty string"), Field));
			return false;
		}
		OutValue = Value->AsString();
		bOutPresent = true;
		return true;
	}

	double Round3(double Value)
	{
		return FMath::RoundToDouble(Value * 1000.0) / 1000.0;
	}

	TSharedRef<FJsonValue> VectorValue(const FVector& Vector)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Add(MakeShared<FJsonValueNumber>(Round3(Vector.X)));
		Values.Add(MakeShared<FJsonValueNumber>(Round3(Vector.Y)));
		Values.Add(MakeShared<FJsonValueNumber>(Round3(Vector.Z)));
		return MakeShared<FJsonValueArray>(MoveTemp(Values));
	}

	TSharedRef<FJsonObject> BoundsObject(const FBox& Box)
	{
		TSharedRef<FJsonObject> Bounds = MakeShared<FJsonObject>();
		Bounds->SetField(TEXT("min"), VectorValue(Box.Min));
		Bounds->SetField(TEXT("max"), VectorValue(Box.Max));
		return Bounds;
	}

	void SetVector(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, const FVector& Vector)
	{
		Object->SetField(Field, VectorValue(Vector));
	}
}
