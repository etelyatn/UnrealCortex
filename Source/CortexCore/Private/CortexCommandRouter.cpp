
#include "CortexCommandRouter.h"
#include "CortexStepChain.h"
#include "CortexBatchScope.h"
#include "CortexCoreModule.h"
#include "CortexPluginIdentity.h"
#include "CortexEngineCompat.h"
#include "CortexFileUtils.h"
#include "ICortexDomainHandler.h"
#include "CortexCommandContract.h"
#include "Algo/LevenshteinDistance.h"
#include "Misc/EngineVersion.h"
#include "Misc/App.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonWriter.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Containers/Ticker.h"
#include "Math/UnrealMathUtility.h"
#include "Materials/Material.h"
#include "MaterialGraph/MaterialGraph.h"
#include "ScopedTransaction.h"
#include "UObject/UObjectIterator.h"

int32 FCortexCommandRouter::BatchDepth = 0;

namespace
{
/** Recursively validate a JSON value tree, rejecting null shared pointers that would crash the serializer. */
bool IsValidJsonValue(const TSharedPtr<FJsonValue>& Value)
{
	if (!Value.IsValid())
	{
		return false;
	}

	switch (Value->Type)
	{
	case EJson::Object:
	{
		const TSharedPtr<FJsonObject> Object = Value->AsObject();
		if (!Object.IsValid())
		{
			return false;
		}
		for (const auto& Pair : Object->Values)
		{
			if (!IsValidJsonValue(Pair.Value))
			{
				return false;
			}
		}
		return true;
	}
	case EJson::Array:
	{
		for (const TSharedPtr<FJsonValue>& Element : Value->AsArray())
		{
			if (!IsValidJsonValue(Element))
			{
				return false;
			}
		}
		return true;
	}
	default:
		return true;
	}
}

/** Validate the assembled response envelope before serialization. */
bool IsValidJsonTree(const TSharedPtr<FJsonObject>& Root)
{
	if (!Root.IsValid())
	{
		return false;
	}
	return IsValidJsonValue(MakeShared<FJsonValueObject>(Root));
}

/** Build the safe SERIALIZATION_ERROR fallback envelope when a response cannot be serialized. */
FString BuildSerializationErrorResponse(const FString& RequestId)
{
	TSharedRef<FJsonObject> Fallback = MakeShared<FJsonObject>();
	if (!RequestId.IsEmpty())
	{
		Fallback->SetStringField(TEXT("id"), RequestId);
	}
	Fallback->SetBoolField(TEXT("success"), false);

	TSharedRef<FJsonObject> ErrorObj = MakeShared<FJsonObject>();
	ErrorObj->SetStringField(TEXT("code"), CortexErrorCodes::SerializationError);
	ErrorObj->SetStringField(TEXT("message"), TEXT("Failed to serialize command response"));
	Fallback->SetObjectField(TEXT("error"), ErrorObj);

	Fallback->SetNumberField(TEXT("timing_ms"), 0.0);

	FString OutputString;
	TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
		TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&OutputString);
	FJsonSerializer::Serialize(Fallback, Writer);
	return OutputString;
}

TSharedPtr<FJsonObject> BuildCapabilitiesData(const TArray<FCortexRegisteredDomain>& RegisteredDomains)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("plugin_version"), CortexPluginIdentity::GetVersionName());

	TSharedPtr<FJsonObject> Domains = MakeShared<FJsonObject>();

	for (const FCortexRegisteredDomain& Domain : RegisteredDomains)
	{
		TSharedPtr<FJsonObject> DomainObj = MakeShared<FJsonObject>();
		DomainObj->SetStringField(TEXT("name"), Domain.DisplayName);
		DomainObj->SetStringField(TEXT("version"), Domain.Version);

		TArray<TSharedPtr<FJsonValue>> CommandArray;
		for (const FCortexCommandInfo& CmdInfo : Domain.Handler->GetSupportedCommands())
		{
			TSharedPtr<FJsonObject> CmdObj = MakeShared<FJsonObject>();
			CmdObj->SetStringField(TEXT("name"), CmdInfo.Name);
			CmdObj->SetStringField(TEXT("description"), CmdInfo.Description);

			if (CmdInfo.Params.Num() > 0)
			{
				TArray<TSharedPtr<FJsonValue>> ParamsArray;
				ParamsArray.Reserve(CmdInfo.Params.Num());

				for (const FCortexParamInfo& ParamInfo : CmdInfo.Params)
				{
					ParamsArray.Add(MakeShared<FJsonValueObject>(CmdInfo.BuildParamJson(ParamInfo)));
				}

				CmdObj->SetArrayField(TEXT("params"), ParamsArray);
			}

			CommandArray.Add(MakeShared<FJsonValueObject>(CmdObj));
		}
		DomainObj->SetArrayField(TEXT("commands"), CommandArray);

		Domains->SetObjectField(Domain.Namespace, DomainObj);
	}

	Data->SetObjectField(TEXT("domains"), Domains);
	return Data;
}
}

FCortexCommandRouter::~FCortexCommandRouter()
{
	if (!IsEngineExitRequested() && CacheTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(CacheTickerHandle);
	}
}

// FCortexBatchScope implementation
TSet<TWeakObjectPtr<UMaterial>> FCortexBatchScope::DirtyMaterials;
TMap<FString, FCortexBatchScope::FBatchCleanupCallback> FCortexBatchScope::CleanupActions;
TArray<FCortexBatchRollbackEntry> FCortexBatchScope::RollbackEntries;
bool FCortexBatchScope::bRollbackExecuted = false;
TSet<UPackage*> FCortexBatchScope::PackagesDirtyBeforeBatch;
bool FCortexBatchScope::bRollbackEnabled = false;

FCortexBatchScope::FCortexBatchScope()
{
	FCortexCommandRouter::BatchDepth++;
	bRollbackEnabledBeforeBatch = bRollbackEnabled;
}

FCortexBatchScope::~FCortexBatchScope()
{
	bRollbackEnabled = bRollbackEnabledBeforeBatch;
	FCortexCommandRouter::BatchDepth--;

	if (FCortexCommandRouter::BatchDepth == 0)
	{
		if (!bRollbackExecuted)
		{
			RollbackEntries.Empty();
		}
		bRollbackExecuted = false;
		PackagesDirtyBeforeBatch.Reset();

		// Invoke generic cleanup actions (MoveTemp for re-entrancy safety:
		// callbacks like NotifyGraphChanged may trigger delegates that call AddCleanupAction)
		TMap<FString, FBatchCleanupCallback> PendingActions = MoveTemp(CleanupActions);
		CleanupActions.Empty();
		for (auto& Pair : PendingActions)
		{
			Pair.Value();
		}

		// Flush deferred PostEditChange for all dirty materials
		for (const TWeakObjectPtr<UMaterial>& WeakMat : DirtyMaterials)
		{
			if (UMaterial* Material = WeakMat.Get())
			{
				Material->PostEditChange();
				if (UMaterialGraph* MaterialGraph = Material->MaterialGraph)
				{
					MaterialGraph->RebuildGraph();
				}
			}
		}
		DirtyMaterials.Empty();
	}
}

