#include "Operations/CortexEditorPIEOps.h"
#include "Operations/CortexEditorCursorOps.h"
#include "Operations/CortexEditorBlueprintDebuggerOps.h"
#include "CortexEditorPIEState.h"
#include "CortexEditorModule.h"
#include "CortexCommandRouter.h"
#include "CortexPlaytestSaves.h"
#include "Editor.h"
#include "Editor/EditorEngine.h"
#include "Engine/Blueprint.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "HAL/FileManager.h"
#include "LevelEditor.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/PackageName.h"
#include "Containers/Ticker.h"
#include "Settings/LevelEditorPlaySettings.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UObjectIterator.h"

namespace
{
const TCHAR* const AllowErroredBlueprintsParam = TEXT("allow_errored_blueprints");

/** PIE transitions report their result only through the deferred callback; without one the caller could never learn it. */
FCortexCommandResult MissingCallbackError(const TCHAR* Command)
{
	return FCortexCommandRouter::Error(
		CortexErrorCodes::InvalidOperation,
		FString::Printf(TEXT("%s requires a deferred response callback and cannot run inside core.batch"), Command));
}

enum class ECortexPIELaunchMode : uint8
{
	SelectedViewport,
	NewWindow,
};

/** Reads `mode`: selected_viewport (default) or new_window. Any other value is refused before PIE state changes. */
bool TryReadLaunchMode(const TSharedPtr<FJsonObject>& Params, ECortexPIELaunchMode& OutMode, FCortexCommandResult& OutError)
{
	OutMode = ECortexPIELaunchMode::SelectedViewport;
	if (!Params.IsValid() || !Params->HasField(TEXT("mode")))
	{
		return true;
	}

	FString Mode;
	if (!Params->TryGetStringField(TEXT("mode"), Mode))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("mode must be a string: selected_viewport or new_window"));
		return false;
	}
	if (Mode == TEXT("selected_viewport"))
	{
		return true;
	}
	if (Mode == TEXT("new_window"))
	{
		OutMode = ECortexPIELaunchMode::NewWindow;
		return true;
	}

	OutError = FCortexCommandRouter::Error(
		CortexErrorCodes::InvalidField,
		FString::Printf(TEXT("Invalid mode: %s (expected selected_viewport or new_window)"), *Mode));
	return false;
}

/** Reads `allow_errored_blueprints`. A copied reference such as Blueprint'/Game/A/BP_X.BP_X' is reduced to its path. */
bool TryReadAllowedErroredBlueprints(
	const TSharedPtr<FJsonObject>& Params, TSet<FString>& OutPaths, FCortexCommandResult& OutError)
{
	OutPaths.Reset();
	if (!Params.IsValid() || !Params->HasField(AllowErroredBlueprintsParam))
	{
		return true;
	}

	const TArray<TSharedPtr<FJsonValue>>* Paths = nullptr;
	bool bValid = Params->TryGetArrayField(AllowErroredBlueprintsParam, Paths) && Paths != nullptr;
	if (bValid)
	{
		for (const TSharedPtr<FJsonValue>& Value : *Paths)
		{
			// TryGetString would also turn numbers and booleans into text: only a JSON string counts.
			const FString Path = Value.IsValid() && Value->Type == EJson::String
				? FPackageName::ExportTextPathToObjectPath(Value->AsString()) : FString();
			if (!FPackageName::IsValidTextForLongPackageName(FPackageName::ObjectPathToPackageName(Path)))
			{
				bValid = false;
				break;
			}
			OutPaths.Add(Path);
		}
	}
	if (!bValid)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("%s must be an array of Blueprint asset paths, for example [\"/Game/Folder/BP_Name\"]"), AllowErroredBlueprintsParam));
	}
	return bValid;
}

/** What `save_dir` and `save_seed` ask for. */
struct FPlaytestSaveRequest
{
	bool bIsolated = false;
	FString Seed;
};

