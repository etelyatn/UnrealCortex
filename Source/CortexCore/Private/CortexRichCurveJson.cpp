#include "CortexRichCurveJson.h"

#include "Curves/RealCurve.h"
#include "Curves/RichCurve.h"

namespace
{
    template <typename TEnum>
    UEnum* EnumFor()
    {
        return StaticEnum<TEnum>();
    }

    template <typename TEnum>
    FString NameOf(const int32 Value)
    {
        return EnumFor<TEnum>()->GetNameStringByValue(Value);
    }

    template <typename TEnum>
    bool ParseEnumValue(const FString& Text, const TCHAR* Field, int32& OutValue, FString& OutError)
    {
        UEnum* Enum = EnumFor<TEnum>();
        int64 Value = Enum->GetValueByNameString(Text);
        if (Value == INDEX_NONE)
        {
            for (int32 Index = 0; Index < Enum->NumEnums(); ++Index)
            {
                const FString EntryName = Enum->GetNameStringByIndex(Index);
                const FString DisplayName = Enum->GetDisplayNameTextByIndex(Index).ToString();
                if (EntryName.Equals(Text, ESearchCase::IgnoreCase)
                    || (!DisplayName.IsEmpty() && DisplayName.Equals(Text, ESearchCase::IgnoreCase)))
                {
                    Value = Enum->GetValueByIndex(Index);
                    break;
                }
            }
        }
        if (Value == INDEX_NONE)
        {
            OutError = FString::Printf(TEXT("%s '%s' is not a valid value"), Field, *Text);
            return false;
        }
        OutValue = static_cast<int32>(Value);
        return true;
    }

    bool ReadNumber(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, const FString& Prefix, double& OutValue, FString& OutError)
    {
        if (!Object->HasField(Field))
        {
            return true;
        }
        if (!Object->TryGetNumberField(Field, OutValue) || !FMath::IsFinite(OutValue))
        {
            OutError = FString::Printf(TEXT("%s.%s must be a finite number"), *Prefix, Field);
            return false;
        }
        return true;
    }

}

namespace CortexRichCurveJson
{
    FString InterpModeName(const int32 Mode)
    {
        return NameOf<ERichCurveInterpMode>(Mode);
    }

    FString TangentModeName(const int32 Mode)
    {
        return NameOf<ERichCurveTangentMode>(Mode);
    }

    FString TangentWeightModeName(const int32 Mode)
    {
        return NameOf<ERichCurveTangentWeightMode>(Mode);
    }

    FString ExtrapolationName(const int32 Mode)
    {
        return NameOf<ERichCurveExtrapolation>(Mode);
    }

    bool ParseInterpMode(const FString& Text, int32& OutMode, FString& OutError)
    {
        return ParseEnumValue<ERichCurveInterpMode>(Text, TEXT("interp_mode"), OutMode, OutError);
    }

    bool ParseTangentMode(const FString& Text, int32& OutMode, FString& OutError)
    {
        return ParseEnumValue<ERichCurveTangentMode>(Text, TEXT("tangent_mode"), OutMode, OutError);
    }

    bool ParseTangentWeightMode(const FString& Text, int32& OutMode, FString& OutError)
    {
        return ParseEnumValue<ERichCurveTangentWeightMode>(Text, TEXT("tangent_weight_mode"), OutMode, OutError);
    }

    bool ParseExtrapolation(const FString& Text, int32& OutMode, FString& OutError)
    {
        return ParseEnumValue<ERichCurveExtrapolation>(Text, TEXT("extrapolation"), OutMode, OutError);
    }

    TArray<TSharedPtr<FJsonValue>> SerializeKeys(const TArray<FCortexRichCurveKey>& Keys, const int32 MaxKeys)
    {
        const int32 Count = MaxKeys > 0 ? FMath::Min(MaxKeys, Keys.Num()) : Keys.Num();
        TArray<TSharedPtr<FJsonValue>> Values;
        Values.Reserve(Count);
        for (int32 Index = 0; Index < Count; ++Index)
        {
            const FCortexRichCurveKey& Key = Keys[Index];
            TSharedPtr<FJsonObject> KeyObject = MakeShared<FJsonObject>();
            KeyObject->SetNumberField(TEXT("time"), Key.Time);
            KeyObject->SetNumberField(TEXT("value"), Key.Value);
            KeyObject->SetStringField(TEXT("interp_mode"), InterpModeName(Key.InterpMode));
            KeyObject->SetStringField(TEXT("tangent_mode"), TangentModeName(Key.TangentMode));
            KeyObject->SetStringField(TEXT("tangent_weight_mode"), TangentWeightModeName(Key.TangentWeightMode));
            KeyObject->SetNumberField(TEXT("arrive_tangent"), Key.ArriveTangent);
            KeyObject->SetNumberField(TEXT("leave_tangent"), Key.LeaveTangent);
            KeyObject->SetNumberField(TEXT("arrive_tangent_weight"), Key.ArriveTangentWeight);
            KeyObject->SetNumberField(TEXT("leave_tangent_weight"), Key.LeaveTangentWeight);
            Values.Add(MakeShared<FJsonValueObject>(KeyObject));
        }
        return Values;
    }

