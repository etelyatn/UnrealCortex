#include "Operations/CortexNiagaraAssetUtils.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexAssetFingerprint.h"
#include "CortexBatchMutation.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/Crc.h"
#include "Misc/PackageName.h"
#include "NiagaraCommon.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraGraph.h"
#include "NiagaraParameterStore.h"
#include "NiagaraScript.h"
#include "NiagaraScriptSource.h"
#include "NiagaraSystem.h"
#include "NiagaraTypes.h"
#include "NiagaraUserRedirectionParameterStore.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace
{
	const TCHAR* EmitterTemplateFolder = TEXT("/Niagara/DefaultAssets/Templates/Emitters");
	const TCHAR* ModuleFolder = TEXT("/Niagara/Modules");

	FCortexCommandResult InvalidFieldError(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
	}

	void AppendBytesHex(const uint8* Data, int32 Size, FString& OutText)
	{
		if (Data == nullptr || Size <= 0)
		{
			OutText += TEXT("-");
			return;
		}
		OutText.Reserve(OutText.Len() + Size * 2);
		for (int32 Index = 0; Index < Size; ++Index)
		{
			OutText += FString::Printf(TEXT("%02x"), Data[Index]);
		}
	}

	void AppendScriptFingerprint(UNiagaraScript* Script, TArray<FString>& OutParts)
	{
		if (Script == nullptr)
		{
			return;
		}

		OutParts.Add(FString::Printf(TEXT("S|%s|%d"), *Script->GetPathName(), static_cast<int32>(Script->GetUsage())));

		if (UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(Script->GetLatestSource()))
		{
			if (Source->NodeGraph != nullptr)
			{
				OutParts.Add(FString::Printf(TEXT("G|%s"), *Source->NodeGraph->GetChangeID().ToString()));
			}
		}

		TArray<FNiagaraVariable> Parameters;
		Script->RapidIterationParameters.GetParameters(Parameters);
		Parameters.Sort([](const FNiagaraVariable& A, const FNiagaraVariable& B)
		{
			return A.GetName().LexicalLess(B.GetName());
		});
		for (const FNiagaraVariable& Parameter : Parameters)
		{
			if (Parameter.IsDataInterface() || Parameter.IsUObject())
			{
				continue;
			}
			FString Hex;
			AppendBytesHex(Script->RapidIterationParameters.GetParameterData(Parameter), Parameter.GetType().GetSize(), Hex);
			OutParts.Add(FString::Printf(
				TEXT("RI|%s|%s|%s"),
				*Parameter.GetName().ToString(),
				*Parameter.GetType().GetName(),
				*Hex));
		}
	}

	const TCHAR* EmitterModeName(const ENiagaraEmitterMode Mode)
	{
		return Mode == ENiagaraEmitterMode::Stateless ? TEXT("stateless") : TEXT("standard");
	}
} // namespace

bool FCortexNiagaraAssetUtils::ResolveSystem(
	const TSharedPtr<FJsonObject>& Params,
	FString& OutAssetPath,
	UNiagaraSystem*& OutSystem,
	FCortexCommandResult& OutError)
{
	OutSystem = nullptr;
	FString RequestedPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), RequestedPath) || RequestedPath.TrimStartAndEnd().IsEmpty())
	{
		OutError = InvalidFieldError(TEXT("Missing required param: asset_path"));
		return false;
	}

	UObject* Resolved = nullptr;
	if (!ResolveAsset(RequestedPath, UNiagaraSystem::StaticClass(), Resolved, OutAssetPath, OutError))
	{
		return false;
	}

	OutSystem = CastChecked<UNiagaraSystem>(Resolved);
	return true;
}

bool FCortexNiagaraAssetUtils::ResolveAsset(
	const FString& AssetPath,
	UClass* AssetClass,
	UObject*& OutObject,
	FString& OutResolvedPath,
	FCortexCommandResult& OutError)
{
	OutObject = nullptr;
	OutResolvedPath.Reset();

	const FCortexEditorUtils::EAssetPathStatus Status =
		FCortexEditorUtils::FindAssetObject(AssetPath, AssetClass, OutObject, OutResolvedPath);

	switch (Status)
	{
	case FCortexEditorUtils::EAssetPathStatus::Found:
		return true;
	case FCortexEditorUtils::EAssetPathStatus::Empty:
		OutError = InvalidFieldError(TEXT("asset_path is empty"));
		return false;
	case FCortexEditorUtils::EAssetPathStatus::WrongClass:
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Asset '%s' is not a %s"), *AssetPath, *AssetClass->GetName()));
		return false;
	case FCortexEditorUtils::EAssetPathStatus::PackageNotFound:
	case FCortexEditorUtils::EAssetPathStatus::ObjectNotFound:
	default:
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("Asset '%s' was not found"), *AssetPath));
		return false;
	}
}

