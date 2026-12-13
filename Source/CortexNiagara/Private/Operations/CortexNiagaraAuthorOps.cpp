#include "Operations/CortexNiagaraAuthorOps.h"

#include "Containers/Ticker.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexEngineCompat.h"
#include "CortexNiagaraErrorCodes.h"
#include "CortexPIEUtils.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/PlatformTime.h"
#include "Misc/PackageName.h"
#include "NiagaraComponent.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraSystem.h"
#include "NiagaraTypes.h"
#include "NiagaraVariant.h"
#include "Operations/CortexNiagaraAssetUtils.h"
#include "Operations/CortexNiagaraComponentAccess.h"
#include "Operations/CortexNiagaraStackReader.h"
#include "Operations/CortexNiagaraValue.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"

namespace
{
	FCortexCommandResult NiagaraAuthorInvalidFieldError(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
	}

	bool TryReadUsageScriptName(const FString& Usage, FName& OutScriptName, FCortexCommandResult& OutError)
	{
		FString Normalized = Usage.TrimStartAndEnd().ToLower();
		if (Normalized.IsEmpty())
		{
			Normalized = TEXT("emitter_update");
		}

		if (Normalized == TEXT("emitter_spawn"))
		{
			OutScriptName = TEXT("EmitterSpawnScript");
			return true;
		}
		if (Normalized == TEXT("emitter_update"))
		{
			OutScriptName = TEXT("EmitterUpdateScript");
			return true;
		}
		if (Normalized == TEXT("particle_spawn"))
		{
			OutScriptName = TEXT("ParticleSpawnScript");
			return true;
		}
		if (Normalized == TEXT("particle_update"))
		{
			OutScriptName = TEXT("ParticleUpdateScript");
			return true;
		}

		OutError = NiagaraAuthorInvalidFieldError(TEXT("usage accepts emitter_spawn, emitter_update, particle_spawn or particle_update"));
		return false;
	}

	bool ValuesApproximatelyEqual(const TSharedPtr<FJsonValue>& Left, const TSharedPtr<FJsonValue>& Right)
	{
		if (!Left.IsValid() || !Right.IsValid())
		{
			return !Left.IsValid() && !Right.IsValid();
		}
		if (Left->Type != Right->Type)
		{
			return false;
		}
		if (Left->Type == EJson::Number)
		{
			const double A = Left->AsNumber();
			const double B = Right->AsNumber();
			const double Scale = FMath::Max3(1.0, FMath::Abs(A), FMath::Abs(B));
			return FMath::Abs(A - B) <= 1.0e-4 * Scale;
		}
		if (Left->Type == EJson::Boolean)
		{
			return Left->AsBool() == Right->AsBool();
		}
		if (Left->Type == EJson::String)
		{
			return Left->AsString().Equals(Right->AsString(), ESearchCase::CaseSensitive);
		}
		if (Left->Type == EJson::Array)
		{
			const TArray<TSharedPtr<FJsonValue>>& A = Left->AsArray();
			const TArray<TSharedPtr<FJsonValue>>& B = Right->AsArray();
			if (A.Num() != B.Num())
			{
				return false;
			}
			for (int32 Index = 0; Index < A.Num(); ++Index)
			{
				if (!ValuesApproximatelyEqual(A[Index], B[Index]))
				{
					return false;
				}
			}
			return true;
		}
		return false;
	}

	bool WriteModuleInput(
		UNiagaraSystem* System,
		const FName& EmitterName,
		const FName& ScriptName,
		const FName& ModuleName,
		const FString& InputName,
		const FNiagaraTypeDefinition& InputType,
		const TSharedPtr<FJsonValue>& Json,
		FNiagaraExternalEditContext& Context,
		FString& OutErrorCode,
		FString& OutErrorMessage)
	{
		FNiagaraExt_StackInputValue Value;
		FString BuildError;
		if (!FCortexNiagaraValue::TryBuildStackInputValue(InputType, Json, Value, BuildError))
		{
			OutErrorCode = CortexNiagaraErrorCodes::UnsupportedValueType;
			OutErrorMessage = BuildError;
			return false;
		}

		FNiagaraExt_StackItemReference InputRef(System, EmitterName, ScriptName);
		InputRef.ModuleName = ModuleName;
		InputRef.InputNameStack.Reset();
		InputRef.InputNameStack.Add(FName(*InputName));
		UNiagaraExternalEditUtilities::SetStackInputData(InputRef, Value, Context);
		if (Context.HasErrors())
		{
			return false;
		}

		FNiagaraExt_StackInputValue Readback;
		UNiagaraExternalEditUtilities::GetStackInputData(InputRef, Readback, Context);
		if (Context.HasErrors())
		{
			OutErrorCode = CortexErrorCodes::VerificationFailed;
			OutErrorMessage = TEXT("The module input could not be read back after the write");
			return false;
		}

		const TSharedPtr<FJsonObject> ReadJson = FCortexNiagaraStackReader::StackInputValueToJson(FName(*InputName), InputType, Readback);
		const TSharedPtr<FJsonValue> ReadValue = ReadJson.IsValid() ? ReadJson->TryGetField(TEXT("value")) : nullptr;
		const TSharedPtr<FJsonObject> WrittenJson = FCortexNiagaraStackReader::StackInputValueToJson(FName(*InputName), InputType, Value);
		const TSharedPtr<FJsonValue> WrittenValue = WrittenJson.IsValid() ? WrittenJson->TryGetField(TEXT("value")) : nullptr;
		if (WrittenValue.IsValid() && ReadValue.IsValid() && !ValuesApproximatelyEqual(WrittenValue, ReadValue))
		{
			OutErrorCode = CortexErrorCodes::VerificationFailed;
			OutErrorMessage = TEXT("The module input readback does not match the written value");
			return false;
		}
		return true;
	}

	void AddSavedPackages(TSharedPtr<FJsonObject>& Data, const TArray<FString>& SavedPackages)
	{
		TArray<TSharedPtr<FJsonValue>> Saved;
		for (const FString& Package : SavedPackages)
		{
			Saved.Add(MakeShared<FJsonValueString>(Package));
		}
		Data->SetArrayField(TEXT("saved_packages"), Saved);
	}