    TSharedPtr<FJsonObject> SerializeCurve(const FCortexRichCurveData& Curve, const FString& ChannelName, const int32 MaxKeys)
    {
        TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
        Object->SetStringField(TEXT("name"), ChannelName);
        if (Curve.bHasDefaultValue)
        {
            Object->SetNumberField(TEXT("default_value"), Curve.DefaultValue);
        }
        if (Curve.bHasPreInfinityExtrap)
        {
            Object->SetStringField(TEXT("pre_infinity_extrap"), ExtrapolationName(Curve.PreInfinityExtrap));
        }
        if (Curve.bHasPostInfinityExtrap)
        {
            Object->SetStringField(TEXT("post_infinity_extrap"), ExtrapolationName(Curve.PostInfinityExtrap));
        }

        const int32 Returned = MaxKeys > 0 ? FMath::Min(MaxKeys, Curve.Keys.Num()) : Curve.Keys.Num();
        Object->SetNumberField(TEXT("key_count"), Curve.Keys.Num());
        Object->SetNumberField(TEXT("returned_keys"), Returned);
        Object->SetBoolField(TEXT("keys_truncated"), Returned < Curve.Keys.Num());
        Object->SetArrayField(TEXT("keys"), SerializeKeys(Curve.Keys, MaxKeys));
        return Object;
    }

    bool ParseKeys(
        const TArray<TSharedPtr<FJsonValue>>& Values,
        TArray<FCortexRichCurveKey>& OutKeys,
        const int32 DefaultInterpMode,
        const bool bRequireSorted,
        FString& OutError)
    {
        OutKeys.Reset();
        OutKeys.Reserve(Values.Num());

        TSet<double> SeenTimes;
        TSet<float> SeenFloatTimes;
        double PreviousTime = 0.0;
        for (int32 Index = 0; Index < Values.Num(); ++Index)
        {
            const FString Prefix = FString::Printf(TEXT("keys[%d]"), Index);
            const TSharedPtr<FJsonObject> KeyObject = Values[Index].IsValid() ? Values[Index]->AsObject() : nullptr;
            if (!KeyObject.IsValid())
            {
                OutError = FString::Printf(TEXT("%s must be an object"), *Prefix);
                return false;
            }

            FCortexRichCurveKey Key;
            if (!KeyObject->TryGetNumberField(TEXT("time"), Key.Time) || !FMath::IsFinite(Key.Time))
            {
                OutError = FString::Printf(TEXT("%s.time must be a finite number"), *Prefix);
                return false;
            }
            if (!KeyObject->TryGetNumberField(TEXT("value"), Key.Value) || !FMath::IsFinite(Key.Value))
            {
                OutError = FString::Printf(TEXT("%s.value must be a finite number"), *Prefix);
                return false;
            }
            if (!FMath::IsFinite(static_cast<float>(Key.Time)) || !FMath::IsFinite(static_cast<float>(Key.Value)))
            {
                OutError = FString::Printf(TEXT("%s must remain finite after float conversion"), *Prefix);
                return false;
            }

            if (SeenTimes.Contains(Key.Time) || SeenFloatTimes.Contains(static_cast<float>(Key.Time)))
            {
                OutError = FString::Printf(TEXT("%s.time duplicates an earlier key time"), *Prefix);
                return false;
            }
            if (bRequireSorted && Index > 0 && Key.Time <= PreviousTime)
            {
                OutError = FString::Printf(TEXT("%s.time must be strictly greater than keys[%d].time"), *Prefix, Index - 1);
                return false;
            }
            SeenTimes.Add(Key.Time);
            SeenFloatTimes.Add(static_cast<float>(Key.Time));
            PreviousTime = Key.Time;

            Key.InterpMode = DefaultInterpMode;
            Key.TangentMode = RCTM_Auto;
            Key.TangentWeightMode = RCTWM_WeightedNone;

            auto ReadMode = [&](const TCHAR* Field, bool& bOutPresent, FString& OutText) -> bool
            {
                bOutPresent = KeyObject->HasField(Field);
                if (bOutPresent && !KeyObject->TryGetStringField(Field, OutText))
                {
                    OutError = FString::Printf(TEXT("%s.%s must be a string"), *Prefix, Field);
                    return false;
                }
                return true;
            };

            FString Text;
            bool bPresent = false;
            if (!ReadMode(TEXT("interp_mode"), bPresent, Text))
            {
                return false;
            }
            if (bPresent && !ParseInterpMode(Text, Key.InterpMode, OutError))
            {
                OutError = FString::Printf(TEXT("%s: %s"), *Prefix, *OutError);
                return false;
            }
            if (!ReadMode(TEXT("tangent_mode"), bPresent, Text))
            {
                return false;
            }
            if (bPresent && !ParseTangentMode(Text, Key.TangentMode, OutError))
            {
                OutError = FString::Printf(TEXT("%s: %s"), *Prefix, *OutError);
                return false;
            }
            if (!ReadMode(TEXT("tangent_weight_mode"), bPresent, Text))
            {
                return false;
            }
            if (bPresent && !ParseTangentWeightMode(Text, Key.TangentWeightMode, OutError))
            {
                OutError = FString::Printf(TEXT("%s: %s"), *Prefix, *OutError);
                return false;
            }

            if (!ReadNumber(KeyObject, TEXT("arrive_tangent"), Prefix, Key.ArriveTangent, OutError)
                || !ReadNumber(KeyObject, TEXT("leave_tangent"), Prefix, Key.LeaveTangent, OutError)
                || !ReadNumber(KeyObject, TEXT("arrive_tangent_weight"), Prefix, Key.ArriveTangentWeight, OutError)
                || !ReadNumber(KeyObject, TEXT("leave_tangent_weight"), Prefix, Key.LeaveTangentWeight, OutError))
            {
                return false;
            }
            if (!FMath::IsFinite(static_cast<float>(Key.ArriveTangent))
                || !FMath::IsFinite(static_cast<float>(Key.LeaveTangent))
                || !FMath::IsFinite(static_cast<float>(Key.ArriveTangentWeight))
                || !FMath::IsFinite(static_cast<float>(Key.LeaveTangentWeight)))
            {
                OutError = FString::Printf(TEXT("%s tangents or weights must remain finite after float conversion"), *Prefix);
                return false;
            }

            OutKeys.Add(Key);
        }
        return true;
    }

