#include "Operations/CortexLevelStreamingOps.h"

#include "EngineUtils.h"
#include "CortexLevelUtils.h"
#include "CortexTypes.h"
#include "DataLayer/DataLayerEditorSubsystem.h"
#include "Dom/JsonValue.h"
#include "Engine/LevelStreaming.h"
#include "FileHelpers.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/WorldSettings.h"
#include "Misc/PackageName.h"
#include "Operations/CortexDirtyPackageOps.h"
#include "UObject/Package.h"
#include "WorldPartition/DataLayer/DataLayerInstance.h"

namespace
{
    FString WorldTypeToString(EWorldType::Type Type)
    {
        switch (Type)
        {
        case EWorldType::Game: return TEXT("Game");
        case EWorldType::Editor: return TEXT("Editor");
        case EWorldType::PIE: return TEXT("PIE");
        case EWorldType::EditorPreview: return TEXT("EditorPreview");
        case EWorldType::GamePreview: return TEXT("GamePreview");
        case EWorldType::GameRPC: return TEXT("GameRPC");
        case EWorldType::Inactive: return TEXT("Inactive");
        default: return TEXT("None");
        }
    }

    ULevelStreaming* FindStreamingLevel(UWorld* World, const FString& NameOrPath)
    {
        if (!World)
        {
            return nullptr;
        }

        for (ULevelStreaming* Streaming : World->GetStreamingLevels())
        {
            if (!Streaming)
            {
                continue;
            }

            const FString PackageName = Streaming->GetWorldAssetPackageName();
            const FString ShortName = FPackageName::GetShortName(PackageName);
            if (PackageName == NameOrPath || ShortName == NameOrPath)
            {
                return Streaming;
            }
        }

        return nullptr;
    }
}

FCortexCommandResult FCortexLevelStreamingOps::GetInfo(const TSharedPtr<FJsonObject>& Params)
{
    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::ResolveWorld(Params, Error);
    if (!World)
    {
        return Error;
    }

    int32 ActorCount = 0;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        if (IsValid(*It))
        {
            ++ActorCount;
        }
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("level_name"), World->GetMapName());
    Data->SetStringField(TEXT("level_path"), World->GetOutermost() ? World->GetOutermost()->GetName() : TEXT(""));
    Data->SetStringField(TEXT("world_type"), WorldTypeToString(World->WorldType));
    Data->SetNumberField(TEXT("actor_count"), ActorCount);
    Data->SetBoolField(TEXT("is_world_partition"), World->IsPartitionedWorld());
    Data->SetNumberField(TEXT("sublevels"), World->GetStreamingLevels().Num());

    TSharedPtr<FJsonObject> WorldSettings = MakeShared<FJsonObject>();
    if (AWorldSettings* Settings = World->GetWorldSettings())
    {
        WorldSettings->SetStringField(TEXT("game_mode"), Settings->DefaultGameMode ? Settings->DefaultGameMode->GetPathName() : TEXT(""));
        WorldSettings->SetNumberField(TEXT("kill_z"), Settings->KillZ);
    }
    Data->SetObjectField(TEXT("world_settings"), WorldSettings);

    FCortexCommandResult Result = FCortexCommandRouter::Success(Data);
    if (World->WorldType == EWorldType::Editor && GEditor && GEditor->IsPlaySessionInProgress())
    {
        Result.Warnings.Add(TEXT("PIE is active; this reports the editor world. Pass world 'pie' to read the play world."));
    }

    return Result;
}