void FCortexBatchScope::MarkMaterialDirty(UMaterial* Material)
{
	if (Material != nullptr)
	{
		DirtyMaterials.Add(Material);
	}
}

void FCortexBatchScope::AddCleanupAction(const FString& Key, FBatchCleanupCallback Callback)
{
	if (!FCortexCommandRouter::IsInBatch())
	{
		UE_LOG(LogCortex, Warning, TEXT("AddCleanupAction called outside batch, executing immediately: %s"), *Key);
		Callback();
		return;
	}
	if (!CleanupActions.Contains(Key))
	{
		CleanupActions.Add(Key, MoveTemp(Callback));
	}
}

void FCortexBatchScope::RegisterRollbackEntry(
	const FString& Kind,
	const FString& NodeId,
	const FString& Description,
	TFunction<bool()> Rollback,
	TFunction<bool()> Verify,
	TWeakObjectPtr<UPackage> Package)
{
	if (!FCortexCommandRouter::IsInBatch() || bRollbackExecuted)
	{
		return;
	}
	RollbackEntries.Add({ Kind, NodeId, Description, MoveTemp(Rollback), MoveTemp(Verify), Package });
}

FCortexBatchRollbackResult FCortexBatchScope::ExecuteRollback()
{
	bRollbackExecuted = true;
	FCortexBatchRollbackResult Result;
	TSet<UPackage*> VerifiedPackages;
	for (int32 Index = RollbackEntries.Num() - 1; Index >= 0; --Index)
	{
		FCortexBatchRollbackEntry& Entry = RollbackEntries[Index];
		const bool bRollbackSucceeded = Entry.Rollback();
		const bool bVerified = bRollbackSucceeded && Entry.Verify();
		if (Entry.Kind == TEXT("add_node") && bRollbackSucceeded)
		{
			Result.CreatedNodeIds.Add(Entry.NodeId);
		}
		if (!bVerified)
		{
			Result.bVerified = false;
			Result.ResidualChanges.Add(Entry.Description);
		}
		else if (Entry.Package.IsValid())
		{
			VerifiedPackages.Add(Entry.Package.Get());
		}
	}
	// Rollback-enabled batches execute only explicitly rollback-safe reads and journaled mutations,
	// so a verified rollback can restore the original clean state without hiding unrelated writes.
	if (Result.bVerified)
	{
		for (UPackage* Package : VerifiedPackages)
		{
			if (!PackagesDirtyBeforeBatch.Contains(Package))
			{
				Package->SetDirtyFlag(false);
			}
		}
	}
	RollbackEntries.Empty();
	return Result;
}

void FCortexBatchScope::DiscardRollbackEntries()
{
	RollbackEntries.Empty();
}

bool FCortexBatchScope::IsRollbackEnabled()
{
	return bRollbackEnabled;
}

void FCortexBatchScope::CaptureDirtyBaseline()
{
	PackagesDirtyBeforeBatch.Reset();
	for (TObjectIterator<UPackage> It; It; ++It)
	{
		if (It->IsDirty())
		{
			PackagesDirtyBeforeBatch.Add(*It);
		}
	}
}

namespace
{
FString ResolveCommandAlias(const FString& Command);
}

bool FCortexCommandRouter::IsRollbackSafeCommand(const FString& Command) const
{
	FString Namespace;
	FString DomainCommand;
	if (!ResolveCommandAlias(Command).Split(TEXT("."), &Namespace, &DomainCommand) || Namespace.IsEmpty() || DomainCommand.IsEmpty())
	{
		return false;
	}

	const FCortexCommandInfo* Info = FindCommandInfo(Namespace, DomainCommand);
	return Info != nullptr && Info->bRollbackSafe;
}

bool FCortexCommandRouter::IsCommandSafeWhilePaused(const FString& Command) const
{
	if (Command == TEXT("ping") || Command == TEXT("get_status") || Command == TEXT("get_capabilities"))
	{
		return true;
	}

	FString Namespace;
	FString DomainCommand;
	if (!ResolveCommandAlias(Command).Split(TEXT("."), &Namespace, &DomainCommand) || Namespace.IsEmpty() || DomainCommand.IsEmpty())
	{
		return false;
	}

	const FCortexCommandInfo* Info = FindCommandInfo(Namespace, DomainCommand);
	return Info != nullptr && Info->bSafeWhilePaused;
}

const FCortexCommandInfo* FCortexCommandRouter::FindCommandInfo(const FString& Namespace, const FString& SubCommand) const
{
	for (const FCortexRegisteredDomain& Domain : RegisteredDomains)
	{
		if (Domain.Namespace == Namespace)
		{
			return Domain.Commands.Find(SubCommand);
		}
	}
	return nullptr;
}

void FCortexBatchScope::SetRollbackEnabled(bool bEnabled)
{
	bRollbackEnabled = bEnabled;
}

