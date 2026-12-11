#include "Operations/CortexDataCurveAssetOps.h"

#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexRichCurveJson.h"
#include "CortexTypes.h"
#include "Curves/CurveFloat.h"
#include "Curves/CurveLinearColor.h"
#include "Curves/CurveVector.h"
#include "Curves/RealCurve.h"
#include "Curves/RichCurve.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/PackageName.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"

namespace
{
	struct FCurveChannel
	{
		FString Name;
		FRichCurve* Curve = nullptr;
	};

	FCortexRichCurveData CurveToData(const FRichCurve& Curve)
	{
		FCortexRichCurveData Data;
		if (Curve.GetDefaultValue() != MAX_flt)
		{
			Data.bHasDefaultValue = true;
			Data.DefaultValue = Curve.GetDefaultValue();
		}
		Data.bHasPreInfinityExtrap = true;
		Data.PreInfinityExtrap = Curve.PreInfinityExtrap.GetValue();
		Data.bHasPostInfinityExtrap = true;
		Data.PostInfinityExtrap = Curve.PostInfinityExtrap.GetValue();

		const TArray<FRichCurveKey>& Keys = Curve.GetConstRefOfKeys();
		Data.Keys.Reserve(Keys.Num());
		for (const FRichCurveKey& Key : Keys)
		{
			FCortexRichCurveKey& Out = Data.Keys.AddDefaulted_GetRef();
			Out.Time = Key.Time;
			Out.Value = Key.Value;
			Out.ArriveTangent = Key.ArriveTangent;
			Out.LeaveTangent = Key.LeaveTangent;
			Out.ArriveTangentWeight = Key.ArriveTangentWeight;
			Out.LeaveTangentWeight = Key.LeaveTangentWeight;
			Out.InterpMode = static_cast<int32>(Key.InterpMode.GetValue());
			Out.TangentMode = static_cast<int32>(Key.TangentMode.GetValue());
			Out.TangentWeightMode = static_cast<int32>(Key.TangentWeightMode.GetValue());
		}
		return Data;
	}

	void ApplyCurveData(const FCortexRichCurveData& Data, FRichCurve& Curve)
	{
		TArray<FRichCurveKey> Keys;
		Keys.Reserve(Data.Keys.Num());
		for (const FCortexRichCurveKey& In : Data.Keys)
		{
			FRichCurveKey& Key = Keys.AddDefaulted_GetRef();
			Key.Time = static_cast<float>(In.Time);
			Key.Value = static_cast<float>(In.Value);
			Key.ArriveTangent = static_cast<float>(In.ArriveTangent);
			Key.LeaveTangent = static_cast<float>(In.LeaveTangent);
			Key.ArriveTangentWeight = static_cast<float>(In.ArriveTangentWeight);
			Key.LeaveTangentWeight = static_cast<float>(In.LeaveTangentWeight);
			Key.InterpMode = static_cast<ERichCurveInterpMode>(In.InterpMode);
			Key.TangentMode = static_cast<ERichCurveTangentMode>(In.TangentMode);
			Key.TangentWeightMode = static_cast<ERichCurveTangentWeightMode>(In.TangentWeightMode);
		}
		Curve.SetKeys(Keys);
		if (Data.bHasDefaultValue)
		{
			Curve.SetDefaultValue(static_cast<float>(Data.DefaultValue));
		}
		if (Data.bHasPreInfinityExtrap)
		{
			Curve.PreInfinityExtrap = static_cast<ERichCurveExtrapolation>(Data.PreInfinityExtrap);
		}
		if (Data.bHasPostInfinityExtrap)
		{
			Curve.PostInfinityExtrap = static_cast<ERichCurveExtrapolation>(Data.PostInfinityExtrap);
		}
	}

	void CollectChannels(UCurveBase* Asset, TArray<FCurveChannel>& OutChannels)
	{
		if (UCurveFloat* Float = Cast<UCurveFloat>(Asset))
		{
			OutChannels.Add({ TEXT("Float"), &Float->FloatCurve });
			return;
		}
		if (UCurveVector* Vector = Cast<UCurveVector>(Asset))
		{
			static const TCHAR* Names[] = { TEXT("X"), TEXT("Y"), TEXT("Z") };
			for (int32 Index = 0; Index < 3; ++Index)
			{
				OutChannels.Add({ Names[Index], &Vector->FloatCurves[Index] });
			}
			return;
		}
		if (UCurveLinearColor* Color = Cast<UCurveLinearColor>(Asset))
		{
			static const TCHAR* Names[] = { TEXT("R"), TEXT("G"), TEXT("B"), TEXT("A") };
			for (int32 Index = 0; Index < 4; ++Index)
			{
				OutChannels.Add({ Names[Index], &Color->FloatCurves[Index] });
			}
		}
	}

