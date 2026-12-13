#pragma once

#include "AssetRegistry/AssetRegistryModule.h"
#include "CoreMinimal.h"
#include "CortexNiagaraCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace CortexNiagaraTest
{
	inline const TCHAR* SystemTemplateFountain = TEXT("/Niagara/DefaultAssets/Templates/Systems/SimpleExplosion");
	inline const TCHAR* EmitterTemplateMinimal = TEXT("/Niagara/DefaultAssets/Templates/Emitters/Minimal");
	inline const TCHAR* ModuleSpawnRate = TEXT("/Niagara/Modules/Emitter/SpawnRate");
	inline const TCHAR* ModuleAddVelocity = TEXT("/Niagara/Modules/Spawn/Velocity/AddVelocity");

	inline FString MakeSuffix()
	{
		return FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(12);
	}

	inline FString MakeFolder()
	{
		return FString::Printf(TEXT("/Game/Temp/CortexNiagara_%s"), *MakeSuffix());
	}

	inline FString MakeAssetPath(const TCHAR* Name)
	{
		return FString::Printf(TEXT("%s/%s"), *MakeFolder(), Name);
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
		FCortexNiagaraCommandHandler& Handler,
		const TCHAR* Command,
		const TSharedPtr<FJsonObject>& InParams)
	{
		return Handler.Execute(Command, InParams, nullptr);
	}

	inline TSharedPtr<FJsonObject> FingerprintOf(const TSharedPtr<FJsonObject>& Data)
	{
		if (!Data.IsValid())
		{
			return nullptr;
		}
		const TSharedPtr<FJsonObject>* Fingerprint = nullptr;
		if (Data->TryGetObjectField(TEXT("fingerprint"), Fingerprint) && Fingerprint != nullptr)
		{
			return *Fingerprint;
		}
		if (Data->TryGetObjectField(TEXT("current_fingerprint"), Fingerprint) && Fingerprint != nullptr)
		{
			return *Fingerprint;
		}
		return nullptr;
	}

	inline TSharedPtr<FJsonObject> ReadSystem(
		FAutomationTestBase& Test,
		FCortexNiagaraCommandHandler& Handler,
		const FString& AssetPath)
	{
		const FCortexCommandResult Result = Run(Handler, TEXT("get_system"), ParamsWithPath(AssetPath));
		Test.TestTrue(*FString::Printf(TEXT("get_system succeeds for %s: %s"), *AssetPath, *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	inline TSharedPtr<FJsonObject> CreateSystem(
		FAutomationTestBase& Test,
		FCortexNiagaraCommandHandler& Handler,
		const FString& AssetPath,
		const TCHAR* Template,
		const bool bSave = false)
	{
		TSharedPtr<FJsonObject> CreateParams = ParamsWithPath(AssetPath);
		if (Template != nullptr)
		{
			CreateParams->SetStringField(TEXT("template"), Template);
		}
		CreateParams->SetBoolField(TEXT("save"), bSave);

		const FCortexCommandResult Result = Run(Handler, TEXT("create_system"), CreateParams);
		Test.TestTrue(*FString::Printf(TEXT("create_system succeeds for %s: %s"), *AssetPath, *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	inline TSharedPtr<FJsonObject> AddEmitter(
		FAutomationTestBase& Test,
		FCortexNiagaraCommandHandler& Handler,
		const FString& AssetPath,
		const TCHAR* Template,
		const bool bSave = false)
	{
		const TSharedPtr<FJsonObject> SystemData = ReadSystem(Test, Handler, AssetPath);
		if (!SystemData.IsValid())
		{
			return nullptr;
		}

		TSharedPtr<FJsonObject> AddParams = ParamsWithPath(AssetPath);
		if (Template != nullptr)
		{
			AddParams->SetStringField(TEXT("template"), Template);
		}
		AddParams->SetBoolField(TEXT("save"), bSave);
		WithFingerprint(AddParams, FingerprintOf(SystemData));

		const FCortexCommandResult Result = Run(Handler, TEXT("add_emitter"), AddParams);
		Test.TestTrue(*FString::Printf(TEXT("add_emitter succeeds for %s: %s"), *AssetPath, *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	inline TSharedPtr<FJsonObject> AddModule(
		FAutomationTestBase& Test,
		FCortexNiagaraCommandHandler& Handler,
		const FString& AssetPath,
		const FString& Emitter,
		const TCHAR* Source,
		const TCHAR* Usage,
		const TSharedPtr<FJsonObject>& Inputs = nullptr,
		const TCHAR* After = nullptr)
	{
		const TSharedPtr<FJsonObject> SystemData = ReadSystem(Test, Handler, AssetPath);
		if (!SystemData.IsValid())
		{
			return nullptr;
		}

		TSharedPtr<FJsonObject> AddParams = ParamsWithPath(AssetPath);
		AddParams->SetStringField(TEXT("emitter"), Emitter);
		AddParams->SetStringField(TEXT("source"), Source);
		if (Usage != nullptr)
		{
			AddParams->SetStringField(TEXT("usage"), Usage);
		}
		if (After != nullptr)
		{
			AddParams->SetStringField(TEXT("after"), After);
		}
		if (Inputs.IsValid())
		{
			AddParams->SetObjectField(TEXT("inputs"), Inputs);
		}
		WithFingerprint(AddParams, FingerprintOf(SystemData));

		const FCortexCommandResult Result = Run(Handler, TEXT("add_module"), AddParams);
		Test.TestTrue(*FString::Printf(TEXT("add_module succeeds for %s: %s"), *AssetPath, *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	/** First emitter name of a system, or an empty string. */
	inline FString FirstEmitterName(const TSharedPtr<FJsonObject>& SystemData)
	{
		if (!SystemData.IsValid())
		{
			return FString();
		}
		const TArray<TSharedPtr<FJsonValue>>* Emitters = nullptr;
		if (!SystemData->TryGetArrayField(TEXT("emitters"), Emitters) || Emitters == nullptr || Emitters->Num() == 0)
		{
			return FString();
		}
		const TSharedPtr<FJsonObject> Emitter = (*Emitters)[0]->AsObject();
		FString Name;
		if (Emitter.IsValid())
		{
			Emitter->TryGetStringField(TEXT("name"), Name);
		}
		return Name;
	}

	inline void DeleteAsset(const FString& AssetPath)
	{
		const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
		if (PackageName.IsEmpty())
		{
			return;
		}
		if (UObject* Asset = FindObject<UObject>(nullptr, *AssetPath))
		{
			FAssetRegistryModule::AssetDeleted(Asset);
			Asset->MarkAsGarbage();
		}
		if (UPackage* Package = FindPackage(nullptr, *PackageName))
		{
			Package->MarkAsGarbage();
		}
	}

	inline void DeleteFolder(const FString& AssetPath)
	{
		const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
		const FString Folder = FPackageName::GetLongPackagePath(PackageName);
		if (Folder.IsEmpty())
		{
			return;
		}
		if (UPackage* Package = FindPackage(nullptr, *Folder))
		{
			Package->MarkAsGarbage();
		}
	}
} // namespace CortexNiagaraTest