namespace
{
/** Frequently guessed names that take the same params as the real command (issue 504). */
FString ResolveCommandAlias(const FString& Command)
{
	static const TMap<FString, FString> Aliases = {
		{ TEXT("core.get_referencers"), TEXT("reflect.get_referencers") },
		{ TEXT("graph.get_node"), TEXT("graph.get_subgraph") },
		{ TEXT("graph.list_nodes"), TEXT("graph.search_nodes") },
		{ TEXT("object.get_property"), TEXT("object.get") },
	};
	const FString* Target = Aliases.Find(Command);
	return Target != nullptr ? *Target : Command;
}

/** Words of a command name that say what it is about; verbs shared by most commands are dropped. */
TArray<FString> CommandSubjectWords(const FString& Name)
{
	TArray<FString> Words;
	Name.ParseIntoArray(Words, TEXT("_"), true);
	Words.RemoveAll([](const FString& Word)
	{
		return Word == TEXT("get") || Word == TEXT("set") || Word == TEXT("list") || Word == TEXT("add");
	});
	// Plurals compare as their singular, so "references" finds "referencers".
	for (FString& Word : Words)
	{
		Word.RemoveFromEnd(TEXT("s"));
	}
	return Words;
}

/**
 * Adds `did_you_mean` (closest `domain.command` names across all domains) to an UNKNOWN_COMMAND refusal,
 * or the requested domain's `domain_commands` when nothing is close. The message carries the same text.
 */
void AddCommandSuggestions(
	const TArray<FCortexRegisteredDomain>& Domains,
	const FString& Namespace,
	const FString& SubCommand,
	FCortexCommandResult& Result)
{
	static constexpr int32 MaxSuggestions = 3;
	const TArray<FString> Words = CommandSubjectWords(SubCommand);
	const int32 MaxDistance = FMath::Max(2, SubCommand.Len() / 4);

	TArray<TPair<int32, FString>> Ranked;
	TArray<FString> DomainCommands;
	for (const FCortexRegisteredDomain& Domain : Domains)
	{
		const bool bSameDomain = Domain.Namespace == Namespace;
		for (const TPair<FString, FCortexCommandInfo>& Entry : Domain.Commands)
		{
			const FString& Name = Entry.Key;
			if (bSameDomain)
			{
				DomainCommands.Add(Name);
			}

			const int32 Distance = Algo::LevenshteinDistance(SubCommand, Name);
			int32 SharedWords = 0;
			for (const FString& Word : CommandSubjectWords(Name))
			{
				SharedWords += Words.ContainsByPredicate([&Word](const FString& Requested)
				{
					return Requested.StartsWith(Word) || Word.StartsWith(Requested);
				}) ? 1 : 0;
			}
			if (Distance > MaxDistance && SharedWords == 0)
			{
				continue;
			}
			// Lower is better: the same name elsewhere, then shared words, then this domain, then spelling.
			const int32 Score = Distance == 0 ? 0 : 1000 - 300 * FMath::Min(SharedWords, 3) - (bSameDomain ? 100 : 0) + Distance;
			Ranked.Emplace(Score, Domain.Namespace + TEXT(".") + Name);
		}
	}

	Ranked.Sort([](const TPair<int32, FString>& A, const TPair<int32, FString>& B)
	{
		return A.Key != B.Key ? A.Key < B.Key : A.Value < B.Value;
	});

	TArray<FString> Names;
	for (int32 Index = 0; Index < FMath::Min(Ranked.Num(), MaxSuggestions); ++Index)
	{
		Names.Add(Ranked[Index].Value);
	}

	const TCHAR* Field = TEXT("did_you_mean");
	if (!Names.IsEmpty())
	{
		Result.ErrorMessage += FString::Printf(TEXT(". Did you mean: %s?"), *FString::Join(Names, TEXT(", ")));
	}
	else if (!DomainCommands.IsEmpty())
	{
		DomainCommands.Sort();
		Names = MoveTemp(DomainCommands);
		Field = TEXT("domain_commands");
		Result.ErrorMessage += FString::Printf(TEXT(". Commands in %s: %s"), *Namespace, *FString::Join(Names, TEXT(", ")));
	}
	else
	{
		return;
	}

	TArray<TSharedPtr<FJsonValue>> Values;
	for (const FString& Name : Names)
	{
		Values.Add(MakeShared<FJsonValueString>(Name));
	}
	if (!Result.ErrorDetails.IsValid())
	{
		Result.ErrorDetails = MakeShared<FJsonObject>();
	}
	Result.ErrorDetails->SetArrayField(Field, Values);
}
}

FCortexCommandResult FCortexCommandRouter::Execute(
	const FString& RequestedCommand,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	const FString Command = ResolveCommandAlias(RequestedCommand);

	// Built-in commands (no namespace)
	if (Command == TEXT("ping"))
	{
		return HandlePing(Params);
	}
	if (Command == TEXT("get_status"))
	{
		return HandleGetStatus(Params);
	}
	if (Command == TEXT("get_capabilities"))
	{
		return HandleGetCapabilities(Params);
	}
	if (Command == TEXT("batch") || Command == TEXT("batch_query"))
	{
		return HandleBatch(Params);
	}
	if (Command == TEXT("run_steps") || Command == TEXT("core.run_steps"))
	{
		return FCortexStepChain::Start(*this, Params, MoveTemp(DeferredCallback));
	}

	// Namespace routing: "data.list_datatables" -> domain "data", command "list_datatables"
	FString Namespace;
	FString SubCommand;

	if (Command.Split(TEXT("."), &Namespace, &SubCommand))
	{
		for (const FCortexRegisteredDomain& Domain : RegisteredDomains)
		{
			if (Domain.Namespace == Namespace)
			{
				// A request without a "params" object arrives here as a null pointer. Domain handlers
				// dereference Params unconditionally, so hand them an empty object instead.
				const TSharedPtr<FJsonObject> SafeParams = Params.IsValid() ? Params : TSharedPtr<FJsonObject>(MakeShared<FJsonObject>());

				// The published declaration is the contract: refuse an undeclared param before the
				// handler can load, transact or mutate anything. A command absent from the table is
				// left to the handler, which reports its own unknown-command error.
				if (const FCortexCommandInfo* Info = Domain.Commands.Find(SubCommand))
				{
					FCortexCommandResult Refusal;
					if (!FCortexCommandContract::ValidateParams(*Info, SafeParams, Refusal))
					{
						Domain.Handler->DecorateParamRefusal(SubCommand, SafeParams, Refusal);
						return Refusal;
					}
					// Only a command that declares observe reaches here with it; the chain runs the command
					// again without it, between two reads of the screen.
					if (SafeParams->HasField(TEXT("observe"))
						&& Info->Params.ContainsByPredicate(
							[](const FCortexParamInfo& Param) { return Param.Name == TEXT("observe"); }))
					{
						return FCortexStepChain::StartObserved(*this, Command, SafeParams, MoveTemp(DeferredCallback));
					}
				}
				FCortexCommandResult Result = Domain.Handler->Execute(SubCommand, SafeParams, MoveTemp(DeferredCallback));
				if (!Result.bSuccess && Result.ErrorCode == CortexErrorCodes::UnknownCommand
					&& Domain.Commands.Find(SubCommand) == nullptr)
				{
					AddCommandSuggestions(RegisteredDomains, Namespace, SubCommand, Result);
				}
				return Result;
			}
		}

		FCortexCommandResult Result = Error(CortexErrorCodes::UnknownCommand,
			FString::Printf(TEXT("Unknown domain: %s"), *Namespace));
		AddCommandSuggestions(RegisteredDomains, Namespace, SubCommand, Result);
		return Result;
	}

	FCortexCommandResult Result = Error(CortexErrorCodes::UnknownCommand, FString::Printf(TEXT("Unknown command: %s"), *Command));
	// Without a domain prefix, the same name registered in any domain is the likely intent.
	AddCommandSuggestions(RegisteredDomains, FString(), Command, Result);
	return Result;
}

