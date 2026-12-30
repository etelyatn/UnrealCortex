#include "CortexCoreCommandHandler.h"
#include "CortexCoreModule.h"
#include "CortexPluginIdentity.h"
#include "CortexCommandRouter.h"
#include "Operations/CortexAssetFingerprintOps.h"
#include "Operations/CortexAssetHygieneOps.h"
#include "Operations/CortexAssetImportOps.h"
#include "Operations/CortexDirtyPackageOps.h"
#include "Operations/CortexAssetDeletionOps.h"
#include "Operations/CortexAssetOps.h"
#include "CortexRedirectorOps.h"
#include "Operations/CortexShutdownOps.h"
#include "Containers/Ticker.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "HAL/PlatformMisc.h"
#include "HAL/FileManager.h"
#include "Misc/EngineVersion.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonSerializer.h"

namespace
{

FString BuildPluginBuildId()
{
	return FString::Printf(TEXT("%s-%u"),
		*CortexPluginIdentity::GetVersionName(), FEngineVersion::Current().GetChangelist());
}

/**
 * Splits a dotted `domain.command` name such as the `_command` an error response reports. Exactly one dot is
 * required: no domain, no command, or a command that still contains a dot is not a name any router serves.
 */
bool SplitDottedOperationName(const FString& Operation, FString& OutDomain, FString& OutCommand)
{
	int32 DotIndex = INDEX_NONE;
	if (!Operation.FindChar(TEXT('.'), DotIndex))
	{
		return false;
	}
	OutDomain = Operation.Left(DotIndex);
	OutCommand = Operation.Mid(DotIndex + 1);
	return !OutDomain.IsEmpty() && !OutCommand.IsEmpty() && !OutCommand.Contains(TEXT("."));
}
}

FCortexCommandResult FCortexCoreCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	if (Command == TEXT("get_operation_schema"))
	{
		return HandleOperationSchema(Params);
	}
	if (Command == TEXT("save_asset"))
	{
		return FCortexAssetOps::SaveAsset(Params);
	}
	if (Command == TEXT("open_asset"))
	{
		return FCortexAssetOps::OpenAsset(Params);
	}
	if (Command == TEXT("close_asset"))
	{
		return FCortexAssetOps::CloseAsset(Params);
	}
	if (Command == TEXT("reload_asset"))
	{
		return FCortexAssetOps::ReloadAsset(Params);
	}
	if (Command == TEXT("list_redirectors"))
	{
		return FCortexAssetOps::ListRedirectors(Params);
	}
	if (Command == TEXT("validate_assets"))
	{
		return FCortexAssetHygieneOps::ValidateAssets(Params);
	}
	if (Command == TEXT("get_asset_metadata"))
	{
		return FCortexAssetHygieneOps::GetAssetMetadata(Params);
	}
	if (Command == TEXT("set_asset_metadata"))
	{
		return FCortexAssetHygieneOps::SetAssetMetadata(Params);
	}
	if (Command == TEXT("diff_asset"))
	{
		return FCortexAssetHygieneOps::DiffAsset(Params);
	}
	if (Command == TEXT("fixup_redirectors"))
	{
		return FCortexRedirectorOps::FixupRedirectors(Params);
	}
	if (Command == TEXT("asset_fingerprint"))
	{
		return FCortexAssetFingerprintOps::AssetFingerprint(Params);
	}
	if (Command == TEXT("import_files"))
	{
		return FCortexAssetImportOps::ImportFiles(Params);
	}
	if (Command == TEXT("reimport"))
	{
		return FCortexAssetImportOps::Reimport(Params);
	}
	if (Command == TEXT("delete_asset"))
	{
		return FCortexAssetDeletionOps::DeleteAsset(Params);
	}
	if (Command == TEXT("delete_folder"))
	{
		return FCortexAssetDeletionOps::DeleteFolder(Params);
	}
	if (Command == TEXT("list_dirty_packages"))
	{
		return FCortexDirtyPackageOps::ListDirtyPackages(Params);
	}
	if (Command == TEXT("undo"))
	{
		return HandleUndo(Params);
	}
	if (Command == TEXT("shutdown"))
	{
		bool bForce = false;
		if (Params.IsValid())
		{
			Params->TryGetBoolField(TEXT("force"), bForce);
		}

		if (!bForce)
		{
			const TArray<FCortexDirtyPackageEntry> DirtyPackages = FCortexDirtyPackageOps::CollectDirtyPackages();
			if (DirtyPackages.Num() > 0)
			{
				// Refused before the exit is armed: the editor keeps running and nothing is discarded.
				return FCortexShutdownOps::BuildUnsavedChangesRefusal(DirtyPackages);
			}
		}

		if (!DeferredCallback)
		{
			// The exit tick reports its own re-check through this response; a route that cannot receive it must not exit.
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				TEXT("Shutdown requires the deferred response of the TCP command route"));
		}

		if (!FCortexShutdownOps::TryArmExit())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				TEXT("Shutdown already in progress"));
		}

		FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateLambda([bForce, Callback = MoveTemp(DeferredCallback)](float) -> bool
			{
				// Re-checks right before the exit: a package that became dirty since the request cancels it,
				// and the tick's refusal is delivered before the editor would have gone away.
				if (FCortexShutdownOps::RunExitTick(bForce, Callback))
				{
					FPlatformMisc::RequestExit(false);
				}
				return false;
			}),
			0.1f);

		FCortexCommandResult Deferred;
		Deferred.bIsDeferred = true;
		return Deferred;
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown core command: %s"), *Command)
	);
}

