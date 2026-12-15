#include "Operations/CortexNiagaraReadOps.h"

#include "AssetRegistry/AssetRegistryHelpers.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexCommandRouter.h"
#include "CortexNiagaraErrorCodes.h"
#include "CortexPIEUtils.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "NiagaraComponent.h"
#include "NiagaraEffectType.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraSystem.h"
#include "NiagaraVariant.h"
#include "Operations/CortexNiagaraAssetUtils.h"
#include "Operations/CortexNiagaraComponentAccess.h"
#include "Operations/CortexNiagaraStackReader.h"
#include "Operations/CortexNiagaraValue.h"
#include "UObject/Package.h"

namespace
{
	FCortexCommandResult NiagaraReadInvalidFieldError(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
	}

	bool ReadIncludeSections(
		const TSharedPtr<FJsonObject>& Params,
		TSet<FString>& OutSections,
		FCortexCommandResult& OutError)
	{
		static const TArray<FString> AllSections = {
			TEXT("emitters"), TEXT("stacks"), TEXT("user_params"), TEXT("bounds"), TEXT("compile")
		};
		static const TArray<FString> DefaultSections = {
			TEXT("emitters"), TEXT("user_params"), TEXT("bounds"), TEXT("compile")
		};

		if (!Params.IsValid() || !Params->HasField(TEXT("include")))
		{
			for (const FString& Section : DefaultSections)
			{
				OutSections.Add(Section);
			}
			return true;
		}

		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Params->TryGetArrayField(TEXT("include"), Values) || Values == nullptr)
		{
			OutError = NiagaraReadInvalidFieldError(TEXT("include must be an array of section names"));
			return false;
		}

		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			FString Section;
			if (!Value.IsValid() || !Value->TryGetString(Section) || !AllSections.Contains(Section))
			{
				OutError = NiagaraReadInvalidFieldError(FString::Printf(
					TEXT("include accepts only emitters, stacks, user_params, bounds, compile; got %s"),
					Value.IsValid() && Value->Type == EJson::String ? *Value->AsString() : TEXT("a non-string entry")));
				return false;
			}
			OutSections.Add(Section);
		}
		return true;
	}

	void ReadCompileState(UNiagaraSystem* System, FNiagaraExt_SystemCompileState& OutState)
	{
		FNiagaraExternalEditContext Context;
		UNiagaraExternalEditUtilities::GetSystemCompileState(System, OutState, Context);
	}
} // namespace