/** Serializes result warnings the same way for top-level responses and batch entries. */
static TArray<TSharedPtr<FJsonValue>> WarningsToJson(const TArray<FString>& Warnings)
{
	TArray<TSharedPtr<FJsonValue>> WarningsArray;
	WarningsArray.Reserve(Warnings.Num());
	for (const FString& Warning : Warnings)
	{
		WarningsArray.Add(MakeShared<FJsonValueString>(Warning));
	}
	return WarningsArray;
}

FString FCortexCommandRouter::ResultToJson(const FCortexCommandResult& Result, double TimingMs, const FString& RequestId)
{
	TSharedRef<FJsonObject> ResponseJson = MakeShared<FJsonObject>();

	if (!RequestId.IsEmpty())
	{
		ResponseJson->SetStringField(TEXT("id"), RequestId);
	}

	ResponseJson->SetBoolField(TEXT("success"), Result.bSuccess);

	if (Result.bSuccess)
	{
		if (Result.Data.IsValid())
		{
			ResponseJson->SetObjectField(TEXT("data"), Result.Data);
		}

		if (Result.Warnings.Num() > 0)
		{
			ResponseJson->SetArrayField(TEXT("warnings"), WarningsToJson(Result.Warnings));
		}
	}
	else
	{
		TSharedRef<FJsonObject> ErrorObj = MakeShared<FJsonObject>();
		ErrorObj->SetStringField(TEXT("code"), Result.ErrorCode);
		ErrorObj->SetStringField(TEXT("message"), Result.ErrorMessage);

		if (Result.ErrorDetails.IsValid())
		{
			ErrorObj->SetObjectField(TEXT("details"), Result.ErrorDetails);
		}

		ResponseJson->SetObjectField(TEXT("error"), ErrorObj);
	}

	ResponseJson->SetNumberField(TEXT("timing_ms"), TimingMs);

	if (!IsValidJsonTree(ResponseJson))
	{
		UE_LOG(LogCortex, Verbose,
			TEXT("ResultToJson: response envelope contains invalid JSON pointers (RequestId=%s); returning SERIALIZATION_ERROR fallback"),
			*RequestId);
		return BuildSerializationErrorResponse(RequestId);
	}

	FString OutputString;
	TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
		TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&OutputString);
	FJsonSerializer::Serialize(ResponseJson, Writer);

	return OutputString;
}

FCortexCommandResult FCortexCommandRouter::Success(TSharedPtr<FJsonObject> Data)
{
	FCortexCommandResult Result;
	Result.bSuccess = true;
	Result.Data = MoveTemp(Data);
	return Result;
}

FCortexCommandResult FCortexCommandRouter::Error(const FString& Code, const FString& Message, TSharedPtr<FJsonObject> Details)
{
	FCortexCommandResult Result;
	Result.bSuccess = false;
	Result.ErrorCode = Code;
	Result.ErrorMessage = Message;
	Result.ErrorDetails = MoveTemp(Details);
	return Result;
}

void FCortexCommandRouter::RegisterDomain(
	const FString& Namespace,
	const FString& DisplayName,
	const FString& Version,
	TSharedPtr<ICortexDomainHandler> Handler)
{
	FCortexRegisteredDomain& Domain = RegisteredDomains.Add_GetRef({ Namespace, DisplayName, Version, Handler });
	if (Handler.IsValid())
	{
		for (FCortexCommandInfo& Info : Handler->GetSupportedCommands())
		{
			const FString Name = Info.Name;
			Domain.Commands.Add(Name, MoveTemp(Info));
		}
	}
	bCapabilitiesCacheDirty = true;

	if (!bCacheTickerScheduled)
	{
		bCacheTickerScheduled = true;
		CacheTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateLambda([this](float) -> bool
			{
				WriteCapabilitiesCache();
				bCacheTickerScheduled = false;
				CacheTickerHandle.Reset();
				return false;
			}),
			0.0f);
	}

	UE_LOG(LogCortex, Log, TEXT("Registered domain: %s (%s v%s)"),
		*Namespace, *DisplayName, *Version);
}

const TArray<FCortexRegisteredDomain>& FCortexCommandRouter::GetRegisteredDomains() const
{
	return RegisteredDomains;
}

bool FCortexCommandRouter::WriteCapabilitiesCache()
{
	if (!bCapabilitiesCacheDirty && FPaths::FileExists(FPaths::ProjectSavedDir() / TEXT("Cortex/capabilities-cache.json")))
	{
		return true;
	}

	const TSharedPtr<FJsonObject> Data = BuildCapabilitiesData(RegisteredDomains);

	FString JsonString;
	const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
		TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&JsonString);
	if (!FJsonSerializer::Serialize(Data.ToSharedRef(), Writer))
	{
		return false;
	}

	const FString CachePath = FPaths::ProjectSavedDir() / TEXT("Cortex/capabilities-cache.json");
	if (!FCortexFileUtils::AtomicWriteFile(CachePath, JsonString))
	{
		return false;
	}

	bCapabilitiesCacheDirty = false;
	return true;
}

FCortexCommandResult FCortexCommandRouter::HandlePing(const TSharedPtr<FJsonObject>& Params)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("message"), TEXT("pong"));
	return Success(Data);
}

bool FCortexCommandRouter::IsInBatch()
{
	return BatchDepth > 0;
}

TSharedPtr<FJsonObject> FCortexCommandRouter::DeepCopyJsonObject(const TSharedPtr<FJsonObject>& Source)
{
	if (!Source.IsValid())
	{
		return nullptr;
	}

	TSharedPtr<FJsonObject> Copy = MakeShared<FJsonObject>();
	for (const auto& Pair : Source->Values)
	{
		Copy->SetField(CortexEngineCompat::JsonKeyToString(Pair.Key), DeepCopyJsonValue(Pair.Value));
	}
	return Copy;
}