/** Why an isolated playtest cannot be promised here; refusing beats running it on the real saves. */
bool CanIsolateSaves(FCortexCommandResult& OutError)
{
#if UE_VERSION_OLDER_THAN(5, 8, 0)
	OutError = FCortexCommandRouter::Error(
		CortexErrorCodes::UnsupportedOperation,
		TEXT("save_dir isolated needs Unreal Engine 5.8 or newer"));
	return false;
#else
	if (!FCortexPlaytestSaves::UsesFileSaveSystem())
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("save_dir isolated needs the engine's file-based save system; this project or platform uses another one"));
		return false;
	}
	if (!FCortexPlaytestSaves::RunsInThisProcess(*GetDefault<ULevelEditorPlaySettings>()))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::PIEModeUnsupported,
			TEXT("save_dir isolated covers this editor process only; turn on Run Under One Process in the play settings"));
		return false;
	}
	return true;
#endif
}

/** Reads `save_dir` (project by default, isolated when restarting an isolated session) and `save_seed`. */
bool TryReadSaveRequest(const TSharedPtr<FJsonObject>& Params, bool bDefaultIsolated, FPlaytestSaveRequest& OutRequest, FCortexCommandResult& OutError)
{
	OutRequest = FPlaytestSaveRequest();
	OutRequest.bIsolated = bDefaultIsolated;
	const auto Refuse = [&OutError](const FString& Message)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
		return false;
	};

	const TSharedPtr<FJsonValue> SaveDir = Params.IsValid() ? Params->TryGetField(TEXT("save_dir")) : nullptr;
	if (SaveDir.IsValid())
	{
		const FString Value = SaveDir->Type == EJson::String ? SaveDir->AsString() : FString();
		if (Value != TEXT("project") && Value != TEXT("isolated"))
		{
			return Refuse(TEXT("save_dir must be project or isolated"));
		}
		OutRequest.bIsolated = Value == TEXT("isolated");
	}

	const TSharedPtr<FJsonValue> Seed = Params.IsValid() ? Params->TryGetField(TEXT("save_seed")) : nullptr;
	if (!Seed.IsValid())
	{
		return true;
	}
	if (!OutRequest.bIsolated)
	{
		return Refuse(TEXT("save_seed needs save_dir isolated"));
	}
	const FString Name = Seed->Type == EJson::String ? Seed->AsString() : FString();
	const FString SeedSets = FCortexPlaytestSaves::FFolders::Project().SeedSets;
	if (!FCortexPlaytestSaves::IsValidSeedName(Name) || !IFileManager::Get().DirectoryExists(*(SeedSets / Name)))
	{
		return Refuse(FString::Printf(TEXT("save_seed must name a folder in %s, using letters, digits, _ and -"), *SeedSets));
	}
	OutRequest.Seed = Name;
	return true;
}

/** One loaded Blueprint that would stop Play in Editor at a modal engine prompt. */
struct FPIEPreflightBlueprint
{
	TWeakObjectPtr<UBlueprint> Blueprint;
	FString AssetPath;
	FString Name;
};

/** Every loaded Blueprint the engine's pre-play pass looks at and that matches, sorted by path. */
void CollectPreflightBlueprints(TArray<FPIEPreflightBlueprint>& OutBlueprints, TFunctionRef<bool(const UBlueprint&)> Matches)
{
	OutBlueprints.Reset();
	for (TObjectIterator<UBlueprint> It; It; ++It)
	{
		UBlueprint* Blueprint = *It;
		if (!IsValid(Blueprint) || Blueprint->HasAnyFlags(RF_ClassDefaultObject)
			|| Blueprint->GetPackage()->HasAnyPackageFlags(PKG_ForDiffing) || !Matches(*Blueprint))
		{
			continue;
		}
		FPIEPreflightBlueprint& Entry = OutBlueprints.AddDefaulted_GetRef();
		Entry.Blueprint = Blueprint;
		Entry.AssetPath = Blueprint->GetPathName();
		Entry.Name = Blueprint->GetName();
	}
	OutBlueprints.Sort([](const FPIEPreflightBlueprint& Left, const FPIEPreflightBlueprint& Right)
	{
		return Left.AssetPath < Right.AssetPath;
	});
}