	FString CurveTypeName(const UCurveBase* Asset)
	{
		if (Cast<UCurveFloat>(Asset))
		{
			return TEXT("float");
		}
		if (Cast<UCurveVector>(Asset))
		{
			return TEXT("vector");
		}
		if (Cast<UCurveLinearColor>(Asset))
		{
			return TEXT("linear_color");
		}
		return TEXT("unknown");
	}

	FString JoinChannelNames(const TArray<FCurveChannel>& Channels)
	{
		TArray<FString> Names;
		Names.Reserve(Channels.Num());
		for (const FCurveChannel& Channel : Channels)
		{
			Names.Add(Channel.Name);
		}
		return FString::Join(Names, TEXT(", "));
	}

	/** Loads a supported curve asset; a wrong object name is refused without a LoadObject warning. */
	UCurveBase* LoadCurveAsset(const FString& AssetPath, FCortexCommandResult& OutError)
	{
		const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
		UPackage* Package = FindPackage(nullptr, *PackageName);
		if (Package == nullptr && FPackageName::DoesPackageExist(PackageName))
		{
			Package = LoadPackage(nullptr, *PackageName, LOAD_None);
		}
		if (Package == nullptr)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::AssetNotFound,
				FString::Printf(TEXT("Asset not found: %s"), *AssetPath));
			return nullptr;
		}

		UObject* FoundObject = nullptr;
		if (AssetPath.Contains(TEXT(".")))
		{
			const FString ObjectName = FPackageName::ObjectPathToObjectName(AssetPath);
			FoundObject = FindObject<UObject>(Package, *ObjectName);
		}
		else
		{
			for (TObjectIterator<UObject> It; It; ++It)
			{
				if (It->GetOutermost() != Package || !It->IsAsset())
				{
					continue;
				}
				if (Cast<UCurveBase>(*It))
				{
					FoundObject = *It;
					break;
				}
				if (FoundObject == nullptr)
				{
					FoundObject = *It;
				}
			}
		}

		if (FoundObject == nullptr)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::AssetNotFound,
				FString::Printf(TEXT("Asset not found: %s"), *AssetPath));
			return nullptr;
		}
		UCurveBase* Asset = Cast<UCurveBase>(FoundObject);
		if (Asset == nullptr)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidValue,
				FString::Printf(
					TEXT("Asset is not a supported curve asset (UCurveFloat, UCurveVector, UCurveLinearColor): %s"),
					*FoundObject->GetPathName()));
			return nullptr;
		}
		return Asset;
	}

	bool ReadNonNegativeInt(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, int32& OutValue, FCortexCommandResult& OutError)
	{
		OutValue = 0;
		if (!Params->HasField(Field))
		{
			return true;
		}
		double Value = 0.0;
		if (!Params->TryGetNumberField(Field, Value) || !FMath::IsFinite(Value) || Value < 0.0)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("%s must be a non-negative number"), Field));
			return false;
		}
		OutValue = static_cast<int32>(Value);
		return true;
	}
}