bool FCortexNiagaraAssetUtils::ResolveEmitterTemplate(
	const FString& Template,
	UNiagaraEmitter*& OutEmitter,
	FString& OutResolvedPath,
	FCortexCommandResult& OutError)
{
	OutEmitter = nullptr;

	FString Requested = Template.TrimStartAndEnd();
	if (Requested.IsEmpty())
	{
		OutError = InvalidFieldError(TEXT("template is empty"));
		return false;
	}

	if (!Requested.Contains(TEXT("/")))
	{
		Requested = FString::Printf(TEXT("%s/%s.%s"), EmitterTemplateFolder, *Requested, *Requested);
	}

	UObject* Resolved = nullptr;
	if (!ResolveAsset(Requested, UNiagaraEmitter::StaticClass(), Resolved, OutResolvedPath, OutError))
	{
		return false;
	}

	OutEmitter = CastChecked<UNiagaraEmitter>(Resolved);
	return true;
}

bool FCortexNiagaraAssetUtils::ResolveSystemTemplate(
	const FString& Template,
	UNiagaraSystem*& OutSystem,
	FString& OutResolvedPath,
	FCortexCommandResult& OutError)
{
	OutSystem = nullptr;
	OutResolvedPath.Reset();

	const FString Requested = Template.TrimStartAndEnd();
	if (Requested.IsEmpty())
	{
		return true;
	}

	UObject* Resolved = nullptr;
	if (!ResolveAsset(Requested, UNiagaraSystem::StaticClass(), Resolved, OutResolvedPath, OutError))
	{
		return false;
	}

	OutSystem = CastChecked<UNiagaraSystem>(Resolved);
	return true;
}

bool FCortexNiagaraAssetUtils::ResolveModuleScript(
	const FString& Source,
	UNiagaraScript*& OutScript,
	FString& OutResolvedPath,
	FCortexCommandResult& OutError)
{
	OutScript = nullptr;
	OutResolvedPath.Reset();

	const FString Requested = Source.TrimStartAndEnd();
	if (Requested.IsEmpty())
	{
		OutError = InvalidFieldError(TEXT("source is empty"));
		return false;
	}

	if (Requested.Contains(TEXT("/")))
	{
		UObject* Resolved = nullptr;
		if (!ResolveAsset(Requested, UNiagaraScript::StaticClass(), Resolved, OutResolvedPath, OutError))
		{
			return false;
		}
		OutScript = CastChecked<UNiagaraScript>(Resolved);
		return true;
	}

	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	FARFilter Filter;
	Filter.ClassPaths.Add(UNiagaraScript::StaticClass()->GetClassPathName());
	Filter.PackagePaths.Add(FName(ModuleFolder));
	Filter.bRecursivePaths = true;

	TArray<FAssetData> Assets;
	Registry.GetAssets(Filter, Assets);

	TArray<FString> Matches;
	for (const FAssetData& Asset : Assets)
	{
		if (Asset.AssetName == FName(*Requested))
		{
			Matches.Add(Asset.GetSoftObjectPath().ToString());
		}
	}

	if (Matches.Num() == 0)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("No module script named '%s' under %s; pass the module asset path"), *Requested, ModuleFolder));
		return false;
	}

	if (Matches.Num() > 1)
	{
		Matches.Sort();
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Candidates;
		for (int32 Index = 0; Index < Matches.Num() && Index < 10; ++Index)
		{
			Candidates.Add(MakeShared<FJsonValueString>(Matches[Index]));
		}
		Details->SetArrayField(TEXT("candidates"), Candidates);
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Module name '%s' is ambiguous; pass the module asset path"), *Requested),
			Details);
		return false;
	}

	UObject* Resolved = nullptr;
	if (!ResolveAsset(Matches[0], UNiagaraScript::StaticClass(), Resolved, OutResolvedPath, OutError))
	{
		return false;
	}
	OutScript = CastChecked<UNiagaraScript>(Resolved);
	return true;
}