/**
 * The engine's pre-play pass opens a modal "Blueprints have compile errors" dialog for every loaded Blueprint in
 * BS_Error (PlayLevel.cpp: ResolveDirtyBlueprints collects them, ShowCompilationErrorsDialog asks the user). A modal
 * dialog runs a nested message loop on the game thread, so the queued play session never reaches its callback and the
 * deferred response never arrives - the client times out and every later command stalls behind the same game thread.
 * Collecting them first lets start_pie refuse instead of entering that state. As in the engine's own scan, a Blueprint
 * whose errors were already accepted (bDisplayCompilePIEWarning cleared until its next compile) opens no prompt, except a
 * level Blueprint: the engine compiles that again for every session while it has errors.
 */
void CollectPIEPreflightBlueprints(TArray<FPIEPreflightBlueprint>& OutBlueprints)
{
	CollectPreflightBlueprints(OutBlueprints, [](const UBlueprint& Blueprint)
	{
		return Blueprint.Status == BS_Error
			&& (Blueprint.bDisplayCompilePIEWarning || FBlueprintEditorUtils::IsLevelScriptBlueprint(&Blueprint));
	});
}

/**
 * Compiles what the engine would compile before play (PlayLevel.cpp: ResolveDirtyBlueprints). That pass prompts for every
 * Blueprint that fails in it, accepted before or not, so the failures have to be known before a session is queued.
 * Nothing is saved: the Save on Compile preference could write packages for a refused request, or open a checkout prompt.
 */
void CompileBlueprintsBeforePlay()
{
	TArray<FPIEPreflightBlueprint> Uncompiled;
	CollectPreflightBlueprints(Uncompiled, [](const UBlueprint& Blueprint)
	{
		return !Blueprint.IsUpToDate() && Blueprint.Status != BS_Unknown
			&& (Blueprint.IsPossiblyDirty() || FBlueprintEditorUtils::IsLevelScriptBlueprint(&Blueprint))
			&& !FBlueprintEditorUtils::IsDataOnlyBlueprint(&Blueprint);
	});
	for (const FPIEPreflightBlueprint& Entry : Uncompiled)
	{
		// An earlier compile in this loop can have compiled this one as a dependent.
		UBlueprint* const Blueprint = Entry.Blueprint.Get();
		if (Blueprint != nullptr && !Blueprint->IsUpToDate())
		{
			UE_LOG(LogCortexEditor, Log, TEXT("start_pie compiles %s before play"), *Entry.AssetPath);
			FKismetEditorUtilities::CompileBlueprint(
				Blueprint, EBlueprintCompileOptions::SkipSave | EBlueprintCompileOptions::SkipGarbageCollection);
		}
	}
	if (Uncompiled.Num() > 0)
	{
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	}
}

/** Whether the list names this Blueprint by its package, its asset path or its generated class. */
bool IsBlueprintListed(const TSet<FString>& Paths, const FPIEPreflightBlueprint& Entry)
{
	const UBlueprint* const Blueprint = Entry.Blueprint.Get();
	return Paths.Contains(Entry.AssetPath) || Paths.Contains(FPackageName::ObjectPathToPackageName(Entry.AssetPath))
		|| (Blueprint != nullptr && Blueprint->GeneratedClass != nullptr && Paths.Contains(Blueprint->GeneratedClass->GetPathName()));
}

FString JoinPreflightNames(const TArray<FPIEPreflightBlueprint>& Blueprints)
{
	constexpr int32 MaxNamedInMessage = 5;
	TArray<FString> Named;
	for (int32 Index = 0; Index < Blueprints.Num() && Index < MaxNamedInMessage; ++Index)
	{
		Named.Add(Blueprints[Index].AssetPath);
	}
	return FString::Join(Named, TEXT(", ")) + (Blueprints.Num() > MaxNamedInMessage ? TEXT(", ...") : TEXT(""));
}