	bool SaveIfRequested(
		UNiagaraSystem* System,
		const FCortexNiagaraMutationOptions& Options,
		TArray<FString>& OutSavedPackages,
		FCortexCommandResult& OutError)
	{
		if (!Options.bSave)
		{
			return true;
		}
		return FCortexNiagaraAssetUtils::SaveAsset(System, OutSavedPackages, OutError);
	}

	TSharedPtr<FJsonValue> ReadAuthoredOverride(const UNiagaraComponent* Component, const FNiagaraTypeDefinition& Type, const FName& Name)
	{
		const FNiagaraVariableBase Variable(Type, Name);
		if (!Component->HasParameterOverride(Variable))
		{
			return nullptr;
		}
		const FNiagaraVariant Variant = Component->FindParameterOverride(Variable);
		return FCortexNiagaraValue::VariantToJson(Type, Variant);
	}

	struct FCompilePollState
	{
		TWeakObjectPtr<UNiagaraSystem> System;
		FString AssetPath;
		double TimeoutSeconds = 60.0;
		double StartSeconds = 0.0;
		FCortexNiagaraReadLimits Limits;
		bool bRequested = false;
	};

	FCortexCommandResult BuildCompileResult(
		UNiagaraSystem* System,
		const TSharedPtr<FCompilePollState>& State,
		const bool bCompleted,
		const bool bTimedOut,
		const double WaitedSeconds)
	{
		FNiagaraExternalEditContext Context;
		FNiagaraExt_SystemCompileState CompileState;
		UNiagaraExternalEditUtilities::GetSystemCompileState(System, CompileState, Context);
		if (Context.HasErrors())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Reading the Niagara compile state failed: %s"), *Context.Errors[0].ToString()));
		}

		bool bTruncated = false;
		TSharedPtr<FJsonObject> Data = FCortexNiagaraStackReader::CompileStateToJson(System, CompileState, State->Limits, bTruncated);
		Data->SetStringField(TEXT("asset_path"), State->AssetPath);
		Data->SetObjectField(TEXT("fingerprint"), FCortexNiagaraAssetUtils::MakeFingerprint(System));
		Data->SetBoolField(TEXT("requested"), State->bRequested);
		Data->SetBoolField(TEXT("completed"), bCompleted);
		Data->SetBoolField(TEXT("timed_out"), bTimedOut);
		Data->SetNumberField(TEXT("waited_seconds"), WaitedSeconds);
		Data->SetBoolField(TEXT("truncated"), bTruncated);
		return FCortexCommandRouter::Success(Data);
	}
} // namespace