TSharedPtr<FJsonValue> FCortexCommandRouter::DeepCopyJsonValue(const TSharedPtr<FJsonValue>& Source)
{
	if (!Source.IsValid())
	{
		return MakeShared<FJsonValueNull>();
	}

	switch (Source->Type)
	{
	case EJson::String:
	{
		FString Str;
		Source->TryGetString(Str);
		return MakeShared<FJsonValueString>(Str);
	}
	case EJson::Number:
	{
		double Num;
		Source->TryGetNumber(Num);
		return MakeShared<FJsonValueNumber>(Num);
	}
	case EJson::Boolean:
	{
		bool Bool;
		Source->TryGetBool(Bool);
		return MakeShared<FJsonValueBoolean>(Bool);
	}
	case EJson::Array:
	{
		const TArray<TSharedPtr<FJsonValue>>* Arr;
		if (Source->TryGetArray(Arr))
		{
			TArray<TSharedPtr<FJsonValue>> CopyArr;
			CopyArr.Reserve(Arr->Num());
			for (const TSharedPtr<FJsonValue>& Elem : *Arr)
			{
				CopyArr.Add(DeepCopyJsonValue(Elem));
			}
			return MakeShared<FJsonValueArray>(CopyArr);
		}
		return MakeShared<FJsonValueNull>();
	}
	case EJson::Object:
	{
		const TSharedPtr<FJsonObject>* Obj;
		if (Source->TryGetObject(Obj))
		{
			return MakeShared<FJsonValueObject>(DeepCopyJsonObject(*Obj));
		}
		return MakeShared<FJsonValueNull>();
	}
	case EJson::Null:
	default:
		return MakeShared<FJsonValueNull>();
	}
}

bool FCortexCommandRouter::ResolveObjectRefs(
	TSharedPtr<FJsonObject>& Params,
	const TArray<TSharedPtr<FJsonValue>>& StepResults,
	int32 CurrentStepIndex,
	FString& OutError)
{
	if (!Params.IsValid())
	{
		return true;
	}

	// Iterate over all fields and resolve refs
	TArray<FString> Keys;
	Keys.Reserve(Params->Values.Num());
	for (const auto& Pair : Params->Values)
	{
		Keys.Add(CortexEngineCompat::JsonKeyToString(Pair.Key));
	}

	for (const FString& Key : Keys)
	{
		TSharedPtr<FJsonValue> Value = Params->TryGetField(Key);
		if (!ResolveValueRefs(Value, Key, StepResults, CurrentStepIndex, OutError, 0))
		{
			return false;
		}
		Params->SetField(Key, Value);
	}

	return true;
}

bool FCortexCommandRouter::ResolveValueRefs(
	TSharedPtr<FJsonValue>& Value,
	const FString& Key,
	const TArray<TSharedPtr<FJsonValue>>& StepResults,
	int32 CurrentStepIndex,
	FString& OutError,
	int32 Depth)
{
	if (!Value.IsValid())
	{
		return true;
	}

	// Depth check
	if (Depth > 10)
	{
		OutError = TEXT("Max recursion depth (10) exceeded during $ref resolution");
		return false;
	}

	// Check for string values that might be refs
	if (Value->Type == EJson::String)
	{
		FString StrValue;
		Value->TryGetString(StrValue);

		// Check for escape: $$steps[ -> $steps[
		if (StrValue.StartsWith(TEXT("$$steps[")))
		{
			FString UnescapedValue = StrValue.Mid(1); // Remove first $
			Value = MakeShared<FJsonValueString>(UnescapedValue);
			return true;
		}

		// Check for $ref pattern
		if (StrValue.StartsWith(TEXT("$steps[")))
		{
			TSharedPtr<FJsonValue> ResolvedValue;
			if (!ParseAndResolveRef(StrValue, StepResults, CurrentStepIndex, ResolvedValue, OutError))
			{
				return false;
			}
			Value = ResolvedValue;
			return true;
		}

		// Log if string contains $steps[ mid-string (but don't resolve - value passes through unchanged)
		if (StrValue.Contains(TEXT("$steps[")))
		{
			UE_LOG(LogCortex, Log, TEXT("String field '%s' contains '$steps[' mid-string - this is not resolved. Value: %s"), *Key, *StrValue);
		}

		return true;
	}

	// Recursively resolve refs in arrays
	if (Value->Type == EJson::Array)
	{
		const TArray<TSharedPtr<FJsonValue>>* Arr;
		if (Value->TryGetArray(Arr))
		{
			TArray<TSharedPtr<FJsonValue>> NewArr;
			NewArr.Reserve(Arr->Num());
			for (TSharedPtr<FJsonValue> Elem : *Arr)
			{
				if (!ResolveValueRefs(Elem, Key, StepResults, CurrentStepIndex, OutError, Depth + 1))
				{
					return false;
				}
				NewArr.Add(Elem);
			}
			Value = MakeShared<FJsonValueArray>(NewArr);
		}
		return true;
	}

	// Recursively resolve refs in objects
	if (Value->Type == EJson::Object)
	{
		const TSharedPtr<FJsonObject>* Obj;
		if (Value->TryGetObject(Obj))
		{
			TSharedPtr<FJsonObject> NewObj = MakeShared<FJsonObject>(**Obj);
			if (!ResolveObjectRefs(NewObj, StepResults, CurrentStepIndex, OutError))
			{
				return false;
			}
			Value = MakeShared<FJsonValueObject>(NewObj);
		}
		return true;
	}

	// Other types (number, bool, null) - no resolution needed
	return true;
}