FCortexCommandResult PreflightError(const FString& Message, const TArray<FPIEPreflightBlueprint>& Blueprints)
{
	TArray<TSharedPtr<FJsonValue>> Entries;
	Entries.Reserve(Blueprints.Num());
	for (const FPIEPreflightBlueprint& Blueprint : Blueprints)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("asset_path"), Blueprint.AssetPath);
		Entry->SetStringField(TEXT("name"), Blueprint.Name);
		Entries.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetNumberField(TEXT("count"), Blueprints.Num());
	Details->SetArrayField(TEXT("blueprints"), Entries);
	return FCortexCommandRouter::Error(CortexErrorCodes::CompileFailed, Message, Details);
}
}

FCortexCommandResult FCortexEditorPIEOps::GetPIEState(const FCortexEditorPIEState& PIEState)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("state"), FCortexEditorPIEState::StateToString(PIEState.GetState()));
	Data->SetBoolField(TEXT("is_active"), PIEState.IsActive());
	Data->SetBoolField(TEXT("is_transition"), PIEState.IsInTransition());
	FCortexEditorCursorOps::WritePIEWindowDiagnostics(Data, FCortexEditorCursorOps::InspectPIEWindowState());
	FCortexPlaytestSaves::WriteReply(*Data);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexEditorPIEOps::StartPIE(
	FCortexEditorPIEState& PIEState,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback,
	bool bKeepIsolatedSaves)
{
	ECortexPIELaunchMode LaunchMode = ECortexPIELaunchMode::SelectedViewport;
	FCortexCommandResult ModeError;
	if (!TryReadLaunchMode(Params, LaunchMode, ModeError))
	{
		return ModeError;
	}

	bool bDisableBlueprintBreakpoints = false;
	if (!FCortexEditorBlueprintDebuggerOps::TryReadBoolParam(
			Params, TEXT("disable_blueprint_breakpoints"), false, bDisableBlueprintBreakpoints, ModeError))
	{
		return ModeError;
	}

	TSet<FString> AllowedErroredPaths;
	if (!TryReadAllowedErroredBlueprints(Params, AllowedErroredPaths, ModeError))
	{
		return ModeError;
	}

	FPlaytestSaveRequest Saves;
	if (!TryReadSaveRequest(Params, bKeepIsolatedSaves, Saves, ModeError))
	{
		return ModeError;
	}

	if (GEditor == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotReady,
			TEXT("Editor is not ready"));
	}

	if (PIEState.IsInTransition())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIETransitionInProgress,
			TEXT("PIE is currently starting/stopping. Wait and retry."));
	}

	// Ground-truth check: if tracked state says active but PlayWorld is null,
	// the delegate-driven state is stale — reset to Stopped.
	if (PIEState.IsActive() && GEditor->PlayWorld == nullptr)
	{
		UE_LOG(LogCortexEditor, Warning,
			TEXT("PIE state tracker reported active (%s) but PlayWorld is null — resetting to Stopped"),
			*FCortexEditorPIEState::StateToString(PIEState.GetState()));
		PIEState.SetState(ECortexPIEState::Stopped);
	}

	if (PIEState.IsActive())
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("current_state"), FCortexEditorPIEState::StateToString(PIEState.GetState()));
		Data->SetBoolField(TEXT("is_active"), true);
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIEAlreadyActive,
			TEXT("PIE is already running. Call stop_pie or restart_pie."),
			Data);
	}

	if (!DeferredCallback)
	{
		return MissingCallbackError(TEXT("start_pie"));
	}

	if (Saves.bIsolated)
	{
		// A session queued by someone else would replace this one and end its redirect early.
		if (GEditor->IsPlaySessionInProgress())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::PIEAlreadyActive,
				TEXT("A play session is already queued or running. Call stop_pie, or wait for it."));
		}
		if (!CanIsolateSaves(ModeError))
		{
			return ModeError;
		}
	}

	// Refuse before anything is queued or any callback is registered: the engine would otherwise stop at its modal
	// compile-errors prompt inside PlayInEditor and never complete the deferred response.
	CompileBlueprintsBeforePlay();
	TArray<FPIEPreflightBlueprint> ErroredBlueprints;
	CollectPIEPreflightBlueprints(ErroredBlueprints);

	TArray<FPIEPreflightBlueprint> AcceptedBlueprints;
	for (int32 Index = ErroredBlueprints.Num() - 1; Index >= 0; --Index)
	{
		const UBlueprint* const Errored = ErroredBlueprints[Index].Blueprint.Get();
		if (IsBlueprintListed(AllowedErroredPaths, ErroredBlueprints[Index]) && !FBlueprintEditorUtils::IsLevelScriptBlueprint(Errored))
		{
			AcceptedBlueprints.Insert(ErroredBlueprints[Index], 0);
			ErroredBlueprints.RemoveAt(Index);
		}
	}
	if (ErroredBlueprints.Num() > 0)
	{
		return PreflightError(
			FString::Printf(
				TEXT("%d loaded Blueprint(s) have compile errors, and Play in Editor would stop at the engine's modal compile-errors prompt: %s. Compile or fix them (blueprint.compile) before start_pie, or accept the errors of Blueprints that do not matter for this session with %s (not possible for a level Blueprint)."),
				ErroredBlueprints.Num(), *JoinPreflightNames(ErroredBlueprints), AllowErroredBlueprintsParam),
			ErroredBlueprints);
	}

	// The last thing that can refuse, and before anything is changed for the session.
	if (Saves.bIsolated)
	{
		FString SaveError;
		if (!FCortexPlaytestSaves::Begin(Saves.Seed, bKeepIsolatedSaves && Saves.Seed.IsEmpty(), SaveError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError);
		}
	}
	else if (!GEditor->IsPlaySessionInProgress())
	{
		// A redirect left by a cancelled request must not reach this session.
		FCortexPlaytestSaves::End();
	}
	// The reply says which saves the session is on, whoever asked for them.
	if (FCortexPlaytestSaves::IsActive())
	{
		DeferredCallback = [Reply = MoveTemp(DeferredCallback)](FCortexCommandResult Result)
		{
			if (Result.bSuccess && Result.Data.IsValid())
			{
				// The tracker answers every waiting callback with the same data object: extend a copy.
				Result.Data = MakeShared<FJsonObject>(*Result.Data);
				FCortexPlaytestSaves::WriteReply(*Result.Data);
			}
			Reply(MoveTemp(Result));
		};
	}

	// What the engine does when the user answers its prompt with yes: no warning again until the next compile.
	TArray<FString> AcceptedPaths;
	for (const FPIEPreflightBlueprint& Accepted : AcceptedBlueprints)
	{
		if (UBlueprint* const AcceptedBlueprint = Accepted.Blueprint.Get())
		{
			AcceptedBlueprint->bDisplayCompilePIEWarning = false;
			AcceptedPaths.Add(Accepted.AssetPath);
		}
	}
	if (AcceptedPaths.Num() > 0)
	{
		UE_LOG(LogCortexEditor, Log, TEXT("start_pie accepted the compile errors of %s"), *FString::Join(AcceptedPaths, TEXT(", ")));
		DeferredCallback = [Reply = MoveTemp(DeferredCallback), AcceptedBlueprints, AcceptedPaths](FCortexCommandResult Result)
		{
			// The tracker also reports success, with the state "stopped", when the engine tears a session down while it starts.
			FString SessionState;
			const bool bStopped = Result.Data.IsValid() && Result.Data->TryGetStringField(TEXT("state"), SessionState)
				&& SessionState == TEXT("stopped");
			if (!Result.bSuccess || bStopped)
			{
				// No session started, so nothing stays accepted.
				for (const FPIEPreflightBlueprint& Accepted : AcceptedBlueprints)
				{
					if (UBlueprint* const AcceptedBlueprint = Accepted.Blueprint.Get())
					{
						AcceptedBlueprint->bDisplayCompilePIEWarning = true;
					}
				}
			}
			else if (Result.Data.IsValid())
			{
				TArray<TSharedPtr<FJsonValue>> Values;
				for (const FString& Path : AcceptedPaths)
				{
					Values.Add(MakeShared<FJsonValueString>(Path));
				}
				// The tracker answers every waiting callback with the same data object: extend a copy.
				Result.Data = MakeShared<FJsonObject>(*Result.Data);
				Result.Data->SetArrayField(TEXT("accepted_errored_blueprints"), Values);
			}
			Reply(MoveTemp(Result));
		};
	}

	// ID unused: PIE lifecycle completes all general callbacks via broadcast
	const uint32 CallbackId = PIEState.RegisterPendingCallback(MoveTemp(DeferredCallback));
	(void)CallbackId;

	// Every refusal is behind us. The persisted breakpoints are the user's, so they are only changed for a
	// session that really starts; an enabled one would stop the game thread and stall the deferred response.
	if (bDisableBlueprintBreakpoints)
	{
		const TArray<FString> Disabled = FCortexEditorBlueprintDebuggerOps::DisableAllBreakpoints();
		UE_LOG(LogCortexEditor, Log, TEXT("start_pie disabled %d Blueprint breakpoint(s)"), Disabled.Num());
	}

	FRequestPlaySessionParams RequestParams;
	if (LaunchMode == ECortexPIELaunchMode::SelectedViewport)
	{
		FLevelEditorModule& LevelEditorModule = FModuleManager::Get().GetModuleChecked<FLevelEditorModule>(TEXT("LevelEditor"));
		RequestParams.DestinationSlateViewport = LevelEditorModule.GetFirstActiveViewport();
	}
	else
	{
		// Floating PIE window: no destination viewport, so the engine creates its own window. The play mode
		// is set on a per-request copy of the play settings; the user's persisted last-executed mode stays.
		ULevelEditorPlaySettings* FloatingSettings = DuplicateObject<ULevelEditorPlaySettings>(
			GetDefault<ULevelEditorPlaySettings>(), GetTransientPackage());
		FloatingSettings->LastExecutedPlayModeType = PlayMode_InEditorFloating;
		RequestParams.EditorPlaySettings = FloatingSettings;
	}

	PIEState.HoldCPUThrottleBypass();
	PIEState.SetState(ECortexPIEState::Starting);
	GEditor->RequestPlaySession(RequestParams);

	FCortexCommandResult Deferred;
	Deferred.bIsDeferred = true;
	return Deferred;
}