FCortexCommandResult FCortexCoreCommandHandler::HandleUndo(const TSharedPtr<FJsonObject>& Params)
{
	if (GEditor == nullptr || GEditor->Trans == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady,
			TEXT("core.undo requires the Unreal Editor"));
	}

	double StepsValue = 1.0;
	if (Params.IsValid() && Params->HasField(TEXT("steps")))
	{
		if (!Params->TryGetNumberField(TEXT("steps"), StepsValue)
			|| FMath::FloorToDouble(StepsValue) != StepsValue)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
				TEXT("steps must be an integer >= 1"));
		}
	}
	if (StepsValue < 1.0 || StepsValue > static_cast<double>(MAX_int32))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			TEXT("steps must be an integer >= 1"));
	}
	const int32 RequestedSteps = static_cast<int32>(StepsValue);

	bool bDryRun = false;
	if (Params.IsValid())
	{
		const TSharedPtr<FJsonValue> DryRunValue = Params->TryGetField(TEXT("dry_run"));
		if (DryRunValue.IsValid())
		{
			// JSON string values parse "true"/"false", which would silently turn a mistyped
			// report-only flag into a real undo; require the JSON boolean type.
			if (DryRunValue->Type != EJson::Boolean)
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
					TEXT("'dry_run' must be a boolean"));
			}
			bDryRun = DryRunValue->AsBool();
		}
	}

	// Undoing an open transaction would interleave history with in-flight edits; a batch is such a
	// transaction, so core.undo is never a batch step.
	if (GEditor->IsTransactionActive())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			TEXT("Cannot undo while a transaction is in progress"));
	}

	UTransactor* Trans = GEditor->Trans;
	FText CannotUndoReason;
	if (!bDryRun && !Trans->CanUndo(&CannotUndoReason))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			CannotUndoReason.IsEmpty() ? FString(TEXT("Nothing to undo")) : CannotUndoReason.ToString());
	}

	auto CountAvailableSteps = [Trans]() -> int32
	{
		const int32 QueueLength = Trans->GetQueueLength();
		const int32 UndoCount = Trans->GetUndoCount();
		int32 Available = FMath::Max(0, QueueLength - UndoCount);
		const int32 BarrierIndex = Trans->GetCurrentUndoBarrier();
		if (BarrierIndex != INDEX_NONE)
		{
			Available = FMath::Min(
				Available, FMath::Max(0, QueueLength - BarrierIndex - UndoCount));
		}
		return Available;
	};

	const int32 AvailableBefore = CountAvailableSteps();
	const int32 Planned = FMath::Min(RequestedSteps, AvailableBefore);

	TArray<TSharedPtr<FJsonValue>> Transactions;
	int32 Undone = 0;
	if (bDryRun)
	{
		Transactions.Reserve(Planned);
		const int32 QueueLength = Trans->GetQueueLength();
		const int32 UndoCount = Trans->GetUndoCount();
		for (int32 Index = 0; Index < Planned; ++Index)
		{
			const FTransaction* Transaction = Trans->GetTransaction(QueueLength - UndoCount - 1 - Index);
			TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("title"),
				Transaction != nullptr ? Transaction->GetTitle().ToString() : FString());
			Transactions.Add(MakeShared<FJsonValueObject>(Entry));
		}
	}
	else
	{
		Transactions.Reserve(Planned);
		for (int32 Index = 0; Index < Planned; ++Index)
		{
			const FTransaction* Transaction = Trans->GetTransaction(
				Trans->GetQueueLength() - Trans->GetUndoCount() - 1);
			const FString Title = Transaction != nullptr ? Transaction->GetTitle().ToString() : FString();
			if (!GEditor->UndoTransaction())
			{
				break;
			}
			TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("title"), Title);
			Transactions.Add(MakeShared<FJsonValueObject>(Entry));
			++Undone;
		}
	}

	const bool bComplete = bDryRun ? Planned == RequestedSteps : Undone == RequestedSteps;
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetNumberField(TEXT("requested_steps"), RequestedSteps);
	Data->SetNumberField(TEXT("undone"), Undone);
	Data->SetBoolField(TEXT("complete"), bComplete);
	Data->SetBoolField(TEXT("dry_run"), bDryRun);
	Data->SetArrayField(TEXT("transactions"), Transactions);
	Data->SetNumberField(TEXT("available_steps"), bDryRun ? AvailableBefore : CountAvailableSteps());
	Data->SetBoolField(TEXT("can_undo"), Trans->CanUndo());
	Data->SetBoolField(TEXT("can_redo"), Trans->CanRedo());
	if (!bComplete)
	{
		Data->SetStringField(TEXT("stopped_reason"), TEXT("undo_history_exhausted"));
	}
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexCoreCommandHandler::BuildOperationSchema(
	const FString& Domain, const FString& Command)
{
	const TArray<FCortexRegisteredDomain>& Registered = CommandRouter->GetRegisteredDomains();
	const FCortexRegisteredDomain* DomainEntry = nullptr;
	for (const FCortexRegisteredDomain& Entry : Registered)
	{
		if (Entry.Namespace == Domain)
		{
			DomainEntry = &Entry;
			break;
		}
	}

	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetStringField(TEXT("domain"), Domain);
	Details->SetStringField(TEXT("command"), Command);

	if (DomainEntry == nullptr)
	{
		const bool bCacheAdvertises = CacheAdvertisesCommand(Domain, Command);
		Details->SetBoolField(TEXT("cache_advertised"), bCacheAdvertises);
		Details->SetBoolField(TEXT("restart_or_reload_required"), bCacheAdvertises);
		Details->SetStringField(TEXT("suggested_action"),
			TEXT("Restart the Unreal Editor with the rebuilt UnrealCortex plugin, or reload the plugin, then re-verify with core.get_operation_schema."));
		return FCortexCommandRouter::Error(CortexErrorCodes::CapabilityCommandNotFound,
			TEXT("Domain not registered by the live editor"), Details);
	}

	const TArray<FCortexCommandInfo> Commands = DomainEntry->Handler->GetSupportedCommands();
	const FCortexCommandInfo* CommandInfo = nullptr;
	for (const FCortexCommandInfo& CmdInfo : Commands)
	{
		if (CmdInfo.Name == Command)
		{
			CommandInfo = &CmdInfo;
			break;
		}
	}

	if (CommandInfo == nullptr)
	{
		const bool bCacheAdvertises = CacheAdvertisesCommand(Domain, Command);
		Details->SetBoolField(TEXT("cache_advertised"), bCacheAdvertises);
		Details->SetBoolField(TEXT("restart_or_reload_required"), bCacheAdvertises);
		Details->SetStringField(TEXT("suggested_action"),
			TEXT("Restart the Unreal Editor with the rebuilt UnrealCortex plugin, or reload the plugin, then re-verify with core.get_operation_schema."));
		return FCortexCommandRouter::Error(CortexErrorCodes::CapabilityCommandNotFound,
			TEXT("Command not registered by the live editor"), Details);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("source"), TEXT("live_editor"));
	Data->SetStringField(TEXT("editor_instance_id"),
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore")).GetInstanceId());
	Data->SetStringField(TEXT("plugin_build_id"), BuildPluginBuildId());
	Data->SetStringField(TEXT("domain"), Domain);
	Data->SetStringField(TEXT("command"), Command);
	Data->SetStringField(TEXT("description"), CommandInfo->Description);
	Data->SetStringField(TEXT("router"), Domain + TEXT("_cmd"));

	TArray<TSharedPtr<FJsonValue>> ParamArray;
	for (const FCortexParamInfo& ParamInfo : CommandInfo->Params)
	{
		ParamArray.Add(MakeShared<FJsonValueObject>(CommandInfo->BuildParamJson(ParamInfo)));
	}
	Data->SetArrayField(TEXT("params"), ParamArray);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexCoreCommandHandler::HandleOperationSchema(const TSharedPtr<FJsonObject>& Params)
{
	if (!Params.IsValid())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			TEXT("Missing required params: domain and command, operation, or operations"));
	}

	const bool bHasOperation = Params->HasField(TEXT("operation"));
	const bool bHasSplitFields = Params->HasField(TEXT("domain")) || Params->HasField(TEXT("command"));
	if (bHasOperation && bHasSplitFields)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			TEXT("'operation' is exclusive with domain/command"));
	}

	const bool bHasOperations = Params->HasField(TEXT("operations"));
	if (bHasOperations && (bHasSplitFields || bHasOperation))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			TEXT("'operations' is exclusive with domain/command/operation"));
	}

	if (bHasOperations)
	{
		const TArray<TSharedPtr<FJsonValue>>* Operations = nullptr;
		if (!Params->TryGetArrayField(TEXT("operations"), Operations) || Operations == nullptr || Operations->IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
				TEXT("'operations' must be a non-empty array of {domain, command} or {operation} objects"));
		}
		if (Operations->Num() > FCortexCommandRouter::MaxBatchSize)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::BatchLimitExceeded,
				FString::Printf(TEXT("Batch size %d exceeds maximum of %d"),
					Operations->Num(), FCortexCommandRouter::MaxBatchSize));
		}

		TArray<TSharedPtr<FJsonValue>> Entries;
		Entries.Reserve(Operations->Num());
		for (const TSharedPtr<FJsonValue>& OperationValue : *Operations)
		{
			const TSharedPtr<FJsonObject>* Operation = nullptr;
			if (!OperationValue.IsValid() || !OperationValue->TryGetObject(Operation)
				|| Operation == nullptr || !(*Operation).IsValid())
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
					TEXT("'operations' entries must be objects naming a command (operation, or domain and command)"));
			}

			const TSharedPtr<FJsonValue> DomainValue = (*Operation)->TryGetField(TEXT("domain"));
			const TSharedPtr<FJsonValue> CommandValue = (*Operation)->TryGetField(TEXT("command"));
			const TSharedPtr<FJsonValue> EntryOperationValue = (*Operation)->TryGetField(TEXT("operation"));

			FString EntryDomain;
			FString EntryCommand;
			if (EntryOperationValue.IsValid())
			{
				if (DomainValue.IsValid() || CommandValue.IsValid())
				{
					return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("'operations' entries take operation or domain/command, not both"));
				}
				const FString Dotted = EntryOperationValue->Type == EJson::String ? EntryOperationValue->AsString() : FString();
				if (EntryOperationValue->Type != EJson::String
					|| !SplitDottedOperationName(Dotted, EntryDomain, EntryCommand))
				{
					return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("'operations' entries must have a dotted operation 'domain.command'"));
				}
			}
			else
			{
				if (!DomainValue.IsValid() || DomainValue->Type != EJson::String
					|| !CommandValue.IsValid() || CommandValue->Type != EJson::String)
				{
					return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("'operations' entries must have string domain and command, or a dotted operation"));
				}
				EntryDomain = DomainValue->AsString();
				EntryCommand = CommandValue->AsString();
				if (EntryDomain.IsEmpty() || EntryCommand.IsEmpty())
				{
					return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("'operations' entries must have non-empty domain and command"));
				}
			}

			const FCortexCommandResult EntryResult = BuildOperationSchema(EntryDomain, EntryCommand);
			if (EntryResult.bSuccess && EntryResult.Data.IsValid())
			{
				Entries.Add(MakeShared<FJsonValueObject>(EntryResult.Data));
				continue;
			}

			TSharedPtr<FJsonObject> ErrorObject = MakeShared<FJsonObject>();
			ErrorObject->SetStringField(TEXT("code"), EntryResult.ErrorCode);
			ErrorObject->SetStringField(TEXT("message"), EntryResult.ErrorMessage);
			if (EntryResult.ErrorDetails.IsValid())
			{
				ErrorObject->SetObjectField(TEXT("details"), EntryResult.ErrorDetails);
			}
			TSharedPtr<FJsonObject> ErrorEntry = MakeShared<FJsonObject>();
			ErrorEntry->SetStringField(TEXT("domain"), EntryDomain);
			ErrorEntry->SetStringField(TEXT("command"), EntryCommand);
			ErrorEntry->SetObjectField(TEXT("error"), ErrorObject);
			Entries.Add(MakeShared<FJsonValueObject>(ErrorEntry));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("source"), TEXT("live_editor"));
		Data->SetStringField(TEXT("editor_instance_id"),
			FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore")).GetInstanceId());
		Data->SetStringField(TEXT("plugin_build_id"), BuildPluginBuildId());
		Data->SetNumberField(TEXT("count"), Entries.Num());
		Data->SetArrayField(TEXT("operations"), Entries);
		return FCortexCommandRouter::Success(Data);
	}

	FString Domain;
	FString Command;
	if (bHasOperation)
	{
		const TSharedPtr<FJsonValue> OperationValue = Params->TryGetField(TEXT("operation"));
		if (!OperationValue.IsValid() || OperationValue->Type != EJson::String)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
				TEXT("'operation' must be a string dotted 'domain.command' name, e.g. blueprint.search"));
		}
		if (!SplitDottedOperationName(OperationValue->AsString(), Domain, Command))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
				TEXT("'operation' must be a dotted 'domain.command' name, e.g. blueprint.search"));
		}
		return BuildOperationSchema(Domain, Command);
	}
	if (!Params->TryGetStringField(TEXT("domain"), Domain) || Domain.IsEmpty())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			TEXT("Missing required param: domain (or a dotted operation)"));
	}
	if (!Params->TryGetStringField(TEXT("command"), Command) || Command.IsEmpty())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			TEXT("Missing required param: command (or a dotted operation)"));
	}
	return BuildOperationSchema(Domain, Command);
}