bool FCortexCommandRouter::ParseAndResolveRef(
	const FString& RefString,
	const TArray<TSharedPtr<FJsonValue>>& StepResults,
	int32 CurrentStepIndex,
	TSharedPtr<FJsonValue>& OutValue,
	FString& OutError)
{
	// Parse: $steps[N].data.field.subfield
	// Expected format: $steps[INDEX].PATH

	// Find the closing bracket
	int32 BracketStart = RefString.Find(TEXT("["));
	int32 BracketEnd = RefString.Find(TEXT("]"));

	if (BracketStart == INDEX_NONE || BracketEnd == INDEX_NONE || BracketEnd <= BracketStart)
	{
		OutError = FString::Printf(TEXT("Malformed $ref: missing or invalid brackets in '%s'"), *RefString);
		return false;
	}

	// Extract index string
	FString IndexStr = RefString.Mid(BracketStart + 1, BracketEnd - BracketStart - 1);
	if (IndexStr.IsEmpty())
	{
		OutError = FString::Printf(TEXT("Malformed $ref: empty index in '%s'"), *RefString);
		return false;
	}

	// Parse index
	int32 StepIndex = FCString::Atoi(*IndexStr);

	// Validate index range
	if (StepIndex < 0)
	{
		OutError = FString::Printf(TEXT("Invalid $ref: negative index %d in '%s'"), StepIndex, *RefString);
		return false;
	}

	if (StepIndex >= CurrentStepIndex)
	{
		OutError = FString::Printf(TEXT("Invalid $ref: reference to future/self step %d from step %d in '%s'"), StepIndex, CurrentStepIndex, *RefString);
		return false;
	}

	if (StepIndex >= StepResults.Num())
	{
		OutError = FString::Printf(TEXT("Invalid $ref: step %d not found (only %d steps executed) in '%s'"), StepIndex, StepResults.Num(), *RefString);
		return false;
	}

	// Extract path after ]
	FString Path = RefString.Mid(BracketEnd + 1);
	if (!Path.StartsWith(TEXT(".")))
	{
		OutError = FString::Printf(TEXT("Malformed $ref: expected '.' after index in '%s'"), *RefString);
		return false;
	}

	Path = Path.Mid(1); // Remove leading '.'
	if (Path.IsEmpty())
	{
		OutError = FString::Printf(TEXT("Malformed $ref: empty path after index in '%s'"), *RefString);
		return false;
	}

	// Parse path to check for minimum depth
	TArray<FString> PathParts;
	Path.ParseIntoArray(PathParts, TEXT("."), true);

	// Require at least 2 parts: data.field (can't just reference $steps[0].data)
	if (PathParts.Num() < 2)
	{
		OutError = FString::Printf(TEXT("Malformed $ref: path must include field after 'data' in '%s'"), *RefString);
		return false;
	}

	// Get the step result object
	const TSharedPtr<FJsonValue>& StepResultValue = StepResults[StepIndex];
	const TSharedPtr<FJsonObject>* StepResultObj;
	if (!StepResultValue.IsValid() || !StepResultValue->TryGetObject(StepResultObj) || StepResultObj == nullptr)
	{
		OutError = FString::Printf(TEXT("Invalid $ref: step %d result is not a valid object"), StepIndex);
		return false;
	}

	// Check if step succeeded
	bool bStepSuccess = false;
	(*StepResultObj)->TryGetBoolField(TEXT("success"), bStepSuccess);
	if (!bStepSuccess)
	{
		OutError = FString::Printf(TEXT("Invalid $ref: step %d failed, cannot reference its data"), StepIndex);
		return false;
	}

	// Navigate the path (PathParts already parsed above)
	TSharedPtr<FJsonValue> CurrentValue = StepResultValue;

	for (const FString& Part : PathParts)
	{
		const TSharedPtr<FJsonObject>* CurrentObj;
		if (!CurrentValue.IsValid() || !CurrentValue->TryGetObject(CurrentObj) || CurrentObj == nullptr)
		{
			OutError = FString::Printf(TEXT("Invalid $ref: path '%s' not found in step %d result (intermediate object not found)"), *Path, StepIndex);
			return false;
		}

		TSharedPtr<FJsonValue> FieldValue = (*CurrentObj)->TryGetField(Part);
		if (!FieldValue.IsValid())
		{
			OutError = FString::Printf(TEXT("Invalid $ref: field '%s' not found in step %d result (path: '%s')"), *Part, StepIndex, *Path);
			return false;
		}

		CurrentValue = FieldValue;
	}

	OutValue = CurrentValue;
	return true;
}