FCortexCommandResult FCortexEditorPIEOps::StopPIE(
	FCortexEditorPIEState& PIEState,
	FDeferredResponseCallback DeferredCallback)
{
	if (GEditor == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotReady,
			TEXT("Editor is not ready"));
	}

	if (PIEState.IsInTransition())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIETransitionInProgress,
			TEXT("PIE is currently starting/stopping. Wait and retry."));
	}
	if (!PIEState.IsActive())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIENotActive,
			TEXT("PIE is not running. Call start_pie first."));
	}

	if (!DeferredCallback)
	{
		return MissingCallbackError(TEXT("stop_pie"));
	}
	// ID unused: PIE lifecycle completes all general callbacks via broadcast
	const uint32 CallbackId = PIEState.RegisterPendingCallback(MoveTemp(DeferredCallback));
	(void)CallbackId;

	PIEState.SetState(ECortexPIEState::Stopping);
	GEditor->RequestEndPlayMap();

	FCortexCommandResult Deferred;
	Deferred.bIsDeferred = true;
	return Deferred;
}

FCortexCommandResult FCortexEditorPIEOps::PausePIE(FCortexEditorPIEState& PIEState)
{
	if (GEditor == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotReady,
			TEXT("Editor is not ready"));
	}

	if (!PIEState.IsActive())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIENotActive,
			TEXT("PIE is not running. Call start_pie first."));
	}
	if (PIEState.GetState() == ECortexPIEState::Paused)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIEAlreadyPaused,
			TEXT("PIE is already paused."));
	}

	GEditor->SetPIEWorldsPaused(true);
	PIEState.SetState(ECortexPIEState::Paused);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("state"), TEXT("paused"));
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexEditorPIEOps::ResumePIE(FCortexEditorPIEState& PIEState)
{
	if (GEditor == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotReady,
			TEXT("Editor is not ready"));
	}

	if (PIEState.GetState() != ECortexPIEState::Paused)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIENotPaused,
			TEXT("PIE is not paused."));
	}

	GEditor->SetPIEWorldsPaused(false);
	PIEState.SetState(ECortexPIEState::Playing);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("state"), TEXT("playing"));
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexEditorPIEOps::RestartPIE(
	FCortexEditorPIEState& PIEState,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	ECortexPIELaunchMode LaunchMode = ECortexPIELaunchMode::SelectedViewport;
	FCortexCommandResult ModeError;
	if (!TryReadLaunchMode(Params, LaunchMode, ModeError))
	{
		return ModeError;
	}

	// Validate the option up front so a bad value is refused before PIE is stopped; StartPIE applies it.
	bool bDisableBlueprintBreakpoints = false;
	if (!FCortexEditorBlueprintDebuggerOps::TryReadBoolParam(
			Params, TEXT("disable_blueprint_breakpoints"), false, bDisableBlueprintBreakpoints, ModeError))
	{
		return ModeError;
	}

	TSet<FString> AllowedErroredPaths;
	if (!TryReadAllowedErroredBlueprints(Params, AllowedErroredPaths, ModeError))
	{
		return ModeError;
	}

	// Read before PIE stops: stopping ends the redirect.
	const bool bKeepIsolatedSaves = FCortexPlaytestSaves::IsActive();
	FPlaytestSaveRequest Saves;
	if (!TryReadSaveRequest(Params, bKeepIsolatedSaves, Saves, ModeError)
		|| (Saves.bIsolated && !CanIsolateSaves(ModeError)))
	{
		return ModeError;
	}

	if (GEditor == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotReady,
			TEXT("Editor is not ready"));
	}

	if (PIEState.IsInTransition())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIETransitionInProgress,
			TEXT("PIE is currently starting/stopping. Wait and retry."));
	}
	if (!PIEState.IsActive())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIENotActive,
			TEXT("PIE is not running. Call start_pie first."));
	}
	if (!DeferredCallback)
	{
		return MissingCallbackError(TEXT("restart_pie"));
	}

	PIEState.SetState(ECortexPIEState::Stopping);
	GEditor->RequestEndPlayMap();

	const double RestartStartTime = FPlatformTime::Seconds();
	// Raw pointer: safe because PIEState is owned by FCortexEditorModule which outlives all tickers.
	// The 10s timeout provides an additional safety bound.
	FCortexEditorPIEState* PIEStatePtr = &PIEState;
	FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateLambda([PIEStatePtr, Params, Callback = MoveTemp(DeferredCallback), RestartStartTime, bKeepIsolatedSaves](float DeltaTime) mutable
		{
			(void)DeltaTime;

			if (PIEStatePtr->GetState() == ECortexPIEState::Stopped)
			{
				// StartPIE can refuse synchronously (compile errors, editor not ready, a PIE transition). The callback is
				// moved into that call, so keep a copy to answer the refusal; otherwise it is dropped and the client waits
				// for a response that never arrives (issue 341).
				FDeferredResponseCallback RefusalCallback = Callback;
				const FCortexCommandResult StartResult = FCortexEditorPIEOps::StartPIE(
					*PIEStatePtr, Params, MoveTemp(Callback), bKeepIsolatedSaves);
				if (!StartResult.bIsDeferred && RefusalCallback)
				{
					RefusalCallback(StartResult);
				}
				return false;
			}

			if ((FPlatformTime::Seconds() - RestartStartTime) > 10.0)
			{
				if (Callback)
				{
					FCortexCommandResult TimeoutResult = FCortexCommandRouter::Error(
						CortexErrorCodes::PIETerminated,
						TEXT("restart_pie timed out waiting for stop phase"));
					Callback(TimeoutResult);
				}
				return false;
			}

			return true;
		}),
		0.1f);

	FCortexCommandResult Deferred;
	Deferred.bIsDeferred = true;
	return Deferred;
}
