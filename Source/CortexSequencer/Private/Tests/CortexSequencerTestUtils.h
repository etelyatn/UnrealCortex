#pragma once

#include "CoreMinimal.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "CortexSequencerCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace CortexSequencerTest
{
inline FString MakeSuffix()
{
	return FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(12);
}

inline FString MakeAssetPath(const TCHAR* Prefix)
{
	return FString::Printf(TEXT("/Game/Temp/CortexSequencer_%s/%s"), *MakeSuffix(), Prefix);
}

inline TSharedPtr<FJsonObject> Params()
{
	return MakeShared<FJsonObject>();
}

inline TSharedPtr<FJsonObject> ParamsWithPath(const FString& AssetPath)
{
	TSharedPtr<FJsonObject> Result = Params();
	Result->SetStringField(TEXT("asset_path"), AssetPath);
	return Result;
}

inline TSharedPtr<FJsonObject> WithFingerprint(
	const TSharedPtr<FJsonObject>& InParams,
	const TSharedPtr<FJsonObject>& Fingerprint)
{
	InParams->SetObjectField(TEXT("expected_fingerprint"), Fingerprint);
	return InParams;
}

inline FCortexCommandResult Run(
	FCortexSequencerCommandHandler& Handler,
	const TCHAR* Command,
	const TSharedPtr<FJsonObject>& InParams)
{
	return Handler.Execute(Command, InParams, nullptr);
}

inline TSharedPtr<FJsonObject> DataOf(const FCortexCommandResult& Result)
{
	return Result.Data;
}

inline TSharedPtr<FJsonObject> ReadModel(
	FCortexSequencerCommandHandler& Handler,
	const FString& AssetPath)
{
	FCortexCommandResult Result = Run(Handler, TEXT("get"), ParamsWithPath(AssetPath));
	return Result.bSuccess ? Result.Data : nullptr;
}

inline TSharedPtr<FJsonObject> FingerprintOf(const TSharedPtr<FJsonObject>& Model)
{
	if (!Model.IsValid())
	{
		return nullptr;
	}
	const TSharedPtr<FJsonObject>* Fingerprint = nullptr;
	if (Model->TryGetObjectField(TEXT("fingerprint"), Fingerprint) && Fingerprint != nullptr)
	{
		return *Fingerprint;
	}
	return nullptr;
}

inline TSharedPtr<FJsonObject> CreateSequence(
	FAutomationTestBase& Test,
	FCortexSequencerCommandHandler& Handler,
	const TCHAR* Name,
	int32 DisplayNumerator = 24,
	int32 DisplayDenominator = 1,
	int32 TickNumerator = 24000,
	int32 TickDenominator = 1)
{
	const FString AssetPath = MakeAssetPath(Name);
	TSharedPtr<FJsonObject> CreateParams = ParamsWithPath(AssetPath);
	TSharedPtr<FJsonObject> DisplayRate = MakeShared<FJsonObject>();
	DisplayRate->SetNumberField(TEXT("numerator"), DisplayNumerator);
	DisplayRate->SetNumberField(TEXT("denominator"), DisplayDenominator);
	CreateParams->SetObjectField(TEXT("display_rate"), DisplayRate);
	TSharedPtr<FJsonObject> TickRate = MakeShared<FJsonObject>();
	TickRate->SetNumberField(TEXT("numerator"), TickNumerator);
	TickRate->SetNumberField(TEXT("denominator"), TickDenominator);
	CreateParams->SetObjectField(TEXT("tick_resolution"), TickRate);
	// Tests use unsaved packages so their cleanup cannot race the Asset Registry's on-disk scan.
	CreateParams->SetBoolField(TEXT("save"), false);

	FCortexCommandResult Result = Run(Handler, TEXT("create"), CreateParams);
	Test.TestTrue(*FString::Printf(TEXT("create succeeds for %s: %s"), *AssetPath, *Result.ErrorMessage), Result.bSuccess);
	return Result.bSuccess ? Result.Data : nullptr;
}

inline void DeleteSequence(const FString& AssetPath)
{
	const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
	if (PackageName.IsEmpty())
	{
		return;
	}
	if (FindPackage(nullptr, *PackageName) == nullptr && !FPackageName::DoesPackageExist(PackageName))
	{
		return;
	}
	if (UObject* Asset = LoadObject<UObject>(nullptr, *AssetPath))
	{
		FAssetRegistryModule::AssetDeleted(Asset);
		UPackage* Package = Asset->GetPackage();
		Asset->MarkAsGarbage();
		if (Package != nullptr)
		{
			Package->MarkAsGarbage();
		}
	}
}

inline TSharedPtr<FJsonObject> MakeRate(int32 Numerator, int32 Denominator)
{
	TSharedPtr<FJsonObject> Rate = MakeShared<FJsonObject>();
	Rate->SetNumberField(TEXT("numerator"), Numerator);
	Rate->SetNumberField(TEXT("denominator"), Denominator);
	return Rate;
}

inline TSharedPtr<FJsonObject> MakeKey(double Time, double Value, const TCHAR* Interp = nullptr)
{
	TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
	Key->SetNumberField(TEXT("time"), Time);
	Key->SetNumberField(TEXT("value"), Value);
	if (Interp != nullptr)
	{
		Key->SetStringField(TEXT("interp"), Interp);
	}
	return Key;
}

inline TSharedPtr<FJsonObject> MakeTransformKey(
	double Time,
	const TOptional<FVector>& Location,
	const TOptional<FRotator>& Rotation,
	const TOptional<FVector>& Scale)
{
	TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
	Key->SetNumberField(TEXT("time"), Time);
	auto AddVector = [&Key](const TCHAR* Name, const FVector& Value)
	{
		TArray<TSharedPtr<FJsonValue>> Array;
		Array.Add(MakeShared<FJsonValueNumber>(Value.X));
		Array.Add(MakeShared<FJsonValueNumber>(Value.Y));
		Array.Add(MakeShared<FJsonValueNumber>(Value.Z));
		Key->SetArrayField(Name, Array);
	};
	if (Location.IsSet())
	{
		AddVector(TEXT("location"), Location.GetValue());
	}
	if (Rotation.IsSet())
	{
		TArray<TSharedPtr<FJsonValue>> Array;
		Array.Add(MakeShared<FJsonValueNumber>(Rotation.GetValue().Pitch));
		Array.Add(MakeShared<FJsonValueNumber>(Rotation.GetValue().Yaw));
		Array.Add(MakeShared<FJsonValueNumber>(Rotation.GetValue().Roll));
		Key->SetArrayField(TEXT("rotation"), Array);
	}
	if (Scale.IsSet())
	{
		AddVector(TEXT("scale"), Scale.GetValue());
	}
	return Key;
}
} // namespace CortexSequencerTest