bool FCortexNiagaraAssetUtils::PrepareMutation(
	UNiagaraSystem* System,
	const TSharedPtr<FJsonObject>& Params,
	FCortexNiagaraMutationOptions& OutOptions,
	FCortexCommandResult& OutError)
{
	if (!ReadBool(Params, TEXT("dry_run"), false, OutOptions.bDryRun, OutError)
		|| !ReadBool(Params, TEXT("save"), false, OutOptions.bSave, OutError))
	{
		return false;
	}

	const TSharedPtr<FJsonObject>* Expected = nullptr;
	if (!Params.IsValid() || !Params->TryGetObjectField(TEXT("expected_fingerprint"), Expected) || Expected == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::StalePrecondition,
			TEXT("Mutating Niagara command requires expected_fingerprint from niagara.get_system"));
		return false;
	}

	OutOptions.ExpectedFingerprint = *Expected;
	if (!OutOptions.ExpectedFingerprint->HasTypedField<EJson::Number>(TEXT("compiled_signature_crc")))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::StalePrecondition,
			TEXT("expected_fingerprint must include compiled_signature_crc from niagara.get_system"));
		return false;
	}

	const TSharedPtr<FJsonObject> Current = MakeFingerprint(System);
	if (!FCortexBatchMutation::FingerprintsMatch(Current, OutOptions.ExpectedFingerprint))
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetObjectField(TEXT("current_fingerprint"), Current);
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::StalePrecondition,
			TEXT("The Niagara system changed since the fingerprint was captured; re-read niagara.get_system"),
			Details);
		return false;
	}

	return true;
}

TSharedPtr<FJsonObject> FCortexNiagaraAssetUtils::MakeFingerprint(UNiagaraSystem* System)
{
	if (System == nullptr)
	{
		return nullptr;
	}
	const FCortexAssetFingerprint Fingerprint = MakeObjectAssetFingerprint(System, TOptional<uint32>(ComputeContentCrc(System)));
	return Fingerprint.ToJson();
}

uint32 FCortexNiagaraAssetUtils::ComputeContentCrc(UNiagaraSystem* System)
{
	if (System == nullptr)
	{
		return 0;
	}

	TArray<FString> Parts;
	Parts.Add(FString::Printf(TEXT("P|%s"), *System->GetPathName()));

	AppendScriptFingerprint(System->GetSystemSpawnScript(), Parts);
	AppendScriptFingerprint(System->GetSystemUpdateScript(), Parts);

	for (FNiagaraEmitterHandle& Handle : System->GetEmitterHandles())
	{
		const FVersionedNiagaraEmitter Instance = Handle.GetInstance();
		const FVersionedNiagaraEmitterData* EmitterData = Instance.GetEmitterData();
		const FNiagaraAssetVersion Version = EmitterData != nullptr ? EmitterData->Version : FNiagaraAssetVersion();

		Parts.Add(FString::Printf(
			TEXT("E|%s|%s|%d|%s|%s|%d.%d"),
			*Handle.GetId().ToString(),
			*Handle.GetName().ToString(),
			Handle.GetIsEnabled() ? 1 : 0,
			EmitterModeName(Handle.GetEmitterMode()),
			*Instance.Version.ToString(),
			Version.MajorVersion,
			Version.MinorVersion));

		if (EmitterData == nullptr)
		{
			continue;
		}

		TArray<UNiagaraScript*> Scripts;
		EmitterData->GetScripts(Scripts, /*bCompilableOnly*/ false);
		for (UNiagaraScript* Script : Scripts)
		{
			AppendScriptFingerprint(Script, Parts);
		}
	}

	FNiagaraUserRedirectionParameterStore& Exposed = System->GetExposedParameters();
	TArray<FString> UserParts;
	for (const FNiagaraVariableWithOffset& Parameter : Exposed.ReadParameterVariables())
	{
		FString Hex;
		if (!Parameter.IsDataInterface() && !Parameter.IsUObject())
		{
			AppendBytesHex(Exposed.GetParameterData(Parameter), Parameter.GetType().GetSize(), Hex);
		}
		UserParts.Add(FString::Printf(
			TEXT("U|%s|%s|%s"),
			*Parameter.GetName().ToString(),
			*Parameter.GetType().GetName(),
			*Hex));
	}
	UserParts.Sort();
	Parts.Append(UserParts);

	const FString Joined = FString::Join(Parts, TEXT("\n"));
	return FCrc::StrCrc32(*Joined);
}