FCortexCommandResult FCortexNiagaraAuthorOps::CreateSystem(const TSharedPtr<FJsonObject>& Params)
{
	FString RequestedPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), RequestedPath) || RequestedPath.TrimStartAndEnd().IsEmpty())
	{
		return NiagaraAuthorInvalidFieldError(TEXT("Missing required param: asset_path"));
	}

	bool bSave = true;
	FCortexCommandResult Error;
	if (!FCortexNiagaraAssetUtils::ReadBool(Params, TEXT("save"), true, bSave, Error))
	{
		return Error;
	}

	const FString Path = FCortexEditorUtils::ResolveAssetObjectPath(RequestedPath);
	const FString PackageName = FPackageName::ObjectPathToPackageName(Path);
	const int32 LastSlash = Path.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	const bool bHasObjectName = LastSlash != INDEX_NONE && Path.Mid(LastSlash + 1).Contains(TEXT("."));
	const FString AssetName = bHasObjectName
		? FPackageName::ObjectPathToObjectName(Path)
		: FPackageName::GetShortName(PackageName);
	if (PackageName.IsEmpty() || AssetName.IsEmpty())
	{
		return NiagaraAuthorInvalidFieldError(TEXT("asset_path must name a package and asset"));
	}

	if (FindPackage(nullptr, *PackageName) != nullptr || FPackageName::DoesPackageExist(PackageName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::AssetAlreadyExists,
			FString::Printf(TEXT("Asset already exists: %s"), *PackageName));
	}

	FString Filename;
	FString ValidationError;
	if (!FCortexEditorUtils::ValidateNewAssetPackageName(PackageName, Filename, ValidationError))
	{
		return NiagaraAuthorInvalidFieldError(ValidationError);
	}

	FString TemplateRequested;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("template"), TemplateRequested);
	}
	UNiagaraSystem* TemplateSystem = nullptr;
	FString TemplatePath;
	if (!FCortexNiagaraAssetUtils::ResolveSystemTemplate(TemplateRequested, TemplateSystem, TemplatePath, Error))
	{
		return Error;
	}

	FNiagaraExternalEditContext Context;
	UNiagaraSystem* System = UNiagaraExternalEditUtilities::CreateNiagaraSystem(
		AssetName,
		FPackageName::GetLongPackagePath(PackageName),
		TemplateSystem,
		Context);
	if (System == nullptr)
	{
		if (Context.HasErrors())
		{
			return FCortexNiagaraAssetUtils::ContextError(TEXT("Creating the Niagara system"), Context.Errors);
		}
		return FCortexCommandRouter::Error(CortexErrorCodes::SerializationError, TEXT("Niagara returned no system"));
	}

	TArray<FString> SavedPackages;
	if (bSave && !FCortexNiagaraAssetUtils::SaveAsset(System, SavedPackages, Error))
	{
		return Error;
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), System->GetPathName());
	if (!TemplatePath.IsEmpty())
	{
		Data->SetStringField(TEXT("template"), TemplatePath);
	}
	AddSavedPackages(Data, SavedPackages);
	Data->SetObjectField(TEXT("fingerprint"), FCortexNiagaraAssetUtils::MakeFingerprint(System));
	Data->SetNumberField(TEXT("num_emitters"), System->GetEmitterHandles().Num());
	Data->SetBoolField(TEXT("compile_requested"), System->NeedsRequestCompile());
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexNiagaraAuthorOps::AddEmitter(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	UNiagaraSystem* System = nullptr;
	FCortexCommandResult Error;
	if (!FCortexNiagaraAssetUtils::ResolveSystem(Params, AssetPath, System, Error))
	{
		return Error;
	}

	FCortexNiagaraMutationOptions Options;
	if (!FCortexNiagaraAssetUtils::PrepareMutation(System, Params, Options, Error))
	{
		return Error;
	}

	FString TemplateRequested = TEXT("Minimal");
	FString RequestedName;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("template"), TemplateRequested);
		Params->TryGetStringField(TEXT("name"), RequestedName);
	}

	UNiagaraEmitter* TemplateEmitter = nullptr;
	FString TemplatePath;
	if (!FCortexNiagaraAssetUtils::ResolveEmitterTemplate(TemplateRequested, TemplateEmitter, TemplatePath, Error))
	{
		return Error;
	}

	const FName EmitterName = RequestedName.TrimStartAndEnd().IsEmpty()
		? FName(*TemplateEmitter->GetUniqueEmitterName())
		: FName(*RequestedName);

	if (Options.bDryRun)
	{
		TSharedPtr<FJsonObject> Data = FCortexNiagaraAssetUtils::MakeMutationResponse(
			System, AssetPath, TEXT("add_emitter"), Options, false, System->GetPackage()->IsDirty(), TArray<FString>());
		TSharedPtr<FJsonObject> Planned = MakeShared<FJsonObject>();
		Planned->SetStringField(TEXT("template"), TemplatePath);
		Planned->SetStringField(TEXT("name"), EmitterName.ToString());
		Data->SetObjectField(TEXT("planned"), Planned);
		return FCortexCommandRouter::Success(Data);
	}

	if (Options.bSave && !FCortexNiagaraAssetUtils::CheckSaveReady(System, Error))
	{
		return Error;
	}

	const bool bDirtyBefore = System->GetPackage()->IsDirty();
	TArray<FString> SavedPackages;

	// Constructing the system context compiles once and reinitializes live instances, as an editor
	// edit does; this is the only place in the domain that constructs it.
	FNiagaraExternalEditContext Context(System);
	FNiagaraExt_EmitterTopology OutTopology;
	UNiagaraExternalEditUtilities::AddEmitter(TemplateEmitter, EmitterName, OutTopology, Context);
	if (Context.HasErrors())
	{
		return FCortexNiagaraAssetUtils::ContextError(TEXT("Adding the Niagara emitter"), Context.Errors);
	}

	FNiagaraEmitterHandle* NewHandle = FCortexNiagaraStackReader::FindEmitterHandle(System, OutTopology.EmitterName.ToString(), Error);
	if (NewHandle == nullptr)
	{
		return Error;
	}

	if (!SaveIfRequested(System, Options, SavedPackages, Error))
	{
		return Error;
	}

	TSharedPtr<FJsonObject> Data = FCortexNiagaraAssetUtils::MakeMutationResponse(
		System, AssetPath, TEXT("add_emitter"), Options, true, bDirtyBefore, SavedPackages);
	Data->SetObjectField(TEXT("emitter"), FCortexNiagaraStackReader::EmitterIdentityJson(System, *NewHandle));
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexNiagaraAuthorOps::AddModule(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	UNiagaraSystem* System = nullptr;
	FCortexCommandResult Error;
	if (!FCortexNiagaraAssetUtils::ResolveSystem(Params, AssetPath, System, Error))
	{
		return Error;
	}

	FCortexNiagaraMutationOptions Options;
	if (!FCortexNiagaraAssetUtils::PrepareMutation(System, Params, Options, Error))
	{
		return Error;
	}

	FString EmitterSelector;
	FString Source;
	FString Usage = TEXT("emitter_update");
	FString After;
	bool bEnabled = true;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("emitter"), EmitterSelector)
		|| !Params->TryGetStringField(TEXT("source"), Source))
	{
		return NiagaraAuthorInvalidFieldError(TEXT("emitter and source are required"));
	}
	Params->TryGetStringField(TEXT("usage"), Usage);
	Params->TryGetStringField(TEXT("after"), After);
	if (!FCortexNiagaraAssetUtils::ReadBool(Params, TEXT("enabled"), true, bEnabled, Error))
	{
		return Error;
	}

	FName ScriptName;
	if (!TryReadUsageScriptName(Usage, ScriptName, Error))
	{
		return Error;
	}

	FNiagaraEmitterHandle* Handle = FCortexNiagaraStackReader::FindEmitterHandle(System, EmitterSelector, Error);
	if (Handle == nullptr)
	{
		return Error;
	}

	UNiagaraScript* ModuleScript = nullptr;
	FString ModulePath;
	if (!FCortexNiagaraAssetUtils::ResolveModuleScript(Source, ModuleScript, ModulePath, Error))
	{
		return Error;
	}

	if (!After.TrimStartAndEnd().IsEmpty())
	{
		FName AfterScript;
		FString AfterScriptPath;
		if (!FCortexNiagaraStackReader::FindModuleNode(System, *Handle, After, AfterScript, AfterScriptPath, Error))
		{
			return Error;
		}
		if (AfterScript != ScriptName)
		{
			return FCortexCommandRouter::Error(
				CortexNiagaraErrorCodes::ModuleNotFound,
				FString::Printf(TEXT("Module '%s' is not in the %s stack"), *After, *ScriptName.ToString()));
		}
	}

	const TSharedPtr<FJsonObject>* InputsObject = nullptr;
	Params->TryGetObjectField(TEXT("inputs"), InputsObject);
	TArray<FString> InputNames;
	if (InputsObject != nullptr && InputsObject->IsValid())
	{
		for (const auto& Pair : (*InputsObject)->Values)
		{
			InputNames.Add(CortexEngineCompat::JsonKeyToString(Pair.Key));
		}
		InputNames.Sort();
	}

	if (Options.bDryRun)
	{
		FNiagaraExternalEditContext SchemaContext;
		FNiagaraExt_ModuleSchema Schema;
		UNiagaraExternalEditUtilities::GetModuleSchema(ModuleScript, Schema, SchemaContext);
		if (SchemaContext.HasErrors())
		{
			return FCortexNiagaraAssetUtils::ContextError(TEXT("Reading the Niagara module schema"), SchemaContext.Errors);
		}

		TArray<TSharedPtr<FJsonValue>> PlannedInputs;
		for (const FString& InputName : InputNames)
		{
			const FNiagaraExt_StackInputSchema* SchemaInput = Schema.Inputs.FindByPredicate(
				[&InputName](const FNiagaraExt_StackInputSchema& Candidate)
				{
					return Candidate.Name.ToString().Equals(InputName, ESearchCase::IgnoreCase);
				});
			if (SchemaInput == nullptr)
			{
				return FCortexCommandRouter::Error(
					CortexNiagaraErrorCodes::InputNotFound,
					FString::Printf(TEXT("Module '%s' has no input named '%s'"), *ModuleScript->GetName(), *InputName));
			}
			FNiagaraExt_StackInputValue IgnoredValue;
			FString BuildError;
			if (!FCortexNiagaraValue::TryBuildStackInputValue(SchemaInput->Type, (*InputsObject)->TryGetField(InputName), IgnoredValue, BuildError))
			{
				return FCortexCommandRouter::Error(CortexNiagaraErrorCodes::UnsupportedValueType, BuildError);
			}
			TSharedPtr<FJsonObject> PlannedInput = MakeShared<FJsonObject>();
			PlannedInput->SetStringField(TEXT("input"), InputName);
			PlannedInput->SetStringField(TEXT("type"), FCortexNiagaraValue::TypeName(SchemaInput->Type));
			PlannedInputs.Add(MakeShared<FJsonValueObject>(PlannedInput));
		}

		TSharedPtr<FJsonObject> Data = FCortexNiagaraAssetUtils::MakeMutationResponse(
			System, AssetPath, TEXT("add_module"), Options, false, System->GetPackage()->IsDirty(), TArray<FString>());
		TSharedPtr<FJsonObject> Planned = MakeShared<FJsonObject>();
		Planned->SetStringField(TEXT("source"), ModulePath);
		Planned->SetStringField(TEXT("script"), ScriptName.ToString());
		if (!After.IsEmpty())
		{
			Planned->SetStringField(TEXT("after"), After);
		}
		Planned->SetArrayField(TEXT("inputs"), PlannedInputs);
		Data->SetObjectField(TEXT("planned"), Planned);
		return FCortexCommandRouter::Success(Data);
	}

	if (Options.bSave && !FCortexNiagaraAssetUtils::CheckSaveReady(System, Error))
	{
		return Error;
	}

	const bool bDirtyBefore = System->GetPackage()->IsDirty();
	TArray<FString> SavedPackages;

	FNiagaraExternalEditContext Context(System);
	FNiagaraExt_StackItemReference NewModuleLocation(System, Handle->GetName(), ScriptName);
	if (!After.TrimStartAndEnd().IsEmpty())
	{
		NewModuleLocation.ModuleName = FName(*After);
	}

	FNiagaraExt_ModuleTopology ModuleTopology;
	UNiagaraExternalEditUtilities::AddModule(NewModuleLocation, ModuleScript, ModuleTopology, Context);
	if (Context.HasErrors())
	{
		return FCortexNiagaraAssetUtils::ContextError(TEXT("Adding the Niagara module"), Context.Errors);
	}
	if (ModuleTopology.ModuleName.IsNone())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::VerificationFailed, TEXT("The module was not added to the stack"));
	}

	TArray<TSharedPtr<FJsonValue>> AppliedInputs;
	for (const FString& InputName : InputNames)
	{
		FNiagaraTypeDefinition InputType;
		FString InputMode;
		bool bStaticSwitch = false;
		FCortexCommandResult InputStateError;
		if (!FCortexNiagaraStackReader::ReadInputState(
			System, *Handle, ScriptName, ModuleTopology.ModuleName, InputName, InputType, InputMode, bStaticSwitch, InputStateError))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetBoolField(TEXT("changed"), true);
			Details->SetObjectField(TEXT("current_fingerprint"), FCortexNiagaraAssetUtils::MakeFingerprint(System));
			Details->SetArrayField(TEXT("applied_inputs"), AppliedInputs);
			return FCortexCommandRouter::Error(
				CortexNiagaraErrorCodes::InputNotFound,
				FString::Printf(TEXT("Module '%s' has no input named '%s'; the module stays in the stack"),
					*ModuleTopology.ModuleName.ToString(), *InputName),
				Details);
		}

		FString ErrorCode;
		FString ErrorMessage;
		if (!WriteModuleInput(
			System, Handle->GetName(), ScriptName, ModuleTopology.ModuleName,
			InputName, InputType, (*InputsObject)->TryGetField(InputName),
			Context, ErrorCode, ErrorMessage))
		{
			if (Context.HasErrors())
			{
				return FCortexNiagaraAssetUtils::ContextError(TEXT("Setting the Niagara module input"), Context.Errors);
			}
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetBoolField(TEXT("changed"), true);
			Details->SetObjectField(TEXT("current_fingerprint"), FCortexNiagaraAssetUtils::MakeFingerprint(System));
			Details->SetArrayField(TEXT("applied_inputs"), AppliedInputs);
			return FCortexCommandRouter::Error(ErrorCode, ErrorMessage, Details);
		}

		TSharedPtr<FJsonObject> Applied = MakeShared<FJsonObject>();
		Applied->SetStringField(TEXT("input"), InputName);
		Applied->SetStringField(TEXT("type"), FCortexNiagaraValue::TypeName(InputType));
		AppliedInputs.Add(MakeShared<FJsonValueObject>(Applied));
	}

	if (!bEnabled)
	{
		FNiagaraExt_StackItemReference ModuleRef(System, Handle->GetName(), ScriptName);
		ModuleRef.ModuleName = ModuleTopology.ModuleName;
		UNiagaraExternalEditUtilities::SetModuleEnabled(ModuleRef, false, Context);
		if (Context.HasErrors())
		{
			return FCortexNiagaraAssetUtils::ContextError(TEXT("Disabling the Niagara module"), Context.Errors);
		}
	}

	if (!SaveIfRequested(System, Options, SavedPackages, Error))
	{
		return Error;
	}

	TSharedPtr<FJsonObject> Data = FCortexNiagaraAssetUtils::MakeMutationResponse(
		System, AssetPath, TEXT("add_module"), Options, true, bDirtyBefore, SavedPackages);
	TSharedPtr<FJsonObject> ModuleJson = MakeShared<FJsonObject>();
	ModuleJson->SetStringField(TEXT("name"), ModuleTopology.ModuleName.ToString());
	ModuleJson->SetStringField(TEXT("script"), ScriptName.ToString());
	ModuleJson->SetBoolField(TEXT("enabled"), bEnabled);
	if (ModuleTopology.ModuleScript != nullptr)
	{
		ModuleJson->SetStringField(TEXT("script_path"), ModuleTopology.ModuleScript->GetPathName());
	}
	Data->SetObjectField(TEXT("module"), ModuleJson);
	Data->SetArrayField(TEXT("applied_inputs"), AppliedInputs);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexNiagaraAuthorOps::SetModuleInput(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	UNiagaraSystem* System = nullptr;
	FCortexCommandResult Error;
	if (!FCortexNiagaraAssetUtils::ResolveSystem(Params, AssetPath, System, Error))
	{
		return Error;
	}

	FCortexNiagaraMutationOptions Options;
	if (!FCortexNiagaraAssetUtils::PrepareMutation(System, Params, Options, Error))
	{
		return Error;
	}

	FString EmitterSelector;
	FString ModuleName;
	FString InputName;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("emitter"), EmitterSelector)
		|| !Params->TryGetStringField(TEXT("module"), ModuleName)
		|| !Params->TryGetStringField(TEXT("input"), InputName))
	{
		return NiagaraAuthorInvalidFieldError(TEXT("emitter, module and input are required"));
	}
	const TSharedPtr<FJsonValue> RequestedValue = Params->TryGetField(TEXT("value"));
	if (!RequestedValue.IsValid())
	{
		return NiagaraAuthorInvalidFieldError(TEXT("Missing required param: value"));
	}

	FNiagaraEmitterHandle* Handle = FCortexNiagaraStackReader::FindEmitterHandle(System, EmitterSelector, Error);
	if (Handle == nullptr)
	{
		return Error;
	}

	FName ScriptName;
	FString ModuleScriptPath;
	if (!FCortexNiagaraStackReader::FindModuleNode(System, *Handle, ModuleName, ScriptName, ModuleScriptPath, Error))
	{
		return Error;
	}

	FNiagaraTypeDefinition InputType;
	FString InputMode;
	bool bStaticSwitch = false;
	if (!FCortexNiagaraStackReader::ReadInputState(
		System, *Handle, ScriptName, FName(*ModuleName), InputName, InputType, InputMode, bStaticSwitch, Error))
	{
		return Error;
	}

	if (InputMode == TEXT("linked") || InputMode == TEXT("expression") || InputMode == TEXT("data") || InputMode == TEXT("dynamic"))
	{
		return FCortexCommandRouter::Error(
			CortexNiagaraErrorCodes::InputNotLocal,
			FString::Printf(TEXT("Module input '%s' is %s, not a local value"), *InputName, *InputMode));
	}

	FNiagaraExt_StackInputValue IgnoredValue;
	FString BuildError;
	if (!FCortexNiagaraValue::TryBuildStackInputValue(InputType, RequestedValue, IgnoredValue, BuildError))
	{
		return FCortexCommandRouter::Error(CortexNiagaraErrorCodes::UnsupportedValueType, BuildError);
	}

	if (Options.bDryRun)
	{
		TSharedPtr<FJsonObject> Data = FCortexNiagaraAssetUtils::MakeMutationResponse(
			System, AssetPath, TEXT("set_module_input"), Options, false, System->GetPackage()->IsDirty(), TArray<FString>());
		TSharedPtr<FJsonObject> Planned = MakeShared<FJsonObject>();
		Planned->SetStringField(TEXT("module"), ModuleName);
		Planned->SetStringField(TEXT("input"), InputName);
		Planned->SetStringField(TEXT("type"), FCortexNiagaraValue::TypeName(InputType));
		Planned->SetStringField(TEXT("mode"), InputMode);
		Planned->SetField(TEXT("value"), RequestedValue);
		Data->SetObjectField(TEXT("planned"), Planned);
		return FCortexCommandRouter::Success(Data);
	}

	if (Options.bSave && !FCortexNiagaraAssetUtils::CheckSaveReady(System, Error))
	{
		return Error;
	}

	const bool bDirtyBefore = System->GetPackage()->IsDirty();
	TArray<FString> SavedPackages;

	FNiagaraExternalEditContext Context(System);
	FString WriteErrorCode;
	FString WriteErrorMessage;
	if (!WriteModuleInput(
		System, Handle->GetName(), ScriptName, FName(*ModuleName), InputName, InputType,
		RequestedValue, Context, WriteErrorCode, WriteErrorMessage))
	{
		if (Context.HasErrors())
		{
			return FCortexNiagaraAssetUtils::ContextError(TEXT("Setting the Niagara module input"), Context.Errors);
		}
		return FCortexCommandRouter::Error(WriteErrorCode, WriteErrorMessage);
	}

	if (!SaveIfRequested(System, Options, SavedPackages, Error))
	{
		return Error;
	}

	TSharedPtr<FJsonObject> Data = FCortexNiagaraAssetUtils::MakeMutationResponse(
		System, AssetPath, TEXT("set_module_input"), Options, true, bDirtyBefore, SavedPackages);
	TSharedPtr<FJsonObject> ModuleJson = MakeShared<FJsonObject>();
	ModuleJson->SetStringField(TEXT("name"), ModuleName);
	Data->SetObjectField(TEXT("module"), ModuleJson);
	TSharedPtr<FJsonObject> InputJson = MakeShared<FJsonObject>();
	InputJson->SetStringField(TEXT("name"), InputName);
	InputJson->SetStringField(TEXT("type"), FCortexNiagaraValue::TypeName(InputType));
	InputJson->SetStringField(TEXT("mode"), TEXT("local"));
	InputJson->SetField(TEXT("value"), RequestedValue);
	Data->SetObjectField(TEXT("input"), InputJson);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexNiagaraAuthorOps::SetUserParameter(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	UNiagaraSystem* System = nullptr;
	FCortexCommandResult Error;
	if (!FCortexNiagaraAssetUtils::ResolveSystem(Params, AssetPath, System, Error))
	{
		return Error;
	}

	FCortexNiagaraMutationOptions Options;
	if (!FCortexNiagaraAssetUtils::PrepareMutation(System, Params, Options, Error))
	{
		return Error;
	}

	FString RequestedName;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("name"), RequestedName))
	{
		return NiagaraAuthorInvalidFieldError(TEXT("Missing required param: name"));
	}
	const TSharedPtr<FJsonValue> RequestedValue = Params->TryGetField(TEXT("value"));
	if (!RequestedValue.IsValid())
	{
		return NiagaraAuthorInvalidFieldError(TEXT("Missing required param: value"));
	}

	const FString Normalized = FCortexNiagaraComponentAccess::NormalizeUserParameterName(RequestedName);

	FNiagaraExternalEditContext Context;
	FNiagaraExt_UserVariables Variables;
	UNiagaraExternalEditUtilities::GetUserVariables(System, Variables, Context);
	if (Context.HasErrors())
	{
		return FCortexNiagaraAssetUtils::ContextError(TEXT("Reading the Niagara user parameters"), Context.Errors);
	}

	const FNiagaraExt_UserVariable* Parameter = Variables.UserVariables.FindByPredicate(
		[Normalized](const FNiagaraExt_UserVariable& Candidate)
		{
			return Candidate.Name.ToString().Equals(Normalized, ESearchCase::IgnoreCase);
		});
	if (Parameter == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexNiagaraErrorCodes::InputNotFound,
			FString::Printf(TEXT("User parameter '%s' was not found on %s"), *Normalized, *System->GetName()));
	}

	FNiagaraExt_VariableValue Value;
	FString BuildError;
	if (!FCortexNiagaraValue::TryBuildVariableValue(Parameter->Type, RequestedValue, Value, BuildError))
	{
		return FCortexCommandRouter::Error(CortexNiagaraErrorCodes::UnsupportedValueType, BuildError);
	}

	if (Options.bDryRun)
	{
		TSharedPtr<FJsonObject> Data = FCortexNiagaraAssetUtils::MakeMutationResponse(
			System, AssetPath, TEXT("set_user_parameter"), Options, false, System->GetPackage()->IsDirty(), TArray<FString>());
		TSharedPtr<FJsonObject> Planned = MakeShared<FJsonObject>();
		Planned->SetStringField(TEXT("name"), Parameter->Name.ToString());
		Planned->SetStringField(TEXT("type"), FCortexNiagaraValue::TypeName(Parameter->Type));
		Planned->SetField(TEXT("value"), RequestedValue);
		Data->SetObjectField(TEXT("planned"), Planned);
		return FCortexCommandRouter::Success(Data);
	}

	if (Options.bSave && !FCortexNiagaraAssetUtils::CheckSaveReady(System, Error))
	{
		return Error;
	}

	const bool bDirtyBefore = System->GetPackage()->IsDirty();
	TArray<FString> SavedPackages;

	FNiagaraExt_UserVariable Variable;
	Variable.Name = Parameter->Name;
	Variable.Type = Parameter->Type;
	Variable.DefaultValue = Value;
	Variable.Description = Parameter->Description;

	UNiagaraExternalEditUtilities::AddUserVariable(System, Variable, Context);
	if (Context.HasErrors())
	{
		return FCortexNiagaraAssetUtils::ContextError(TEXT("Setting the Niagara user parameter"), Context.Errors);
	}

	FNiagaraExternalEditContext ReadContext;
	FNiagaraExt_UserVariables ReadVariables;
	UNiagaraExternalEditUtilities::GetUserVariables(System, ReadVariables, ReadContext);
	if (ReadContext.HasErrors())
	{
		return FCortexNiagaraAssetUtils::ContextError(TEXT("Verifying the Niagara user parameter"), ReadContext.Errors);
	}
	const FNiagaraExt_UserVariable* Readback = ReadVariables.UserVariables.FindByPredicate(
		[Normalized](const FNiagaraExt_UserVariable& Candidate)
		{
			return Candidate.Name.ToString().Equals(Normalized, ESearchCase::IgnoreCase);
		});
	if (Readback == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::VerificationFailed, TEXT("The user parameter disappeared after the write"));
	}
	const TSharedPtr<FJsonValue> ReadValue = FCortexNiagaraStackReader::VariableValueToJson(Readback->Type, Readback->DefaultValue);
	const TSharedPtr<FJsonValue> WrittenValue = FCortexNiagaraStackReader::VariableValueToJson(Parameter->Type, Value);
	if (!ValuesApproximatelyEqual(WrittenValue, ReadValue))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::VerificationFailed, TEXT("The user parameter readback does not match the written value"));
	}

	if (!SaveIfRequested(System, Options, SavedPackages, Error))
	{
		return Error;
	}

	TSharedPtr<FJsonObject> Data = FCortexNiagaraAssetUtils::MakeMutationResponse(
		System, AssetPath, TEXT("set_user_parameter"), Options, true, bDirtyBefore, SavedPackages);
	TSharedPtr<FJsonObject> ParameterJson = MakeShared<FJsonObject>();
	ParameterJson->SetStringField(TEXT("name"), Parameter->Name.ToString());
	ParameterJson->SetStringField(TEXT("type"), FCortexNiagaraValue::TypeName(Parameter->Type));
	if (ReadValue.IsValid())
	{
		ParameterJson->SetField(TEXT("value"), ReadValue);
	}
	Data->SetObjectField(TEXT("parameter"), ParameterJson);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexNiagaraAuthorOps::Compile(
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	FString AssetPath;
	UNiagaraSystem* System = nullptr;
	FCortexCommandResult Error;
	if (!FCortexNiagaraAssetUtils::ResolveSystem(Params, AssetPath, System, Error))
	{
		return Error;
	}

	bool bWait = true;
	bool bForce = false;
	int32 EventLimit = 100;
	FCortexNiagaraReadLimits Limits;
	if (!FCortexNiagaraAssetUtils::ReadBool(Params, TEXT("wait"), true, bWait, Error)
		|| !FCortexNiagaraAssetUtils::ReadBool(Params, TEXT("force"), false, bForce, Error)
		|| !FCortexNiagaraAssetUtils::ReadLimit(Params, TEXT("event_limit"), 100, 1, 500, EventLimit, Error))
	{
		return Error;
	}

	double TimeoutSeconds = 60.0;
	if (Params.IsValid() && Params->HasField(TEXT("timeout_seconds")))
	{
		// A numeric string would make the editor wait longer than the Python router's window.
		if (!Params->HasTypedField<EJson::Number>(TEXT("timeout_seconds"))
			|| !Params->TryGetNumberField(TEXT("timeout_seconds"), TimeoutSeconds) || !FMath::IsFinite(TimeoutSeconds)
			|| TimeoutSeconds <= 0.0 || TimeoutSeconds > 600.0)
		{
			return NiagaraAuthorInvalidFieldError(TEXT("timeout_seconds must be a number greater than 0 and at most 600"));
		}
	}

	FString Severity = TEXT("all");
	if (Params.IsValid() && Params->HasField(TEXT("severity")))
	{
		if (!Params->TryGetStringField(TEXT("severity"), Severity))
		{
			return NiagaraAuthorInvalidFieldError(TEXT("severity must be a string"));
		}
	}
	Severity = Severity.ToLower();
	Limits.EventLimit = EventLimit;
	Limits.bLog = true;
	if (Severity == TEXT("error"))
	{
		Limits.bWarnings = false;
		Limits.bLog = false;
	}
	else if (Severity == TEXT("warning"))
	{
		Limits.bErrors = false;
		Limits.bLog = false;
	}
	else if (Severity != TEXT("all"))
	{
		return NiagaraAuthorInvalidFieldError(TEXT("severity accepts error, warning or all"));
	}

	const bool bRequested = System->RequestCompile(bForce);
	if (!bWait || (!bRequested && !System->HasOutstandingCompilationRequests(true)))
	{
		TSharedPtr<FCompilePollState> State = MakeShared<FCompilePollState>();
		State->System = System;
		State->AssetPath = AssetPath;
		State->Limits = Limits;
		State->bRequested = bRequested;
		return BuildCompileResult(System, State, !System->HasOutstandingCompilationRequests(true), false, 0.0);
	}

	if (!DeferredCallback)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("compile with wait=true requires a deferred callback"));
	}

	TSharedPtr<FCompilePollState> State = MakeShared<FCompilePollState>();
	State->System = System;
	State->AssetPath = AssetPath;
	State->TimeoutSeconds = TimeoutSeconds;
	State->Limits = Limits;
	State->bRequested = bRequested;
	State->StartSeconds = FPlatformTime::Seconds();

	FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateLambda(
			[State, Callback = MoveTemp(DeferredCallback)](float DeltaTime) mutable
			{
				(void)DeltaTime;
				UNiagaraSystem* PolledSystem = State->System.Get();
				if (PolledSystem == nullptr)
				{
					Callback(FCortexCommandRouter::Error(
						CortexErrorCodes::InvalidOperation,
						TEXT("The Niagara system was unloaded while waiting for its compile")));
					return false;
				}

				// Applies finished compiles and flushes a pending request; its return value is
				// "just completed", so completion is decided by HasOutstandingCompilationRequests.
				PolledSystem->PollForCompilationComplete(true);

				const double Elapsed = FPlatformTime::Seconds() - State->StartSeconds;
				const bool bOutstanding = PolledSystem->HasOutstandingCompilationRequests(true);
				if (bOutstanding && Elapsed < State->TimeoutSeconds)
				{
					return true;
				}

				Callback(BuildCompileResult(PolledSystem, State, !bOutstanding, bOutstanding, Elapsed));
				return false;
			}),
		0.1f);

	FCortexCommandResult Deferred;
	Deferred.bIsDeferred = true;
	Deferred.DeferredTimeoutSeconds = TimeoutSeconds + 5.0;
	return Deferred;
}