FCortexCommandResult FCortexDataCurveAssetOps::GetCurve(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: asset_path (string)"));
	}

	int32 MaxKeys = 0;
	FCortexCommandResult ParamError;
	if (!ReadNonNegativeInt(Params, TEXT("max_keys"), MaxKeys, ParamError))
	{
		return ParamError;
	}

	FString ChannelFilter;
	if (Params->HasField(TEXT("curve")) && !Params->TryGetStringField(TEXT("curve"), ChannelFilter))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("curve must be a string"));
	}

	FCortexCommandResult LoadError;
	UCurveBase* Asset = LoadCurveAsset(AssetPath, LoadError);
	if (Asset == nullptr)
	{
		return LoadError;
	}

	TArray<FCurveChannel> Channels;
	CollectChannels(Asset, Channels);
	if (!ChannelFilter.IsEmpty())
	{
		Channels.RemoveAll([&ChannelFilter](const FCurveChannel& Channel)
		{
			return !Channel.Name.Equals(ChannelFilter, ESearchCase::IgnoreCase);
		});
		if (Channels.Num() == 0)
		{
			TArray<FCurveChannel> AllChannels;
			CollectChannels(Asset, AllChannels);
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Unknown curve channel '%s'; valid channels: %s"),
					*ChannelFilter, *JoinChannelNames(AllChannels)));
		}
	}

	TArray<TSharedPtr<FJsonValue>> Curves;
	Curves.Reserve(Channels.Num());
	for (const FCurveChannel& Channel : Channels)
	{
		Curves.Add(MakeShared<FJsonValueObject>(
			CortexRichCurveJson::SerializeCurve(CurveToData(*Channel.Curve), Channel.Name, MaxKeys)));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Asset->GetPathName());
	Data->SetStringField(TEXT("curve_type"), CurveTypeName(Asset));
	Data->SetNumberField(TEXT("curve_count"), Curves.Num());
	Data->SetArrayField(TEXT("curves"), Curves);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexDataCurveAssetOps::SetCurveKeys(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: asset_path (string)"));
	}

	const TArray<TSharedPtr<FJsonValue>>* KeyValues = nullptr;
	if (!Params->TryGetArrayField(TEXT("keys"), KeyValues) || KeyValues == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: keys (array)"));
	}

	FCortexCommandResult LoadError;
	UCurveBase* Asset = LoadCurveAsset(AssetPath, LoadError);
	if (Asset == nullptr)
	{
		return LoadError;
	}

	const FString PackageName = Asset->GetOutermost()->GetName();
	FString WritableError;
	if (!FCortexEditorUtils::IsWritableMountedContentPath(PackageName, WritableError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, WritableError);
	}

	TArray<FCurveChannel> Channels;
	CollectChannels(Asset, Channels);
	FString ChannelName;
	if (Params->HasField(TEXT("curve")) && !Params->TryGetStringField(TEXT("curve"), ChannelName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("curve must be a string"));
	}
	if (ChannelName.IsEmpty())
	{
		if (Channels.Num() == 1)
		{
			ChannelName = Channels[0].Name;
		}
		else
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("curve is required for this asset; valid channels: %s"),
					*JoinChannelNames(Channels)));
		}
	}

	FCurveChannel* TargetChannel = Channels.FindByPredicate([&ChannelName](const FCurveChannel& Channel)
	{
		return Channel.Name.Equals(ChannelName, ESearchCase::IgnoreCase);
	});
	if (TargetChannel == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Unknown curve channel '%s'; valid channels: %s"),
				*ChannelName, *JoinChannelNames(Channels)));
	}

	FCortexRichCurveData Desired = CurveToData(*TargetChannel->Curve);
	FString ParseError;
	if (!CortexRichCurveJson::ParseKeys(
			*KeyValues, Desired.Keys, static_cast<int32>(RCIM_Cubic), /*bRequireSorted*/ true, ParseError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ParseError);
	}

	if (Params->HasField(TEXT("default_value")))
	{
		double Value = 0.0;
		if (!Params->TryGetNumberField(TEXT("default_value"), Value)
			|| !FMath::IsFinite(Value)
			|| !FMath::IsFinite(static_cast<float>(Value)))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("default_value must be a finite number"));
		}
		Desired.bHasDefaultValue = true;
		Desired.DefaultValue = Value;
	}

	FString Text;
	if (Params->HasField(TEXT("pre_infinity_extrap")))
	{
		if (!Params->TryGetStringField(TEXT("pre_infinity_extrap"), Text))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("pre_infinity_extrap must be a string"));
		}
		if (!CortexRichCurveJson::ParseExtrapolation(Text, Desired.PreInfinityExtrap, ParseError))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("pre_infinity_extrap: %s"), *ParseError));
		}
		Desired.bHasPreInfinityExtrap = true;
	}
	if (Params->HasField(TEXT("post_infinity_extrap")))
	{
		if (!Params->TryGetStringField(TEXT("post_infinity_extrap"), Text))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("post_infinity_extrap must be a string"));
		}
		if (!CortexRichCurveJson::ParseExtrapolation(Text, Desired.PostInfinityExtrap, ParseError))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("post_infinity_extrap: %s"), *ParseError));
		}
		Desired.bHasPostInfinityExtrap = true;
	}

	const FCortexRichCurveData Current = CurveToData(*TargetChannel->Curve);
	// Compare what would actually be stored (float precision), not the JSON doubles: a repeated
	// write of a non-float-exact decimal must be a no-op.
	FRichCurve NormalizedCurve;
	ApplyCurveData(Desired, NormalizedCurve);
	const bool bChanged = !CortexRichCurveJson::CurvesEqual(Current, CurveToData(NormalizedCurve));
	TArray<FString> DirtyPackages;
	if (bChanged)
	{
		FScopedTransaction Transaction(FText::FromString(
			FString::Printf(TEXT("Cortex: Set Curve Keys %s"), *Asset->GetName())));
		Asset->Modify();
		ApplyCurveData(Desired, *TargetChannel->Curve);
		Asset->GetOutermost()->MarkPackageDirty();
		DirtyPackages.Add(PackageName);
		FCortexEditorUtils::NotifyAssetModified(Asset);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Asset->GetPathName());
	Data->SetStringField(TEXT("curve"), TargetChannel->Name);
	Data->SetNumberField(TEXT("key_count"), Desired.Keys.Num());
	Data->SetBoolField(TEXT("changed"), bChanged);
	TArray<TSharedPtr<FJsonValue>> DirtyValues;
	for (const FString& Dirty : DirtyPackages)
	{
		DirtyValues.Add(MakeShared<FJsonValueString>(Dirty));
	}
	Data->SetArrayField(TEXT("dirty_packages"), DirtyValues);
	return FCortexCommandRouter::Success(Data);
}