FCortexCommandResult FCortexCommandRouter::HandleBatch(const TSharedPtr<FJsonObject>& Params)
{
	const TArray<TSharedPtr<FJsonValue>>* CommandsArray = nullptr;
	// Accept both "commands" and "steps" as the array key
	if (Params.IsValid())
	{
		Params->TryGetArrayField(TEXT("commands"), CommandsArray);
		if (CommandsArray == nullptr)
		{
			Params->TryGetArrayField(TEXT("steps"), CommandsArray);
		}
	}
	if (!Params.IsValid() || CommandsArray == nullptr)
	{
		return Error(CortexErrorCodes::InvalidField, TEXT("Missing required param: commands or steps (array)"));
	}

	if (CommandsArray->Num() == 0)
	{
		return Error(
			CortexErrorCodes::InvalidInvocationShape,
			TEXT("batch_query requires at least one command; zero-command batches are never successful"));
	}

	if (CommandsArray->Num() > MaxBatchSize)
	{
		return Error(
			CortexErrorCodes::BatchLimitExceeded,
			FString::Printf(TEXT("Batch size %d exceeds maximum of %d"), CommandsArray->Num(), MaxBatchSize)
		);
	}

	// Read stop_on_error parameter (default false)
	bool bStopOnError = false;
	Params->TryGetBoolField(TEXT("stop_on_error"), bStopOnError);
	bool bRollbackOnError = false;
	Params->TryGetBoolField(TEXT("rollback_on_error"), bRollbackOnError);
	bool bVerifyRollback = bRollbackOnError;
	Params->TryGetBoolField(TEXT("verify_rollback"), bVerifyRollback);

	const double BatchStartTime = FPlatformTime::Seconds();

	// Single transaction for entire batch. A composite passes a descriptive label so one undo
	// entry names the composed asset; an unlabeled batch keeps the historic title.
	FString TransactionLabel;
	Params->TryGetStringField(TEXT("label"), TransactionLabel);
	TransactionLabel.TrimStartAndEndInline();
	const FText TransactionTitle = TransactionLabel.IsEmpty()
		? FText::FromString(FString::Printf(TEXT("Cortex: Batch (%d commands)"), CommandsArray->Num()))
		: FText::FromString(TransactionLabel);
	FScopedTransaction Transaction(TransactionTitle);

	// RAII: sets IsInBatch()=true, defers PostEditChange
	FCortexBatchScope BatchScope;
	// The baseline is consumed only by rollback verification; skip the full UPackage walk for
	// read-only and plain batches (issue #224).
	if (bRollbackOnError)
	{
		FCortexBatchScope::CaptureDirtyBaseline();
	}
	FCortexBatchScope::SetRollbackEnabled(bRollbackOnError);

	TArray<TSharedPtr<FJsonValue>> ResultsArray;
	bool bSawFailure = false;

	for (int32 Index = 0; Index < CommandsArray->Num(); ++Index)
	{
		TSharedRef<FJsonObject> EntryResult = MakeShared<FJsonObject>();
		EntryResult->SetNumberField(TEXT("index"), Index);

		const TSharedPtr<FJsonValue>& CmdVal = (*CommandsArray)[Index];
		const TSharedPtr<FJsonObject>* CmdObj = nullptr;

		if (!CmdVal.IsValid() || !CmdVal->TryGetObject(CmdObj) || CmdObj == nullptr)
		{
			EntryResult->SetStringField(TEXT("command"), TEXT(""));
			EntryResult->SetBoolField(TEXT("success"), false);
			EntryResult->SetStringField(TEXT("error_code"), CortexErrorCodes::InvalidField);
			EntryResult->SetStringField(TEXT("error_message"), TEXT("Invalid command entry (not an object)"));
			EntryResult->SetNumberField(TEXT("timing_ms"), 0.0);
			ResultsArray.Add(MakeShared<FJsonValueObject>(EntryResult));
			bSawFailure = true;
			if (bStopOnError)
			{
				break;
			}
			continue;
		}

		FString SubCommand;
		(*CmdObj)->TryGetStringField(TEXT("command"), SubCommand);
		EntryResult->SetStringField(TEXT("command"), SubCommand);

		// Rollback is intentionally graph-scoped. Only commands that explicitly opt into the
		// contract may run: this prevents hidden compile/save defaults and unjournaled mutations
		// from escaping an otherwise verified rollback.
		if (bRollbackOnError && !IsRollbackSafeCommand(SubCommand))
		{
			EntryResult->SetBoolField(TEXT("success"), false);
			EntryResult->SetStringField(TEXT("error_code"), CortexErrorCodes::InvalidOperation);
			EntryResult->SetStringField(TEXT("error_message"),
				FString::Printf(TEXT("Command is not safe inside rollback-enabled batches: %s"), *SubCommand));
			EntryResult->SetNumberField(TEXT("timing_ms"), 0.0);
			ResultsArray.Add(MakeShared<FJsonValueObject>(EntryResult));
			bSawFailure = true;
			if (bStopOnError)
			{
				break;
			}
			continue;
		}

		// Block nested batch
		if (SubCommand == TEXT("batch") || SubCommand == TEXT("batch_query"))
		{
			EntryResult->SetBoolField(TEXT("success"), false);
			EntryResult->SetStringField(TEXT("error_code"), CortexErrorCodes::BatchRecursionBlocked);
			EntryResult->SetStringField(TEXT("error_message"), TEXT("Nested batch commands are not allowed"));
			EntryResult->SetNumberField(TEXT("timing_ms"), 0.0);
			ResultsArray.Add(MakeShared<FJsonValueObject>(EntryResult));
			bSawFailure = true;
			if (bStopOnError)
			{
				break;
			}
			continue;
		}

		// object.call runs game code: a batch can be resent after a lost reply and wraps its steps in one
		// undo entry, neither of which holds for a function call.
		if (SubCommand == TEXT("object.call"))
		{
			EntryResult->SetBoolField(TEXT("success"), false);
			EntryResult->SetStringField(TEXT("error_code"), CortexErrorCodes::InvalidOperation);
			EntryResult->SetStringField(TEXT("error_message"),
				TEXT("object.call cannot run inside a batch; send it on its own or as a run_steps step"));
			EntryResult->SetNumberField(TEXT("timing_ms"), 0.0);
			ResultsArray.Add(MakeShared<FJsonValueObject>(EntryResult));
			bSawFailure = true;
			if (bStopOnError)
			{
				break;
			}
			continue;
		}

		TSharedPtr<FJsonObject> SubParams;
		const TSharedPtr<FJsonObject>* SubParamsPtr = nullptr;
		if ((*CmdObj)->TryGetObjectField(TEXT("params"), SubParamsPtr) && SubParamsPtr != nullptr)
		{
			SubParams = *SubParamsPtr;
		}
		else
		{
			SubParams = MakeShared<FJsonObject>();
		}

		// Deep-copy params to prevent mutation of original batch request
		TSharedPtr<FJsonObject> ParamsCopy = DeepCopyJsonObject(SubParams);

		// Resolve $ref strings in the copied params
		FString RefError;
		if (!ResolveObjectRefs(ParamsCopy, ResultsArray, Index, RefError))
		{
			// $ref resolution failed
			EntryResult->SetBoolField(TEXT("success"), false);
			EntryResult->SetStringField(TEXT("error_code"), CortexErrorCodes::BatchRefResolutionFailed);
			EntryResult->SetStringField(TEXT("error_message"), RefError);
			EntryResult->SetNumberField(TEXT("timing_ms"), 0.0);
			ResultsArray.Add(MakeShared<FJsonValueObject>(EntryResult));
			bSawFailure = true;
			if (bStopOnError)
			{
				break;
			}
			continue;
		}

		const double CmdStartTime = FPlatformTime::Seconds();
		FCortexCommandResult SubResult = Execute(SubCommand, ParamsCopy);
		const double CmdElapsed = (FPlatformTime::Seconds() - CmdStartTime) * 1000.0;

		if (SubResult.bIsDeferred)
		{
			SubResult = Error(
				CortexErrorCodes::InvalidOperation,
				TEXT("Deferred commands are not supported inside batch operations")
			);
		}

		EntryResult->SetBoolField(TEXT("success"), SubResult.bSuccess);
		EntryResult->SetNumberField(TEXT("timing_ms"), CmdElapsed);

		if (SubResult.bSuccess)
		{
			if (SubResult.Data.IsValid())
			{
				EntryResult->SetObjectField(TEXT("data"), SubResult.Data);
			}
			if (SubResult.Warnings.Num() > 0)
			{
				EntryResult->SetArrayField(TEXT("warnings"), WarningsToJson(SubResult.Warnings));
			}
		}
		else
		{
			EntryResult->SetStringField(TEXT("error_code"), SubResult.ErrorCode);
			EntryResult->SetStringField(TEXT("error_message"), SubResult.ErrorMessage);
			if (SubResult.ErrorDetails.IsValid())
			{
				EntryResult->SetObjectField(TEXT("details"), SubResult.ErrorDetails);
			}
			bSawFailure = true;
		}

		ResultsArray.Add(MakeShared<FJsonValueObject>(EntryResult));

		// Stop on error if requested and step failed
		if (bStopOnError && !SubResult.bSuccess)
		{
			if (bRollbackOnError)
			{
				const FCortexBatchRollbackResult RollbackResult = FCortexBatchScope::ExecuteRollback();
				const bool bVerified = bVerifyRollback ? RollbackResult.bVerified : false;
				Transaction.Cancel();

				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				TSharedPtr<FJsonObject> RollbackObj = MakeShared<FJsonObject>();
				RollbackObj->SetBoolField(TEXT("attempted"), true);
				RollbackObj->SetBoolField(TEXT("verified"), bVerified);
				Details->SetObjectField(TEXT("rollback"), RollbackObj);
				TArray<TSharedPtr<FJsonValue>> CreatedIds;
				for (const FString& NodeId : RollbackResult.CreatedNodeIds)
				{
					CreatedIds.Add(MakeShared<FJsonValueString>(NodeId));
				}
				Details->SetArrayField(TEXT("created_node_ids"), CreatedIds);
				TArray<TSharedPtr<FJsonValue>> Residual;
				for (const FString& Change : RollbackResult.ResidualChanges)
				{
					Residual.Add(MakeShared<FJsonValueString>(Change));
				}
				Details->SetArrayField(TEXT("residual_changes"), Residual);
				Details->SetArrayField(TEXT("results"), ResultsArray);

				return Error(
					bVerified ? SubResult.ErrorCode : CortexErrorCodes::DirtyEditorState,
					bVerified
						? FString::Printf(TEXT("Batch failed at step %d; rollback completed and verified"), Index)
						: TEXT("Batch failed and rollback could not be verified; the editor may be in a dirty state"),
					Details);
			}
			break;
		}
	}

	const double BatchElapsed = (FPlatformTime::Seconds() - BatchStartTime) * 1000.0;

	FString FirstFailureCode;
	bool bFoundFirstFailure = false;
	for (const TSharedPtr<FJsonValue>& Value : ResultsArray)
	{
		const TSharedPtr<FJsonObject>* Entry = nullptr;
		if (Value.IsValid() && Value->TryGetObject(Entry) && Entry != nullptr)
		{
			bool bOk = true;
			if ((*Entry)->TryGetBoolField(TEXT("success"), bOk) && !bOk && !bFoundFirstFailure)
			{
				bFoundFirstFailure = true;
				(*Entry)->TryGetStringField(TEXT("error_code"), FirstFailureCode);
			}
		}
	}

	if (bRollbackOnError && bSawFailure)
	{
		const FCortexBatchRollbackResult RollbackResult = FCortexBatchScope::ExecuteRollback();
		const bool bVerified = bVerifyRollback ? RollbackResult.bVerified : false;
		Transaction.Cancel();

		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		TSharedPtr<FJsonObject> RollbackObj = MakeShared<FJsonObject>();
		RollbackObj->SetBoolField(TEXT("attempted"), true);
		RollbackObj->SetBoolField(TEXT("verified"), bVerified);
		Details->SetObjectField(TEXT("rollback"), RollbackObj);
		TArray<TSharedPtr<FJsonValue>> CreatedIds;
		for (const FString& NodeId : RollbackResult.CreatedNodeIds)
		{
			CreatedIds.Add(MakeShared<FJsonValueString>(NodeId));
		}
		Details->SetArrayField(TEXT("created_node_ids"), CreatedIds);
		TArray<TSharedPtr<FJsonValue>> Residual;
		for (const FString& Change : RollbackResult.ResidualChanges)
		{
			Residual.Add(MakeShared<FJsonValueString>(Change));
		}
		Details->SetArrayField(TEXT("residual_changes"), Residual);
		Details->SetArrayField(TEXT("results"), ResultsArray);

		return Error(
			bVerified ? FirstFailureCode : CortexErrorCodes::DirtyEditorState,
			bVerified
				? TEXT("Batch failed; rollback completed and verified")
				: TEXT("Batch failed and rollback could not be verified; the editor may be in a dirty state"),
			Details);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("results"), ResultsArray);
	Data->SetNumberField(TEXT("count"), ResultsArray.Num());
	Data->SetNumberField(TEXT("total_timing_ms"), BatchElapsed);

	return Success(Data);
}