bool FCortexCoreCommandHandler::CacheAdvertisesCommand(const FString& Domain, const FString& Command) const
{
	const FString CachePath = FPaths::ProjectSavedDir() / TEXT("Cortex/capabilities-cache.json");
	FString JsonString;
	if (!FFileHelper::LoadFileToString(JsonString, *CachePath))
	{
		return false;
	}
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonString);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return false;
	}
	const TSharedPtr<FJsonObject>* DomainsObj = nullptr;
	if (!Root->TryGetObjectField(TEXT("domains"), DomainsObj) || DomainsObj == nullptr)
	{
		return false;
	}
	const TSharedPtr<FJsonObject>* DomainObj = nullptr;
	if (!(*DomainsObj)->TryGetObjectField(Domain, DomainObj) || DomainObj == nullptr)
	{
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* Commands = nullptr;
	if (!(*DomainObj)->TryGetArrayField(TEXT("commands"), Commands) || Commands == nullptr)
	{
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Commands)
	{
		const TSharedPtr<FJsonObject>* Cmd = nullptr;
		if (Value.IsValid() && Value->TryGetObject(Cmd) && Cmd != nullptr)
		{
			FString Name;
			if ((*Cmd)->TryGetStringField(TEXT("name"), Name) && Name == Command)
			{
				return true;
			}
		}
	}
	return false;
}