    bool ParseCurve(const TSharedPtr<FJsonObject>& Object, FCortexRichCurveData& OutCurve, FString& OutError)
    {
        OutCurve = FCortexRichCurveData();
        if (!Object.IsValid())
        {
            OutError = TEXT("curve must be an object");
            return false;
        }

        if (Object->HasField(TEXT("default_value")))
        {
            if (!Object->TryGetNumberField(TEXT("default_value"), OutCurve.DefaultValue)
                || !FMath::IsFinite(OutCurve.DefaultValue)
                || !FMath::IsFinite(static_cast<float>(OutCurve.DefaultValue)))
            {
                OutError = TEXT("default_value must be a finite number");
                return false;
            }
            OutCurve.bHasDefaultValue = true;
        }

        FString Text;
        if (Object->HasField(TEXT("pre_infinity_extrap")))
        {
            if (!Object->TryGetStringField(TEXT("pre_infinity_extrap"), Text))
            {
                OutError = TEXT("pre_infinity_extrap must be a string");
                return false;
            }
            if (!ParseExtrapolation(Text, OutCurve.PreInfinityExtrap, OutError))
            {
                OutError = FString::Printf(TEXT("pre_infinity_extrap: %s"), *OutError);
                return false;
            }
            OutCurve.bHasPreInfinityExtrap = true;
        }
        if (Object->HasField(TEXT("post_infinity_extrap")))
        {
            if (!Object->TryGetStringField(TEXT("post_infinity_extrap"), Text))
            {
                OutError = TEXT("post_infinity_extrap must be a string");
                return false;
            }
            if (!ParseExtrapolation(Text, OutCurve.PostInfinityExtrap, OutError))
            {
                OutError = FString::Printf(TEXT("post_infinity_extrap: %s"), *OutError);
                return false;
            }
            OutCurve.bHasPostInfinityExtrap = true;
        }

        const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
        if (!Object->TryGetArrayField(TEXT("keys"), Values) || Values == nullptr)
        {
            OutError = TEXT("keys must be an array");
            return false;
        }
        return ParseKeys(*Values, OutCurve.Keys, RCIM_Cubic, false, OutError);
    }

    bool CurvesEqual(const FCortexRichCurveData& A, const FCortexRichCurveData& B)
    {
        if (A.bHasDefaultValue != B.bHasDefaultValue
            || (A.bHasDefaultValue && A.DefaultValue != B.DefaultValue)
            || A.bHasPreInfinityExtrap != B.bHasPreInfinityExtrap
            || (A.bHasPreInfinityExtrap && A.PreInfinityExtrap != B.PreInfinityExtrap)
            || A.bHasPostInfinityExtrap != B.bHasPostInfinityExtrap
            || (A.bHasPostInfinityExtrap && A.PostInfinityExtrap != B.PostInfinityExtrap)
            || A.Keys.Num() != B.Keys.Num())
        {
            return false;
        }
        for (int32 Index = 0; Index < A.Keys.Num(); ++Index)
        {
            const FCortexRichCurveKey& KA = A.Keys[Index];
            const FCortexRichCurveKey& KB = B.Keys[Index];
            if (KA.Time != KB.Time
                || KA.Value != KB.Value
                || KA.ArriveTangent != KB.ArriveTangent
                || KA.LeaveTangent != KB.LeaveTangent
                || KA.ArriveTangentWeight != KB.ArriveTangentWeight
                || KA.LeaveTangentWeight != KB.LeaveTangentWeight
                || KA.InterpMode != KB.InterpMode
                || KA.TangentMode != KB.TangentMode
                || KA.TangentWeightMode != KB.TangentWeightMode)
            {
                return false;
            }
        }
        return true;
    }
}