FCortexCommandResult FCortexNiagaraReadOps::ListSystems(const TSharedPtr<FJsonObject>& Params)
{
	int32 Limit = 50;
	FCortexCommandResult Error;
	if (!FCortexNiagaraAssetUtils::ReadLimit(Params, TEXT("limit"), 50, 1, 200, Limit, Error))
	{
		return Error;
	}

	FString PathFilter;
	FString Query;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("path_filter"), PathFilter);
		Params->TryGetStringField(TEXT("query"), Query);
	}

	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	FARFilter Filter;
	Filter.ClassPaths.Add(UNiagaraSystem::StaticClass()->GetClassPathName());
	Filter.bRecursivePaths = true;
	if (!PathFilter.TrimStartAndEnd().IsEmpty())
	{
		Filter.PackagePaths.Add(FName(*PathFilter.TrimStartAndEnd()));
	}

	TArray<FAssetData> Assets;
	Registry.GetAssets(Filter, Assets);

	TArray<FAssetData> Matched;
	for (const FAssetData& Asset : Assets)
	{
		const FString Path = Asset.GetSoftObjectPath().ToString();
		if (!Query.IsEmpty() && !Path.Contains(Query, ESearchCase::IgnoreCase))
		{
			continue;
		}
		Matched.Add(Asset);
	}

	Matched.Sort([](const FAssetData& A, const FAssetData& B)
	{
		return A.GetSoftObjectPath().ToString() < B.GetSoftObjectPath().ToString();
	});

	TArray<TSharedPtr<FJsonValue>> Systems;
	const int32 Count = FMath::Min(Matched.Num(), Limit);
	Systems.Reserve(Count);
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const FAssetData& Asset = Matched[Index];
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("asset_path"), Asset.GetSoftObjectPath().ToString());

		FString EmitterCount;
		if (Asset.GetTagValue(FName(TEXT("NumEmitters")), EmitterCount) && !EmitterCount.IsEmpty())
		{
			Entry->SetStringField(TEXT("num_emitters"), EmitterCount);
		}
		Systems.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("systems"), Systems);
	Data->SetNumberField(TEXT("count"), Count);
	Data->SetNumberField(TEXT("total"), Matched.Num());
	Data->SetBoolField(TEXT("truncated"), Matched.Num() > Count);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexNiagaraReadOps::GetSystem(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	UNiagaraSystem* System = nullptr;
	FCortexCommandResult Error;
	if (!FCortexNiagaraAssetUtils::ResolveSystem(Params, AssetPath, System, Error))
	{
		return Error;
	}

	TSet<FString> Sections;
	if (!ReadIncludeSections(Params, Sections, Error))
	{
		return Error;
	}

	int32 EmitterLimit = 50;
	int32 ModuleLimit = 100;
	int32 InputLimit = 64;
	int32 ParamLimit = 200;
	if (!FCortexNiagaraAssetUtils::ReadLimit(Params, TEXT("emitter_limit"), 50, 1, 200, EmitterLimit, Error)
		|| !FCortexNiagaraAssetUtils::ReadLimit(Params, TEXT("module_limit"), 100, 1, 300, ModuleLimit, Error)
		|| !FCortexNiagaraAssetUtils::ReadLimit(Params, TEXT("input_limit"), 64, 1, 200, InputLimit, Error)
		|| !FCortexNiagaraAssetUtils::ReadLimit(Params, TEXT("param_limit"), 200, 1, 500, ParamLimit, Error))
	{
		return Error;
	}

	FNiagaraExt_SystemCompileState State;
	ReadCompileState(System, State);

	FCortexNiagaraReadLimits Limits;
	Limits.ModuleLimit = ModuleLimit;
	Limits.InputLimit = InputLimit;

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetStringField(TEXT("package"), System->GetPackage() != nullptr ? System->GetPackage()->GetName() : FString());
	Data->SetObjectField(TEXT("fingerprint"), FCortexNiagaraAssetUtils::MakeFingerprint(System));
	Data->SetNumberField(TEXT("num_emitters"), System->GetEmitterHandles().Num());

	bool bTruncated = false;
	TArray<TSharedPtr<FJsonValue>> Emitters;
	const int32 EmitterCount = FMath::Min(System->GetEmitterHandles().Num(), EmitterLimit);
	bTruncated |= System->GetEmitterHandles().Num() > EmitterCount;

	if (Sections.Contains(TEXT("emitters")) || Sections.Contains(TEXT("stacks")))
	{
		for (int32 Index = 0; Index < EmitterCount; ++Index)
		{
			const FNiagaraEmitterHandle& Handle = System->GetEmitterHandles()[Index];
			TSharedPtr<FJsonObject> Emitter = FCortexNiagaraStackReader::EmitterIdentityJson(System, Handle);
			if (Sections.Contains(TEXT("stacks")))
			{
				Emitter->SetArrayField(TEXT("stacks"), FCortexNiagaraStackReader::EmitterStacksToJson(
					System, Handle, &State, Limits, bTruncated));
			}
			Emitters.Add(MakeShared<FJsonValueObject>(Emitter));
		}
		Data->SetArrayField(TEXT("emitters"), Emitters);
	}

	if (Sections.Contains(TEXT("user_params")))
	{
		TArray<TSharedPtr<FJsonValue>> UserParameters;
		bool bParamsTruncated = false;
		if (!FCortexNiagaraStackReader::UserVariablesToJson(System, ParamLimit, UserParameters, bParamsTruncated, Error))
		{
			return Error;
		}
		Data->SetArrayField(TEXT("user_params"), UserParameters);
		bTruncated |= bParamsTruncated;
	}

	if (Sections.Contains(TEXT("bounds")))
	{
		const FBox Bounds = System->GetFixedBounds();
		TArray<TSharedPtr<FJsonValue>> Center = {
			MakeShared<FJsonValueNumber>(Bounds.GetCenter().X),
			MakeShared<FJsonValueNumber>(Bounds.GetCenter().Y),
			MakeShared<FJsonValueNumber>(Bounds.GetCenter().Z)
		};
		TArray<TSharedPtr<FJsonValue>> Extent = {
			MakeShared<FJsonValueNumber>(Bounds.GetExtent().X),
			MakeShared<FJsonValueNumber>(Bounds.GetExtent().Y),
			MakeShared<FJsonValueNumber>(Bounds.GetExtent().Z)
		};
		TSharedPtr<FJsonObject> BoundsJson = MakeShared<FJsonObject>();
		BoundsJson->SetBoolField(TEXT("enabled"), System->bFixedBounds != 0);
		BoundsJson->SetArrayField(TEXT("center"), Center);
		BoundsJson->SetArrayField(TEXT("extent"), Extent);
		Data->SetObjectField(TEXT("bounds"), BoundsJson);
		Data->SetNumberField(TEXT("warmup_time"), System->GetWarmupTime());
		if (const UNiagaraEffectType* EffectType = System->GetEffectType())
		{
			Data->SetStringField(TEXT("effect_type"), EffectType->GetName());
		}
	}

	if (Sections.Contains(TEXT("compile")))
	{
		TSharedPtr<FJsonObject> Compile = FCortexNiagaraStackReader::CompileSummaryToJson(State);
		Compile->SetBoolField(TEXT("requested"), System->NeedsRequestCompile());
		Data->SetObjectField(TEXT("compile"), Compile);
	}

	Data->SetBoolField(TEXT("truncated"), bTruncated);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexNiagaraReadOps::GetEmitter(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	UNiagaraSystem* System = nullptr;
	FCortexCommandResult Error;
	if (!FCortexNiagaraAssetUtils::ResolveSystem(Params, AssetPath, System, Error))
	{
		return Error;
	}

	FString EmitterSelector;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("emitter"), EmitterSelector))
	{
		return NiagaraReadInvalidFieldError(TEXT("Missing required param: emitter"));
	}

	FNiagaraEmitterHandle* Handle = FCortexNiagaraStackReader::FindEmitterHandle(System, EmitterSelector, Error);
	if (Handle == nullptr)
	{
		return Error;
	}

	int32 ModuleLimit = 100;
	int32 InputLimit = 64;
	if (!FCortexNiagaraAssetUtils::ReadLimit(Params, TEXT("module_limit"), 100, 1, 300, ModuleLimit, Error)
		|| !FCortexNiagaraAssetUtils::ReadLimit(Params, TEXT("input_limit"), 64, 1, 200, InputLimit, Error))
	{
		return Error;
	}

	FString UsageFilter;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("usage"), UsageFilter);
	}
	UsageFilter = UsageFilter.ToLower();
	if (!UsageFilter.IsEmpty()
		&& UsageFilter != TEXT("emitter_spawn") && UsageFilter != TEXT("emitter_update")
		&& UsageFilter != TEXT("particle_spawn") && UsageFilter != TEXT("particle_update"))
	{
		return NiagaraReadInvalidFieldError(TEXT("usage accepts emitter_spawn, emitter_update, particle_spawn or particle_update"));
	}

	FNiagaraExt_SystemCompileState State;
	ReadCompileState(System, State);

	FCortexNiagaraReadLimits Limits;
	Limits.ModuleLimit = ModuleLimit;
	Limits.InputLimit = InputLimit;

	bool bTruncated = false;
	TArray<TSharedPtr<FJsonValue>> Stacks = FCortexNiagaraStackReader::EmitterStacksToJson(
		System, *Handle, &State, Limits, bTruncated);

	if (!UsageFilter.IsEmpty())
	{
		TArray<TSharedPtr<FJsonValue>> Filtered;
		for (const TSharedPtr<FJsonValue>& StackValue : Stacks)
		{
			if (!StackValue.IsValid() || StackValue->Type != EJson::Object)
			{
				continue;
			}
			TSharedPtr<FJsonObject> Stack = StackValue->AsObject();
			FString ScriptName;
			Stack->TryGetStringField(TEXT("script"), ScriptName);
			const TCHAR* CommandUsage = FCortexNiagaraStackReader::StackScriptName(FName(*ScriptName));
			if (CommandUsage != nullptr && UsageFilter == CommandUsage)
			{
				Filtered.Add(StackValue);
			}
		}
		Stacks = MoveTemp(Filtered);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetObjectField(TEXT("emitter"), FCortexNiagaraStackReader::EmitterIdentityJson(System, *Handle));
	Data->SetArrayField(TEXT("stacks"), Stacks);
	Data->SetBoolField(TEXT("truncated"), bTruncated);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexNiagaraReadOps::GetCompileState(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	UNiagaraSystem* System = nullptr;
	FCortexCommandResult Error;
	if (!FCortexNiagaraAssetUtils::ResolveSystem(Params, AssetPath, System, Error))
	{
		return Error;
	}

	int32 EventLimit = 100;
	if (!FCortexNiagaraAssetUtils::ReadLimit(Params, TEXT("event_limit"), 100, 1, 500, EventLimit, Error))
	{
		return Error;
	}

	FString Severity = TEXT("all");
	if (Params.IsValid() && Params->HasField(TEXT("severity")))
	{
		if (!Params->TryGetStringField(TEXT("severity"), Severity))
		{
			return NiagaraReadInvalidFieldError(TEXT("severity must be a string"));
		}
	}
	Severity = Severity.ToLower();

	FCortexNiagaraReadLimits Limits;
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
		return NiagaraReadInvalidFieldError(TEXT("severity accepts error, warning or all"));
	}

	FNiagaraExt_SystemCompileState State;
	ReadCompileState(System, State);

	bool bTruncated = false;
	TSharedPtr<FJsonObject> Data = FCortexNiagaraStackReader::CompileStateToJson(System, State, Limits, bTruncated);
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetObjectField(TEXT("fingerprint"), FCortexNiagaraAssetUtils::MakeFingerprint(System));
	Data->SetBoolField(TEXT("truncated"), bTruncated);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexNiagaraReadOps::ListComponentVars(const TSharedPtr<FJsonObject>& Params)
{
	UWorld* World = nullptr;
	AActor* Actor = nullptr;
	FCortexCommandResult Error;
	if (!FCortexNiagaraComponentAccess::ResolveWorldAndActor(Params, World, Actor, Error))
	{
		return Error;
	}

	FString ComponentSelector;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("component"), ComponentSelector);
	}

	UNiagaraComponent* Component = FCortexNiagaraComponentAccess::FindComponent(Actor, ComponentSelector, Error);
	if (Component == nullptr)
	{
		return Error;
	}

	UNiagaraSystem* System = Component->GetAsset();
	if (System == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::NotAvailable,
			TEXT("The Niagara component has no system asset assigned"));
	}

	FNiagaraExternalEditContext Context;
	FNiagaraExt_UserVariables Variables;
	UNiagaraExternalEditUtilities::GetUserVariables(System, Variables, Context);
	if (Context.HasErrors())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Reading user parameters failed: %s"), *Context.Errors[0].ToString()));
	}

	TArray<TSharedPtr<FJsonValue>> Entries;
	for (const FNiagaraExt_UserVariable& Variable : Variables.UserVariables)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), Variable.Name.ToString());
		Entry->SetStringField(TEXT("type"), FCortexNiagaraValue::TypeName(Variable.Type));

		if (const TSharedPtr<FJsonValue> DefaultJson = FCortexNiagaraStackReader::VariableValueToJson(Variable.Type, Variable.DefaultValue))
		{
			Entry->SetField(TEXT("default"), DefaultJson);
		}

		const FNiagaraVariableBase SearchVariable(Variable.Type, Variable.Name);
		const bool bOverride = Component->HasParameterOverride(SearchVariable);
		Entry->SetBoolField(TEXT("override_set"), bOverride);
		if (bOverride)
		{
			if (const TSharedPtr<FJsonValue> OverrideJson = FCortexNiagaraValue::VariantToJson(Variable.Type, Component->FindParameterOverride(SearchVariable)))
			{
				Entry->SetField(TEXT("override_value"), OverrideJson);
			}
		}
		if (const TSharedPtr<FJsonValue> CurrentJson = FCortexNiagaraValue::VariantToJson(Variable.Type, Component->GetCurrentParameterValue(SearchVariable)))
		{
			Entry->SetField(TEXT("current_value"), CurrentJson);
		}

		Entries.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("actor"), Actor->GetActorLabel().IsEmpty() ? Actor->GetName() : Actor->GetActorLabel());
	Data->SetStringField(TEXT("component"), Component->GetName());
	Data->SetStringField(TEXT("asset_path"), System->GetPathName());
	Data->SetStringField(TEXT("world"), World == FCortexPIEUtils::GetPIEWorld() ? TEXT("pie") : TEXT("editor"));
	Data->SetArrayField(TEXT("user_params"), Entries);
	Data->SetNumberField(TEXT("count"), Entries.Num());
	return FCortexCommandRouter::Success(Data);
}