TArray<FCortexCommandInfo> FCortexCoreCommandHandler::GetSupportedCommands() const
{
	return {
		FCortexCommandInfo{ TEXT("get_operation_schema"), TEXT("Return the live editor's construction contract for one command or a batch of lookups. A command can be named as domain plus command or as one dotted operation name, e.g. the `_command` value an error response reports") }
			.Optional(TEXT("domain"), TEXT("string"), TEXT("Domain namespace, e.g. graph (single lookup; with command)"))
			.Optional(TEXT("command"), TEXT("string"), TEXT("Command name, e.g. add_node (single lookup; with domain)"))
			.Optional(TEXT("operation"), TEXT("string"), TEXT("Dotted domain.command name, e.g. blueprint.search (single lookup; exclusive with domain, command and operations)"))
			.Optional(TEXT("operations"), TEXT("array"), TEXT("Batch form: [{domain, command} or {operation}, ...] (max 200); exclusive with domain/command/operation, per-entry errors returned inline")),
		FCortexCommandInfo{ TEXT("save_asset"), TEXT("Save asset(s) to disk") }
			.OptionalBatchItems(
				TEXT("Batch items with target, force, dry_run, expected_fingerprint"),
				TEXT("asset_path"),
				{
					{TEXT("force"), TEXT("boolean"), false, TEXT("Save even when the asset is not dirty")},
					{TEXT("dry_run"), TEXT("boolean"), false, TEXT("Preview which assets would be saved")}
				})
			.OptionalExpectedFingerprint()
			.Optional(TEXT("asset_path"), TEXT("string"), TEXT("Asset path, paths, or glob to save; required unless items is used"))
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Save even when the asset is not dirty"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview which assets would be saved")),
		FCortexCommandInfo{ TEXT("open_asset"), TEXT("Open asset editor tab(s)") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path, paths, or glob to open"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview which assets would be opened")),
		FCortexCommandInfo{ TEXT("close_asset"), TEXT("Close asset editor tab(s)") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path, paths, or glob to close"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save dirty assets before closing"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview which assets would be closed")),
		FCortexCommandInfo{ TEXT("reload_asset"), TEXT("Discard changes and reload asset(s) from disk") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path, paths, or glob to reload"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview which assets would be reloaded")),
		FCortexCommandInfo{ TEXT("list_redirectors"), TEXT("Read-only listing of the redirectors under a content folder: per redirector its object path, destination (from the registry tag; a redirector without one is loaded) and the packages that still reference it. Scans the folder synchronously; nothing is fixed up, deleted or saved") }
			.Required(TEXT("path"), TEXT("string"), TEXT("Content folder, for example /Game/Ripper"))
			.Optional(TEXT("recursive"), TEXT("boolean"), TEXT("Include subfolders (default true)"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("validate_assets"), TEXT("Run the editor Data Validation subsystem over assets or a content folder, including project validators. Results are paged by asset (limit/offset) before validation; fix applies validator FFixTokens to the returned page (one-shot, refused inside batch_query) and reports applied/planned fixes, dirty-marked packages and any packages saved by the fixers. dry_run previews fixes without applying. Read-only forms use native limit/offset paging.") }
			.Optional(TEXT("assets"), TEXT("array"), TEXT("Asset paths to validate; mutually exclusive with path (one of assets or path is required)"))
			.Optional(TEXT("path"), TEXT("string"), TEXT("Content folder to discover and validate assets from; mutually exclusive with assets"))
			.Optional(TEXT("recursive"), TEXT("boolean"), TEXT("With path: include subfolders (default true)"))
			.Optional(TEXT("fix"), TEXT("boolean"), TEXT("Apply validator fix tokens to the returned page (default false); refused inside batch_query unless dry_run is true"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("With fix: report planned fixes without applying (default false)"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Assets per page, 1..200 (default 50)"))
			.Optional(TEXT("offset"), TEXT("number"), TEXT("Assets to skip in the sorted match list before validation (default 0)")),
		FCortexCommandInfo{ TEXT("get_asset_metadata"), TEXT("Read the asset registry tags the editor holds for an asset: asset class, package path and stored tag values. Not actor Tags.") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Exact asset object path, or package path when the package has one asset"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("set_asset_metadata"), TEXT("Set writable asset registry tags on an asset (properties marked AssetRegistrySearchable, or BlueprintDescription/BlueprintCategory/BlueprintDisplayName on a Blueprint). Derived/read-only tags and instanced sub-object metadata are refused with a reason; changes are transactional and undoable, and stay unsaved until core.save_asset.") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Exact asset object path, or package path when the package has one asset"))
			.Required(TEXT("tags"), TEXT("object"), TEXT("Map of writable asset registry tag name to JSON value"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Preview changed tags without mutating (default false)"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("diff_asset"), TEXT("Structured deterministic property diff between two assets (reflected property paths for same-class assets, DataTable rows, or top-level export text for class mismatch). detail=summary omits old/new values.") }
			.Required(TEXT("asset_a"), TEXT("string"), TEXT("First asset path"))
			.Required(TEXT("asset_b"), TEXT("string"), TEXT("Second asset path"))
			.Optional(TEXT("detail"), TEXT("string"), TEXT("summary (paths/kinds only) or full (include old/new; default full)"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("fixup_redirectors"), TEXT("Inspect or fix up redirectors under a content folder. dry_run reports unreferenced/referenced counts and referencer packages without changing anything. Real runs force-delete unreferenced redirectors; referenced redirectors are refused before mutation because Unreal's fixup requires its interactive Report dialog. Requires a writable mounted content path.") }
			.Required(TEXT("path"), TEXT("string"), TEXT("Content folder to scan"))
			.Optional(TEXT("recursive"), TEXT("boolean"), TEXT("Include subfolders (default true)"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Report classification and referencer packages without changing anything (default false)"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("asset_fingerprint"), TEXT("Read fingerprint metadata for asset path(s)") }
			.Required(TEXT("paths"), TEXT("array"), TEXT("Asset paths to fingerprint")),
		FCortexCommandInfo{ TEXT("import_files"), TEXT("Import asset files from disk (fbx, gltf, glb and obj meshes and animations, images, sounds) into a content folder. A wrong file, name or option, or an existing asset without replace_existing, refuses the whole call before anything is imported; an importer failure is reported per file. Not undoable; refused inside batch_query unless dry_run") }
			.Required(TEXT("files"), TEXT("array"), TEXT("Source file paths: absolute, or relative to the project directory"))
			.Required(TEXT("destination"), TEXT("string"), TEXT("Writable content folder, for example /Game/Textures"))
			.Optional(TEXT("asset_name"), TEXT("string"), TEXT("Asset name; only with one file (default: the file name)"))
			.Optional(TEXT("replace_existing"), TEXT("boolean"), TEXT("Overwrite assets that already exist (default false)"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Report target asset paths and whether they exist; import nothing"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the imported packages (default false)"))
			.Optional(TEXT("texture"), TEXT("object"), TEXT("For the image files: {compression: TC_*, srgb: bool, lod_group: TEXTUREGROUP_*}"))
			.Optional(TEXT("fbx"), TEXT("object"), TEXT("For the FBX files: {mesh_type: static|skeletal|animation (required), skeleton (asset path, required for animation), import_materials, import_textures, import_animations, combine_meshes}"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("reimport"), TEXT("Reimport an asset from its recorded source file. Refused when the asset has no import source or the file is missing. Not undoable; refused inside batch_query unless dry_run") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset to reimport"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Report the source files; reimport nothing"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the asset afterwards (default false)"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("delete_asset"), TEXT("Delete one asset and its package file. Refuses non-writable content mounts and, without force, assets that other packages still reference") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Full asset path to delete"))
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Delete even when other packages reference the asset; their references become null")),
		FCortexCommandInfo{ TEXT("delete_folder"), TEXT("Delete every asset in a folder and their package files in one batch. Refuses non-writable content mounts, content roots such as /Game, and, without force, assets referenced from outside the folder") }
			.Required(TEXT("folder_path"), TEXT("string"), TEXT("Folder path to delete"))
			.Optional(TEXT("recursive"), TEXT("boolean"), TEXT("Delete assets in subfolders as well"))
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Delete even when packages outside the folder reference its assets")),
		FCortexCommandInfo{ TEXT("list_dirty_packages"), TEXT("Read-only listing of the loaded packages with unsaved changes: count and packages [{package, file}] (file is empty for never-saved packages). Never-saved packages (such as a new /Temp/Untitled level) are listed with an empty file. Transient, in-memory (/Memory/), script and PIE packages are excluded; no dirty flag is touched") }
			.StrictParams(),
		FCortexCommandInfo{ TEXT("undo"), TEXT("Undo the most recent editor transaction(s) without the UI. Refuses while a transaction is in progress or when core.undo runs inside a batch. dry_run reports the affected titles without changing anything. Undo reverts recorded edits; asset creation and files already saved to disk are not rolled back") }
			.Optional(TEXT("steps"), TEXT("integer"), TEXT("Number of most-recent entries to undo (default 1, minimum 1); when fewer are available it undoes what exists and reports complete=false"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Report the affected transaction titles and available_steps without undoing"))
			.StrictParams(),
		FCortexCommandInfo{ TEXT("shutdown"), TEXT("Gracefully shut down the editor. Without force, packages with unsaved changes refuse the shutdown with UNSAVED_CHANGES (details.dirty_packages, details.count) and the editor keeps running; the check runs again on the exit tick right before the exit, so a package that becomes dirty meanwhile cancels the shutdown with the same refusal. The answer is deferred until that tick; a batch step or any route without a deferred callback is refused with INVALID_OPERATION, unless unsaved changes refuse it first, and arms no exit. A play or simulate session running in the editor process is ended first. Without force, it keeps running when packages are already unsaved, and changes that its end leaves unsaved refuse the shutdown although it has ended") }
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Discard dirty packages and exit (default false); the response lists discarded_packages")),
		FCortexCommandInfo{ TEXT("run_steps"), TEXT("Run commands and waits one after another across editor ticks and answer once: a playtest chain such as click, wait for a log line, assert, screenshot. Unlike batch_query it runs deferred commands, has no shared transaction and no rollback") }
			.Required(TEXT("steps"), TEXT("array"), TEXT("1 to 200 steps, each {command, params, expect?} or {wait: {qa.wait_for params}}; expect maps a reply path (items.0.id) to the value it must hold, else the step fails; $steps[N].data.x refers to an earlier result"))
			.Optional(TEXT("stop_on_error"), TEXT("boolean"), TEXT("Stop at the first failed or unsatisfied step (default true)"))
			.Optional(TEXT("timeout_seconds"), TEXT("number"), TEXT("Wall-clock budget of the whole chain, above 0 and at most 600 (default 60)")),
		FCortexCommandInfo{ TEXT("batch_query"), TEXT("Alias for batch — execute multiple commands in a single transaction with optional graph rollback") }
			.Optional(TEXT("label"), TEXT("string"), TEXT("Optional undo entry title for the batch transaction; omitted keeps 'Cortex: Batch (N commands)'"))
			.Optional(TEXT("commands"), TEXT("array"), TEXT("Array of command objects; either commands or steps is required"))
			.Optional(TEXT("steps"), TEXT("array"), TEXT("Alias for commands; either commands or steps is required"))
			.Optional(TEXT("stop_on_error"), TEXT("boolean"), TEXT("Stop processing on first failure"))
			.Optional(TEXT("rollback_on_error"), TEXT("boolean"), TEXT("Revert nodes/connections created in this batch on failure"))
			.Optional(TEXT("verify_rollback"), TEXT("boolean"), TEXT("Verify rollback removed all created nodes/connections; unverified rollback returns DIRTY_EDITOR_STATE")),
	};
}