FCortexCommandResult FCortexNiagaraAuthorOps::SetComponentVar(const TSharedPtr<FJsonObject>& Params)
{
	UWorld* World = nullptr;
	AActor* Actor = nullptr;
	FCortexCommandResult Error;
	if (!FCortexNiagaraComponentAccess::ResolveWorldAndActor(Params, World, Actor, Error))
	{
		return Error;
	}

	FString ComponentSelector;
	FString RequestedName;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("name"), RequestedName))
	{
		return NiagaraAuthorInvalidFieldError(TEXT("Missing required param: name"));
	}
	Params->TryGetStringField(TEXT("component"), ComponentSelector);
	const TSharedPtr<FJsonValue> RequestedValue = Params->TryGetField(TEXT("value"));
	if (!RequestedValue.IsValid())
	{
		return NiagaraAuthorInvalidFieldError(TEXT("Missing required param: value"));
	}
	bool bRestart = false;
	if (!FCortexNiagaraAssetUtils::ReadBool(Params, TEXT("restart"), false, bRestart, Error))
	{
		return Error;
	}

	UNiagaraComponent* Component = FCortexNiagaraComponentAccess::FindComponent(Actor, ComponentSelector, Error);
	if (Component == nullptr)
	{
		return Error;
	}

	UNiagaraSystem* System = Component->GetAsset();
	if (System == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, TEXT("The Niagara component has no system asset assigned"));
	}

	const FString Normalized = FCortexNiagaraComponentAccess::NormalizeUserParameterName(RequestedName);

	FNiagaraExternalEditContext Context;
	FNiagaraExt_UserVariables Variables;
	UNiagaraExternalEditUtilities::GetUserVariables(System, Variables, Context);
	if (Context.HasErrors())
	{
		return FCortexNiagaraAssetUtils::ContextError(TEXT("Reading the Niagara user parameters"), Context.Errors);
	}

	const FNiagaraExt_UserVariable* Parameter = Variables.UserVariables.FindByPredicate(
		[Normalized](const FNiagaraExt_UserVariable& Candidate)
		{
			return Candidate.Name.ToString().Equals(Normalized, ESearchCase::IgnoreCase);
		});
	if (Parameter == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexNiagaraErrorCodes::InputNotFound,
			FString::Printf(TEXT("User parameter '%s' was not found on %s"), *Normalized, *System->GetName()));
	}

	if (Parameter->Type.IsDataInterface() || Parameter->Type.IsUObject())
	{
		return FCortexCommandRouter::Error(
			CortexNiagaraErrorCodes::UnsupportedValueType,
			FString::Printf(TEXT("User parameter '%s' is a %s; object and data interface overrides are not supported"),
				*Normalized, *FCortexNiagaraValue::TypeName(Parameter->Type)));
	}

	FNiagaraExt_VariableValue ParsedValue;
	FString BuildError;
	if (!FCortexNiagaraValue::TryBuildVariableValue(Parameter->Type, RequestedValue, ParsedValue, BuildError))
	{
		return FCortexCommandRouter::Error(CortexNiagaraErrorCodes::UnsupportedValueType, BuildError);
	}

	// The component's typed setters store a Position override as a 24-byte FVector; a raw
	// FNiagaraPosition variant would be read back at the wrong width. Validate the payload before
	// opening the editor transaction so a rejected value cannot leave an empty undo entry.
	const bool bPosition = Parameter->Type == FNiagaraTypeDefinition::GetPositionDef();
	FVector PositionValue = FVector::ZeroVector;
	FNiagaraVariant Variant;
	if (bPosition)
	{
		const FNiagaraPosition* Position = ParsedValue.GetPtr<FNiagaraPosition>();
		if (Position == nullptr)
		{
			return FCortexCommandRouter::Error(CortexNiagaraErrorCodes::UnsupportedValueType, BuildError);
		}
		PositionValue = FVector(*Position);
	}
	else if (Parameter->Type.IsEnum())
	{
		const FNiagaraExt_VariableValue_Enum* EnumValue = ParsedValue.GetPtr<FNiagaraExt_VariableValue_Enum>();
		if (EnumValue == nullptr || EnumValue->Enum == nullptr)
		{
			return FCortexCommandRouter::Error(CortexNiagaraErrorCodes::UnsupportedValueType, TEXT("The enum value could not be resolved"));
		}
		const int32 RawValue = static_cast<int32>(EnumValue->Enum->GetValueByName(EnumValue->EnumName));
		Variant.SetBytes(reinterpret_cast<const uint8*>(&RawValue), sizeof(RawValue));
	}
	else
	{
		const UScriptStruct* Struct = ParsedValue.GetScriptStruct();
		if (Struct == nullptr || ParsedValue.GetMemory() == nullptr)
		{
			return FCortexCommandRouter::Error(CortexNiagaraErrorCodes::UnsupportedValueType, BuildError);
		}
		Variant.SetBytes(ParsedValue.GetMemory(), Struct->GetStructureSize());
	}

	// An editor-world write authors the level instance override, so it is one undoable transaction.
	const bool bEditorWorld = World->WorldType != EWorldType::PIE;
	TUniquePtr<FScopedTransaction> Transaction;
	if (bEditorWorld)
	{
		Transaction = MakeUnique<FScopedTransaction>(FText::FromString(TEXT("Cortex: Set Niagara Component Variable")));
		Component->Modify();
	}

	const FNiagaraVariableBase Variable(Parameter->Type, Parameter->Name);
	const TSharedPtr<FJsonValue> PreviousValue = ReadAuthoredOverride(Component, Parameter->Type, Parameter->Name);
	if (bPosition)
	{
		Component->SetVariablePosition(Parameter->Name, PositionValue);
	}
	else
	{
		Component->SetVariable_InternalUseOnly(Variable, Variant);
	}

	if (bRestart)
	{
		Component->ReinitializeSystem();
	}

	const TSharedPtr<FJsonValue> ReadValue = ReadAuthoredOverride(Component, Parameter->Type, Parameter->Name);
	const TSharedPtr<FJsonValue> CurrentValue = FCortexNiagaraValue::VariantToJson(
		Parameter->Type, Component->GetCurrentParameterValue(Variable));

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("actor"), Actor->GetActorLabel().IsEmpty() ? Actor->GetName() : Actor->GetActorLabel());
	Data->SetStringField(TEXT("component"), Component->GetName());
	Data->SetStringField(TEXT("asset_path"), System->GetPathName());
	Data->SetStringField(TEXT("world"), World == FCortexPIEUtils::GetPIEWorld() ? TEXT("pie") : TEXT("editor"));
	Data->SetStringField(TEXT("name"), Parameter->Name.ToString());
	Data->SetStringField(TEXT("type"), FCortexNiagaraValue::TypeName(Parameter->Type));
	if (PreviousValue.IsValid())
	{
		Data->SetField(TEXT("previous_value"), PreviousValue);
	}
	if (ReadValue.IsValid())
	{
		Data->SetField(TEXT("value"), ReadValue);
	}
	if (CurrentValue.IsValid())
	{
		Data->SetField(TEXT("current_value"), CurrentValue);
	}
	Data->SetBoolField(TEXT("override_set"), Component->HasParameterOverride(Variable));
	Data->SetBoolField(TEXT("restarted"), bRestart);
	return FCortexCommandRouter::Success(Data);
}