FCortexCommandResult FCortexLevelStreamingOps::ListSublevels(const TSharedPtr<FJsonObject>& Params)
{
    (void)Params;

    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::GetEditorWorld(Error);
    if (!World)
    {
        return Error;
    }

    TArray<TSharedPtr<FJsonValue>> Levels;
    for (ULevelStreaming* Streaming : World->GetStreamingLevels())
    {
        if (!Streaming)
        {
            continue;
        }

        TSharedPtr<FJsonObject> LevelJson = MakeShared<FJsonObject>();
        LevelJson->SetStringField(TEXT("name"), FPackageName::GetShortName(Streaming->GetWorldAssetPackageName()));
        LevelJson->SetStringField(TEXT("path"), Streaming->GetWorldAssetPackageName());
        LevelJson->SetBoolField(TEXT("is_loaded"), Streaming->IsLevelLoaded());
        LevelJson->SetBoolField(TEXT("is_visible"), Streaming->GetShouldBeVisibleFlag());
        LevelJson->SetStringField(TEXT("streaming_method"), Streaming->GetClass()->GetName());
        Levels.Add(MakeShared<FJsonValueObject>(LevelJson));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetArrayField(TEXT("sublevels"), Levels);
    Data->SetNumberField(TEXT("count"), Levels.Num());
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexLevelStreamingOps::LoadSublevel(const TSharedPtr<FJsonObject>& Params)
{
    if (!Params.IsValid())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params"));
    }

    FString LevelName;
    if (!Params->TryGetStringField(TEXT("sublevel"), LevelName) || LevelName.IsEmpty())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required parameter: sublevel"));
    }

    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::GetEditorWorld(Error);
    if (!World)
    {
        return Error;
    }

    ULevelStreaming* Streaming = FindStreamingLevel(World, LevelName);
    if (!Streaming)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::SublevelNotFound, FString::Printf(TEXT("Sublevel not found: %s"), *LevelName));
    }

    Streaming->SetShouldBeLoaded(true);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("sublevel"), FPackageName::GetShortName(Streaming->GetWorldAssetPackageName()));
    Data->SetBoolField(TEXT("loaded"), true);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexLevelStreamingOps::UnloadSublevel(const TSharedPtr<FJsonObject>& Params)
{
    if (!Params.IsValid())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params"));
    }

    FString LevelName;
    if (!Params->TryGetStringField(TEXT("sublevel"), LevelName) || LevelName.IsEmpty())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required parameter: sublevel"));
    }

    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::GetEditorWorld(Error);
    if (!World)
    {
        return Error;
    }

    ULevelStreaming* Streaming = FindStreamingLevel(World, LevelName);
    if (!Streaming)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::SublevelNotFound, FString::Printf(TEXT("Sublevel not found: %s"), *LevelName));
    }

    Streaming->SetShouldBeLoaded(false);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("sublevel"), FPackageName::GetShortName(Streaming->GetWorldAssetPackageName()));
    Data->SetBoolField(TEXT("loaded"), false);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexLevelStreamingOps::SetSublevelVisibility(const TSharedPtr<FJsonObject>& Params)
{
    if (!Params.IsValid())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params"));
    }

    FString LevelName;
    bool bVisible = true;
    if (!Params->TryGetStringField(TEXT("sublevel"), LevelName) || LevelName.IsEmpty())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required parameter: sublevel"));
    }
    if (!Params->TryGetBoolField(TEXT("visible"), bVisible))
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required parameter: visible"));
    }

    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::GetEditorWorld(Error);
    if (!World)
    {
        return Error;
    }

    ULevelStreaming* Streaming = FindStreamingLevel(World, LevelName);
    if (!Streaming)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::SublevelNotFound, FString::Printf(TEXT("Sublevel not found: %s"), *LevelName));
    }

    Streaming->SetShouldBeVisible(bVisible);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("sublevel"), FPackageName::GetShortName(Streaming->GetWorldAssetPackageName()));
    Data->SetBoolField(TEXT("visible"), bVisible);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexLevelStreamingOps::ListDataLayers(const TSharedPtr<FJsonObject>& Params)
{
    (void)Params;

    if (!GEditor)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady, TEXT("GEditor unavailable"));
    }

    UDataLayerEditorSubsystem* DataLayerSubsystem = GEditor->GetEditorSubsystem<UDataLayerEditorSubsystem>();
    if (!DataLayerSubsystem)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady, TEXT("DataLayerEditorSubsystem unavailable"));
    }

    TArray<UDataLayerInstance*> Layers = DataLayerSubsystem->GetAllDataLayers();
    TArray<TSharedPtr<FJsonValue>> LayerValues;

    for (UDataLayerInstance* Layer : Layers)
    {
        if (!IsValid(Layer))
        {
            continue;
        }

        TSharedPtr<FJsonObject> LayerJson = MakeShared<FJsonObject>();
        LayerJson->SetStringField(TEXT("name"), Layer->GetDataLayerShortName());
        LayerJson->SetStringField(TEXT("full_name"), Layer->GetDataLayerFullName());
        LayerJson->SetBoolField(TEXT("loaded"), Layer->IsEffectiveLoadedInEditor());
        LayerJson->SetBoolField(TEXT("visible"), Layer->IsVisible());
        LayerValues.Add(MakeShared<FJsonValueObject>(LayerJson));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetArrayField(TEXT("data_layers"), LayerValues);
    Data->SetNumberField(TEXT("count"), LayerValues.Num());
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexLevelStreamingOps::SetDataLayer(const TSharedPtr<FJsonObject>& Params)
{
    if (!Params.IsValid())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params"));
    }

    const TArray<TSharedPtr<FJsonValue>>* ActorValues = nullptr;
    FString DataLayerName;
    if (!Params->TryGetArrayField(TEXT("actors"), ActorValues) || !ActorValues)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required parameter: actors"));
    }
    if (!Params->TryGetStringField(TEXT("data_layer"), DataLayerName) || DataLayerName.IsEmpty())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required parameter: data_layer"));
    }

    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::GetEditorWorld(Error);
    if (!World)
    {
        return Error;
    }

    if (!GEditor)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady, TEXT("GEditor unavailable"));
    }

    UDataLayerEditorSubsystem* DataLayerSubsystem = GEditor->GetEditorSubsystem<UDataLayerEditorSubsystem>();
    if (!DataLayerSubsystem)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady, TEXT("DataLayerEditorSubsystem unavailable"));
    }

    UDataLayerInstance* Layer = DataLayerSubsystem->GetDataLayerInstance(FName(*DataLayerName));
    if (!Layer)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::DataLayerNotFound, FString::Printf(TEXT("Data layer not found: %s"), *DataLayerName));
    }

    TArray<TSharedPtr<FJsonValue>> AssignedActors;
    for (const TSharedPtr<FJsonValue>& Value : *ActorValues)
    {
        const FString ActorId = Value->AsString();
        FCortexCommandResult FindError;
        AActor* Actor = FCortexLevelUtils::FindActorByLabelOrPath(World, ActorId, FindError);
        if (!Actor)
        {
            continue;
        }

        if (DataLayerSubsystem->AddActorToDataLayer(Actor, Layer))
        {
            AssignedActors.Add(MakeShared<FJsonValueString>(Actor->GetName()));
        }
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetArrayField(TEXT("actors"), AssignedActors);
    Data->SetStringField(TEXT("data_layer"), Layer->GetDataLayerShortName());
    Data->SetNumberField(TEXT("count"), AssignedActors.Num());
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexLevelStreamingOps::SaveLevel(const TSharedPtr<FJsonObject>& Params)
{
    (void)Params;

    FCortexCommandResult Error;
    UWorld* World = FCortexLevelUtils::GetEditorWorld(Error);
    if (!World)
    {
        return Error;
    }

    ULevel* PersistentLevel = World->PersistentLevel;
    if (!PersistentLevel)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Persistent level unavailable"));
    }

    // SaveLevel falls back to a modal Save As dialog for an Untitled map.
    UPackage* Package = PersistentLevel->GetOutermost();
    if (!FPackageName::DoesPackageExist(Package->GetName()) || FEditorFileUtils::GetFilename(World).IsEmpty())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::LevelNotSaved,
            TEXT("Level has no existing map file. Save it in the editor first to preserve current edits, "
                 "or use level.create_level with an explicit path to create a new saved map."));
    }

    // SavePackages uses the engine's non-dialog save path, including map data
    // and external actor packages. Keep error reporting unattended as well.
    TGuardValue<bool> SuppressDialogs(GIsRunningUnattendedScript, true);
    const bool bSaved = UEditorLoadingAndSavingUtils::SavePackages({Package}, /*bOnlyDirty*/false);
    if (!bSaved)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, TEXT("Failed to save current level"));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("level"), World->GetMapName());
    Data->SetBoolField(TEXT("saved"), true);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexLevelStreamingOps::SaveAll(const TSharedPtr<FJsonObject>& Params)
{
    (void)Params;

    // SaveDirtyPackages deliberately skips never-saved empty external packages; without
    // this cleanup they would stay dirty while save_all reports success.
    FCortexLevelUtils::ClearEmptyNewExternalPackageDirtyFlags();

    // A save error must not open a modal dialog.
    TGuardValue<bool> SuppressDialogs(GIsRunningUnattendedScript, true);
    const bool bSaved = FEditorFileUtils::SaveDirtyPackages(
        /*bPromptUserToSave*/false,
        /*bSaveMapPackages*/true,
        /*bSaveContentPackages*/true,
        /*bFastSave*/true
    );

    // The fast save skips read-only and never-saved packages and still returns true, so the
    // dirty packages that are left decide the result.
    const TArray<FCortexDirtyPackageEntry> Dirty = FCortexDirtyPackageOps::CollectDirtyPackages();
    if (!bSaved || Dirty.Num() > 0)
    {
        constexpr int32 MaxNamed = 10;
        TArray<FString> Names;
        for (int32 Index = 0; Index < FMath::Min(Dirty.Num(), MaxNamed); ++Index)
        {
            Names.Add(Dirty[Index].PackageName);
        }
        FString Message = FString::Printf(TEXT("save_all failed; %d package(s) still dirty"), Dirty.Num());
        if (Names.Num() > 0)
        {
            Message += TEXT(": ") + FString::Join(Names, TEXT(", "));
        }
        if (Dirty.Num() > Names.Num())
        {
            Message += FString::Printf(TEXT(" and %d more"), Dirty.Num() - Names.Num());
        }

        TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
        Details->SetArrayField(TEXT("dirty_packages"), FCortexDirtyPackageOps::BuildEntriesJson(Dirty));
        return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, Message, Details);
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("saved"), true);
    return FCortexCommandRouter::Success(Data);
}