bool FCortexNiagaraAssetUtils::SaveAsset(UObject* Asset, TArray<FString>& OutSavedPackages, FCortexCommandResult& OutError)
{
	OutSavedPackages.Reset();
	if (Asset == nullptr || Asset->GetPackage() == nullptr)
	{
		OutError = InvalidFieldError(TEXT("Cannot save a Niagara asset without a package"));
		return false;
	}

	UPackage* Package = Asset->GetPackage();
	const FString PackageName = Package->GetName();
	FString PackageFilename;
	if (!FPackageName::DoesPackageExist(PackageName, &PackageFilename))
	{
		PackageFilename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
	}

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	if (!UPackage::SavePackage(Package, Asset, *PackageFilename, SaveArgs))
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("asset_path"), Asset->GetPathName());
		Details->SetStringField(TEXT("package"), PackageName);
		Details->SetStringField(TEXT("filename"), PackageFilename);
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::SaveFailed,
			FString::Printf(TEXT("Failed to save Niagara asset package: %s"), *PackageName),
			Details);
		return false;
	}

	OutSavedPackages.Add(PackageName);
	return true;
}

bool FCortexNiagaraAssetUtils::CheckSaveReady(UNiagaraSystem* System, FCortexCommandResult& OutError)
{
	if (System != nullptr && System->HasOutstandingCompilationRequests(true))
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetBoolField(TEXT("pending_compile"), true);
		Details->SetStringField(TEXT("hint"), TEXT("Run niagara.compile and wait for completion, then retry with save=true"));
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::EditorBusy,
			TEXT("Cannot save while a Niagara compile is outstanding"),
			Details);
		return false;
	}
	return true;
}

FCortexCommandResult FCortexNiagaraAssetUtils::ContextError(const FString& Operation, const TArray<FText>& Errors)
{
	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	TArray<TSharedPtr<FJsonValue>> Entries;
	for (int32 Index = 0; Index < Errors.Num() && Index < 10; ++Index)
	{
		Entries.Add(MakeShared<FJsonValueString>(Errors[Index].ToString()));
	}
	if (Entries.Num() > 0)
	{
		Details->SetArrayField(TEXT("engine_errors"), Entries);
	}
	if (Errors.Num() > 10)
	{
		Details->SetNumberField(TEXT("engine_error_total"), Errors.Num());
	}

	const FString Message = Errors.Num() > 0
		? FString::Printf(TEXT("%s was refused: %s"), *Operation, *Errors[0].ToString())
		: FString::Printf(TEXT("%s was refused by the Niagara editor"), *Operation);

	return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, Message, Details);
}

bool FCortexNiagaraAssetUtils::ReadBool(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* FieldName,
	const bool bDefault,
	bool& OutValue,
	FCortexCommandResult& OutError)
{
	OutValue = bDefault;
	if (!Params.IsValid() || !Params->HasField(FieldName))
	{
		return true;
	}
	if (!Params->TryGetBoolField(FieldName, OutValue))
	{
		OutError = InvalidFieldError(FString::Printf(TEXT("%s must be a boolean"), FieldName));
		return false;
	}
	return true;
}

bool FCortexNiagaraAssetUtils::ReadLimit(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* FieldName,
	const int32 Default,
	const int32 Min,
	const int32 Max,
	int32& OutValue,
	FCortexCommandResult& OutError)
{
	OutValue = Default;
	if (!Params.IsValid() || !Params->HasField(FieldName))
	{
		return true;
	}

	double Number = 0.0;
	if (!Params->TryGetNumberField(FieldName, Number) || !FMath::IsFinite(Number))
	{
		OutError = InvalidFieldError(FString::Printf(TEXT("%s must be a number"), FieldName));
		return false;
	}

	OutValue = FMath::Clamp(FMath::RoundToInt32(Number), Min, Max);
	return true;
}

TSharedPtr<FJsonObject> FCortexNiagaraAssetUtils::MakeMutationResponse(
	UNiagaraSystem* System,
	const FString& AssetPath,
	const FString& Operation,
	const FCortexNiagaraMutationOptions& Options,
	const bool bChanged,
	const bool bDirtyBefore,
	const TArray<FString>& SavedPackages)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetStringField(TEXT("operation"), Operation);
	Data->SetBoolField(TEXT("changed"), bChanged);
	Data->SetBoolField(TEXT("dry_run"), Options.bDryRun);
	Data->SetBoolField(TEXT("dirty_before"), bDirtyBefore);
	Data->SetBoolField(TEXT("dirty_after"), System != nullptr && System->GetPackage() != nullptr && System->GetPackage()->IsDirty());

	TArray<TSharedPtr<FJsonValue>> Saved;
	for (const FString& Package : SavedPackages)
	{
		Saved.Add(MakeShared<FJsonValueString>(Package));
	}
	Data->SetArrayField(TEXT("saved_packages"), Saved);
	Data->SetObjectField(TEXT("current_fingerprint"), MakeFingerprint(System));
	return Data;
}