FCortexCommandResult FCortexCommandRouter::HandleGetStatus(const TSharedPtr<FJsonObject>& Params)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("connected"), true);
	Data->SetStringField(TEXT("plugin_version"), CortexPluginIdentity::GetVersionName());

	// Engine version
	Data->SetStringField(TEXT("engine_version"), FEngineVersion::Current().ToString());

	// Project name
	Data->SetStringField(TEXT("project_name"), FApp::GetProjectName());

	// Instances of one workspace share the project name; the full path tells them apart.
	Data->SetStringField(TEXT("project_path"), FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath()));

	// Subsystem availability
	TSharedPtr<FJsonObject> Subsystems = MakeShared<FJsonObject>();
	Subsystems->SetBoolField(TEXT("asset_registry"), IAssetRegistry::Get() != nullptr);
	Subsystems->SetBoolField(TEXT("gameplay_tags"), true);
	Subsystems->SetBoolField(TEXT("localization"), true);
	Data->SetObjectField(TEXT("subsystems"), Subsystems);

	{
		const FString CacheDir = FPaths::ProjectSavedDir() / TEXT("Cortex");
		auto CheckCacheFile = [&CacheDir](const FString& FileName) -> TSharedPtr<FJsonObject>
		{
			TSharedPtr<FJsonObject> CacheInfo = MakeShared<FJsonObject>();
			const FString FilePath = CacheDir / FileName;
			const FFileStatData StatData = IFileManager::Get().GetStatData(*FilePath);

			if (StatData.bIsValid)
			{
				CacheInfo->SetBoolField(TEXT("warm"), true);
				const double AgeSeconds =
					(FDateTime::UtcNow() - StatData.ModificationTime).GetTotalSeconds();
				CacheInfo->SetNumberField(TEXT("age_seconds"), FMath::RoundToInt(AgeSeconds));
			}
			else
			{
				CacheInfo->SetBoolField(TEXT("warm"), false);
			}

			return CacheInfo;
		};

		TSharedPtr<FJsonObject> Caches = MakeShared<FJsonObject>();
		Caches->SetObjectField(TEXT("reflect"), CheckCacheFile(TEXT("reflect-cache.json")));
		Caches->SetObjectField(TEXT("blueprint"), CheckCacheFile(TEXT("blueprint-cache.json")));
		Data->SetObjectField(TEXT("caches"), Caches);
	}

	return Success(Data);
}

FCortexCommandResult FCortexCommandRouter::HandleGetCapabilities(const TSharedPtr<FJsonObject>& Params)
{
	(void)Params;
	TSharedPtr<FJsonObject> Data = BuildCapabilitiesData(RegisteredDomains);

	const FString CachePath = FPaths::ProjectSavedDir() / TEXT("Cortex/capabilities-cache.json");
	if (bCapabilitiesCacheDirty || !FPaths::FileExists(CachePath))
	{
		WriteCapabilitiesCache();
	}

	return Success(Data);
}
