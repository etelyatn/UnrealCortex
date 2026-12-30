#include "Misc/AutomationTest.h"
#include "ActorFolder.h"
#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "CortexLevelCommandHandler.h"
#include "CortexTestRetire.h"
#include "CortexTypes.h"
#include "Operations/CortexDirtyPackageOps.h"
#include "Curves/CurveFloat.h"
#include "Editor.h"
#include "EditorActorFolders.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "Folder.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Modules/ModuleManager.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Subsystems/EditorActorSubsystem.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UObjectIterator.h"

namespace
{
    bool TryGetCurrentLevelFilename(FCortexCommandRouter& Router, FString& OutFilename)
    {
        const FCortexCommandResult InfoResult = Router.Execute(TEXT("level.get_info"), MakeShared<FJsonObject>());
        if (!InfoResult.bSuccess || !InfoResult.Data.IsValid())
        {
            return false;
        }

        FString LevelPath;
        if (!InfoResult.Data->TryGetStringField(TEXT("level_path"), LevelPath) || LevelPath.IsEmpty())
        {
            return false;
        }

        OutFilename = FPackageName::LongPackageNameToFilename(LevelPath, FPackageName::GetMapPackageExtension());
        return !OutFilename.IsEmpty();
    }

    bool CanOpenForExclusiveWrite(const FString& Filename)
    {
        IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
        TUniquePtr<IFileHandle> Handle(PlatformFile.OpenWrite(*Filename, true, false));
        return Handle.IsValid();
    }

    // level.save_all saves every dirty package in the editor and fails while any stays dirty.
    // What earlier tests left dirty is not these tests' to save (it would rewrite project content)
    // or to fail on, so it is set aside until the test ends.
    struct FCortexLevelDirtyPackagesSetAside
    {
        TArray<TWeakObjectPtr<UPackage>> Packages;

        FCortexLevelDirtyPackagesSetAside()
        {
            for (const FCortexDirtyPackageEntry& Entry : FCortexDirtyPackageOps::CollectDirtyPackages())
            {
                if (UPackage* Package = FindPackage(nullptr, *Entry.PackageName))
                {
                    Package->SetDirtyFlag(false);
                    Packages.Add(Package);
                }
            }
        }

        ~FCortexLevelDirtyPackagesSetAside()
        {
            for (const TWeakObjectPtr<UPackage>& Package : Packages)
            {
                if (Package.IsValid())
                {
                    Package->SetDirtyFlag(true);
                }
            }
        }
    };

    FCortexCommandRouter CreateLevelRouterStreaming()
    {
        FCortexCommandRouter Router;
        Router.RegisterDomain(TEXT("level"), TEXT("Cortex Level"), TEXT("1.0.1"),
            MakeShared<FCortexLevelCommandHandler>());
        return Router;
    }

    /** A throwaway OFPA/actor-folder editor world; destroys and deletes everything it created. */
    struct FCortexExternalActorTestWorld
    {
        FString Suffix;
        FString MapPackageName;
        FString MapFilename;
        FString ExternalActorsDir;
        UPackage* MapPackage = nullptr;
        UWorld* World = nullptr;
        UWorld* OriginalWorld = nullptr;

        FCortexExternalActorTestWorld()
        {
            Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
            MapPackageName = FString::Printf(TEXT("/Game/Temp/CortexLevel431_%s/Map"), *Suffix);
            MapFilename = FPackageName::LongPackageNameToFilename(MapPackageName, FPackageName::GetMapPackageExtension());
            ExternalActorsDir = FPackageName::LongPackageNameToFilename(ULevel::GetExternalActorsPath(MapPackageName));
        }

        bool Initialize(bool bSaveMap = false)
        {
            if (!GEditor)
            {
                return false;
            }
            MapPackage = CreatePackage(*MapPackageName);
            if (!MapPackage)
            {
                return false;
            }
            World = UWorld::CreateWorld(EWorldType::Editor, false, TEXT("Map"), MapPackage);
            if (!World)
            {
                MapPackage->MarkAsGarbage();
                MapPackage = nullptr;
                return false;
            }
            World->SetFlags(RF_Public | RF_Standalone);
            World->PersistentLevel->SetUseExternalActors(true);
            World->PersistentLevel->SetUseActorFolders(true, false);
            OriginalWorld = GEditor->GetEditorWorldContext().World();
            GEditor->GetEditorWorldContext().SetCurrentWorld(World);

            if (bSaveMap)
            {
                IFileManager::Get().MakeDirectory(*FPaths::GetPath(MapFilename), true);
                FSavePackageArgs MapArgs;
                MapArgs.TopLevelFlags = RF_Standalone;
                MapArgs.SaveFlags = SAVE_NoError;
                return UPackage::SavePackage(MapPackage, World, *MapFilename, MapArgs);
            }
            World->GetOutermost()->SetDirtyFlag(false);
            return true;
        }

        ~FCortexExternalActorTestWorld()
        {
            if (!GEditor)
            {
                return;
            }
            if (World)
            {
                if (OriginalWorld)
                {
                    GEditor->GetEditorWorldContext().SetCurrentWorld(OriginalWorld);
                }
                World->DestroyWorld(false);
                World->MarkAsGarbage();
            }
            for (TObjectIterator<UPackage> It; It; ++It)
            {
                if (It->GetName().Contains(Suffix))
                {
                    It->SetDirtyFlag(false);
                    It->MarkAsGarbage();
                }
            }
            IFileManager::Get().Delete(*MapFilename, false, true);
            IFileManager::Get().DeleteDirectory(*ExternalActorsDir, false, true);
            IFileManager::Get().DeleteDirectory(*FPaths::GetPath(ExternalActorsDir), false, true);
            IFileManager::Get().DeleteDirectory(*FPaths::GetPath(MapFilename), false, true);
        }
    };

    struct FCortexSpawnedLevelActor
    {
        FString Name;
        FString PackageName;
        AActor* Actor = nullptr;
        UPackage* Package = nullptr;
    };

    FCortexSpawnedLevelActor SpawnPointLightForStreaming(
        FCortexCommandRouter& Router, UWorld* World, const FString& Folder, bool& bOutSuccess)
    {
        FCortexSpawnedLevelActor Spawned;
        TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
        Params->SetStringField(TEXT("class_name"), TEXT("PointLight"));
        TArray<TSharedPtr<FJsonValue>> Location;
        Location.Add(MakeShared<FJsonValueNumber>(0.0));
        Location.Add(MakeShared<FJsonValueNumber>(0.0));
        Location.Add(MakeShared<FJsonValueNumber>(0.0));
        Params->SetArrayField(TEXT("location"), Location);
        if (!Folder.IsEmpty())
        {
            Params->SetStringField(TEXT("folder"), Folder);
        }

        const FCortexCommandResult SpawnResult = Router.Execute(TEXT("level.spawn_actor"), Params);
        bOutSuccess = SpawnResult.bSuccess && SpawnResult.Data.IsValid();
        if (!bOutSuccess)
        {
            return Spawned;
        }
        Spawned.Name = SpawnResult.Data->GetStringField(TEXT("name"));
        for (TActorIterator<AActor> It(World); It; ++It)
        {
            if (It->GetName() == Spawned.Name)
            {
                Spawned.Actor = *It;
                break;
            }
        }
        if (Spawned.Actor)
        {
            Spawned.Package = Spawned.Actor->GetExternalPackage();
            Spawned.PackageName = Spawned.Package ? Spawned.Package->GetName() : FString();
        }
        return Spawned;
    }

    bool IsDirtyPackageContaining(const FString& Needle, bool& bOutQueryOk)
    {
        bOutQueryOk = false;
        FCortexCoreModule& CoreModule = FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"));
        const FCortexCommandResult Result = CoreModule.GetCommandRouter().Execute(TEXT("core.list_dirty_packages"), MakeShared<FJsonObject>());
        if (!Result.bSuccess || !Result.Data.IsValid())
        {
            return false;
        }
        const TArray<TSharedPtr<FJsonValue>>* Packages = nullptr;
        if (!Result.Data->TryGetArrayField(TEXT("packages"), Packages) || Packages == nullptr)
        {
            return false;
        }
        bOutQueryOk = true;
        for (const TSharedPtr<FJsonValue>& Value : *Packages)
        {
            const TSharedPtr<FJsonObject>* Entry = nullptr;
            FString Name;
            if (Value.IsValid() && Value->TryGetObject(Entry) && Entry != nullptr
                && (*Entry)->TryGetStringField(TEXT("package"), Name) && Name.Contains(Needle))
            {
                return true;
            }
        }
        return false;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelGetInfoTest,
    "Cortex.Level.Streaming.GetInfo",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelGetInfoTest::RunTest(const FString& Parameters)
{
    FCortexCommandRouter Router = CreateLevelRouterStreaming();
    FCortexCommandResult Result = Router.Execute(TEXT("level.get_info"), MakeShared<FJsonObject>());
    TestTrue(TEXT("get_info should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        TestTrue(TEXT("level_name should exist"), Result.Data->HasField(TEXT("level_name")));
        TestTrue(TEXT("level_path should exist"), Result.Data->HasField(TEXT("level_path")));
        TestTrue(TEXT("world_type should exist"), Result.Data->HasField(TEXT("world_type")));
        TestTrue(TEXT("actor_count should exist"), Result.Data->HasField(TEXT("actor_count")));
        TestTrue(TEXT("is_world_partition should exist"), Result.Data->HasField(TEXT("is_world_partition")));
    }

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelListSublevelsTest,
    "Cortex.Level.Streaming.ListSublevels",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelListSublevelsTest::RunTest(const FString& Parameters)
{
    FCortexCommandRouter Router = CreateLevelRouterStreaming();
    FCortexCommandResult Result = Router.Execute(TEXT("level.list_sublevels"), MakeShared<FJsonObject>());
    TestTrue(TEXT("list_sublevels should succeed"), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        TestTrue(TEXT("sublevels array should exist"), Result.Data->HasField(TEXT("sublevels")));
        TestTrue(TEXT("count should exist"), Result.Data->HasField(TEXT("count")));
    }

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelSaveLevelTest,
    "Cortex.Level.Streaming.SaveLevel",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelSaveLevelTest::RunTest(const FString& Parameters)
{
    if (!TestNotNull(TEXT("Editor is available"), GEditor))
    {
        return false;
    }

    const FString PackagePath = TEXT("/Game/Temp/CortexLevelSave_") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT("/Map");
    const FString Filename = FPackageName::LongPackageNameToFilename(PackagePath, FPackageName::GetMapPackageExtension());
    UPackage* Package = CreatePackage(*PackagePath);
    UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Editor, false, TEXT("Map"), Package);
    if (!TestNotNull(TEXT("Saved-map fixture created"), TestWorld))
    {
        Package->MarkAsGarbage();
        return false;
    }

    UWorld* OriginalWorld = GEditor->GetEditorWorldContext().World();
    ON_SCOPE_EXIT
    {
        GEditor->GetEditorWorldContext().SetCurrentWorld(OriginalWorld);
        Package->SetDirtyFlag(false);
        TestWorld->DestroyWorld(false);
        TestWorld->MarkAsGarbage();
        Package->MarkAsGarbage();
        IFileManager::Get().Delete(*Filename, false, true);
        IFileManager::Get().DeleteDirectory(*FPaths::GetPath(Filename), false, false);
    };

    TestWorld->SetFlags(RF_Public | RF_Standalone);
    if (!TestFalse(TEXT("Fixture package contains a saveable map asset"), UPackage::IsEmptyPackage(Package)))
    {
        return false;
    }
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
    FSavePackageArgs SaveArgs;
    SaveArgs.TopLevelFlags = RF_Standalone;
    if (!TestTrue(TEXT("Fixture has an existing map file"), UPackage::SavePackage(Package, TestWorld, *Filename, SaveArgs)))
    {
        return false;
    }

    GEditor->GetEditorWorldContext().SetCurrentWorld(TestWorld);
    Package->SetDirtyFlag(true);
    FCortexCommandRouter Router = CreateLevelRouterStreaming();
    FCortexCommandResult Result = Router.Execute(TEXT("level.save_level"), MakeShared<FJsonObject>());
    TestTrue(TEXT("save_level should succeed"), Result.bSuccess);
    TestFalse(TEXT("Saved package is no longer dirty"), Package->IsDirty());
    TestTrue(TEXT("Map file remains nonempty"), IFileManager::Get().FileSize(*Filename) > 0);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        bool bSaved = false;
        Result.Data->TryGetBoolField(TEXT("saved"), bSaved);
        TestTrue(TEXT("saved should be true"), bSaved);
    }

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelSaveAllTest,
    "Cortex.Level.Streaming.SaveAll",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelSaveAllTest::RunTest(const FString& Parameters)
{
    const FCortexLevelDirtyPackagesSetAside SetAside;

    FCortexCommandRouter Router = CreateLevelRouterStreaming();

    FString LevelFilename;
    if (TryGetCurrentLevelFilename(Router, LevelFilename) && !CanOpenForExclusiveWrite(LevelFilename))
    {
        AddInfo(FString::Printf(TEXT("Skipping save_all: map file is locked by another process (%s)"), *LevelFilename));
        return true;
    }

    FCortexCommandResult Result = Router.Execute(TEXT("level.save_all"), MakeShared<FJsonObject>());
    TestTrue(FString::Printf(TEXT("save_all should succeed: %s"), *Result.ErrorMessage), Result.bSuccess);

    if (Result.bSuccess && Result.Data.IsValid())
    {
        TestTrue(TEXT("saved field should exist"), Result.Data->HasField(TEXT("saved")));
    }

    return true;
}

// Issue 546: the engine's fast save skips read-only and never-saved packages and still
// reports success, so save_all must judge the result by what is left dirty.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelSaveAllLeftDirtyTest,
    "Cortex.Level.Streaming.SaveAllLeftDirty",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelSaveAllLeftDirtyTest::RunTest(const FString& Parameters)
{
    const FCortexLevelDirtyPackagesSetAside SetAside;

    const FString Root = TEXT("/Game/Temp/CortexLevel546_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString ReadOnlyName = Root + TEXT("/ReadOnly");
    const FString NeverSavedName = Root + TEXT("/NeverSaved");
    const FString Filename = FPackageName::LongPackageNameToFilename(ReadOnlyName, FPackageName::GetAssetPackageExtension());

    UPackage* ReadOnlyPackage = CreatePackage(*ReadOnlyName);
    UPackage* NeverSavedPackage = CreatePackage(*NeverSavedName);
    UCurveFloat* ReadOnlyAsset = NewObject<UCurveFloat>(ReadOnlyPackage, TEXT("ReadOnly"), RF_Public | RF_Standalone);
    UCurveFloat* NeverSavedAsset = NewObject<UCurveFloat>(NeverSavedPackage, TEXT("NeverSaved"), RF_Public | RF_Standalone);

    ON_SCOPE_EXIT
    {
        CortexTest::Retire(ReadOnlyAsset);
        CortexTest::Retire(NeverSavedAsset);
        FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*Filename, false);
        IFileManager::Get().Delete(*Filename, false, true);
        IFileManager::Get().DeleteDirectory(*FPaths::GetPath(Filename), false, false);
    };

    FSavePackageArgs SaveArgs;
    SaveArgs.TopLevelFlags = RF_Standalone;
    if (!TestTrue(TEXT("Fixture saved"), UPackage::SavePackage(ReadOnlyPackage, ReadOnlyAsset, *Filename, SaveArgs))
        || !TestTrue(TEXT("Fixture made read-only"), FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*Filename, true)))
    {
        return false;
    }
    ReadOnlyPackage->SetDirtyFlag(true);
    NeverSavedPackage->SetDirtyFlag(true);

    FCortexCommandRouter Router = CreateLevelRouterStreaming();
    const FCortexCommandResult Result = Router.Execute(TEXT("level.save_all"), MakeShared<FJsonObject>());

    TestFalse(TEXT("save_all fails while packages stay dirty"), Result.bSuccess);
    TestEqual(TEXT("save_all error code"), Result.ErrorCode, CortexErrorCodes::SaveFailed);
    TestTrue(TEXT("Message names the read-only package"), Result.ErrorMessage.Contains(ReadOnlyName));

    TMap<FString, FString> Listed;
    const TArray<TSharedPtr<FJsonValue>>* Packages = nullptr;
    if (TestTrue(TEXT("details.dirty_packages present"), Result.ErrorDetails.IsValid()
            && Result.ErrorDetails->TryGetArrayField(TEXT("dirty_packages"), Packages)))
    {
        for (const TSharedPtr<FJsonValue>& Value : *Packages)
        {
            const TSharedPtr<FJsonObject> Entry = Value->AsObject();
            Listed.Add(Entry->GetStringField(TEXT("package")), Entry->GetStringField(TEXT("file")));
        }
    }
    TestFalse(TEXT("Read-only package is listed with its file"), Listed.FindRef(ReadOnlyName).IsEmpty());
    TestTrue(TEXT("Never-saved package is listed"), Listed.Contains(NeverSavedName));
    TestTrue(TEXT("Read-only package stays dirty"), ReadOnlyPackage->IsDirty());
    TestTrue(TEXT("Never-saved package stays dirty"), NeverSavedPackage->IsDirty());

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelSaveNeverSavedTest,
    "Cortex.Level.Streaming.SaveNeverSavedLevel",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelSaveNeverSavedTest::RunTest(const FString& Parameters)
{
    if (!TestNotNull(TEXT("Editor is available"), GEditor))
    {
        return false;
    }

    UWorld* OriginalWorld = GEditor->GetEditorWorldContext().World();
    UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Editor, false);
    if (!TestNotNull(TEXT("Unsaved world created"), TestWorld))
    {
        return false;
    }

    GEditor->GetEditorWorldContext().SetCurrentWorld(TestWorld);
    TestWorld->GetOutermost()->SetDirtyFlag(true);
    TestTrue(TEXT("Fixture has no saved filename"), FEditorFileUtils::GetFilename(TestWorld).IsEmpty());

    // Keep a regression from blocking automation on the engine's Save As modal.
    // The unfixed implementation returns INVALID_OPERATION in this mode.
    TGuardValue<bool> UnattendedGuard(GIsRunningUnattendedScript, true);
    FCortexCommandRouter Router = CreateLevelRouterStreaming();
    const FCortexCommandResult Result = Router.Execute(TEXT("level.save_level"), MakeShared<FJsonObject>());
    TestFalse(TEXT("Unsaved level is rejected"), Result.bSuccess);
    TestEqual(TEXT("Actionable error identifies a never-saved level"), Result.ErrorCode, TEXT("LEVEL_NOT_SAVED"));
    TestTrue(TEXT("Error explains how to save first"), Result.ErrorMessage.Contains(TEXT("create_level")));
    TestTrue(TEXT("Unsaved edits remain dirty"), TestWorld->GetOutermost()->IsDirty());
    TestTrue(TEXT("Follow-up command still runs"), Router.Execute(TEXT("level.get_info"), MakeShared<FJsonObject>()).bSuccess);

    GEditor->GetEditorWorldContext().SetCurrentWorld(OriginalWorld);
    TestWorld->GetOutermost()->SetDirtyFlag(false);
    TestWorld->DestroyWorld(false);
    TestWorld->MarkAsGarbage();
    return true;
}

// Issue 431: deleting a transient actor in an OFPA level leaves its never-saved external
// package dirty; save_all must not report success while the empty package stays dirty.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelDeletedExternalActorSaveAllTest,
    "Cortex.Level.Streaming.DeletedExternalActorSaveAll",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelDeletedExternalActorSaveAllTest::RunTest(const FString& Parameters)
{
    const FCortexLevelDirtyPackagesSetAside SetAside;

    if (!TestNotNull(TEXT("Editor is available"), GEditor))
    {
        return false;
    }

    const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
    const FString MapPackageName = FString::Printf(TEXT("/Game/Temp/CortexLevel431_%s/Map"), *Suffix);
    const FString MapFilename = FPackageName::LongPackageNameToFilename(MapPackageName, FPackageName::GetMapPackageExtension());
    const FString ExternalActorsPath = ULevel::GetExternalActorsPath(MapPackageName);
    const FString ExternalActorsDir = FPackageName::LongPackageNameToFilename(ExternalActorsPath);

    UPackage* MapPackage = CreatePackage(*MapPackageName);
    if (!TestNotNull(TEXT("Temp map package created"), MapPackage))
    {
        return false;
    }

    UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Editor, false, TEXT("Map"), MapPackage);
    if (!TestNotNull(TEXT("Temp world created"), TestWorld))
    {
        MapPackage->MarkAsGarbage();
        return false;
    }
    TestWorld->PersistentLevel->SetUseExternalActors(true);
    TestWorld->PersistentLevel->SetUseActorFolders(true, false);

    UWorld* OriginalWorld = GEditor->GetEditorWorldContext().World();
    GEditor->GetEditorWorldContext().SetCurrentWorld(TestWorld);

    FString ExternalPackageName;
    ON_SCOPE_EXIT
    {
        GEditor->GetEditorWorldContext().SetCurrentWorld(OriginalWorld);
        TestWorld->DestroyWorld(false);
        TestWorld->MarkAsGarbage();

        for (TObjectIterator<UPackage> It; It; ++It)
        {
            if (It->GetName().Contains(Suffix))
            {
                It->SetDirtyFlag(false);
                It->MarkAsGarbage();
            }
        }

        IFileManager::Get().Delete(*MapFilename, false, true);
        IFileManager::Get().DeleteDirectory(*ExternalActorsDir, false, true);
        IFileManager::Get().DeleteDirectory(*FPaths::GetPath(MapFilename), false, true);
    };

    TestWorld->GetOutermost()->SetDirtyFlag(false);

    FCortexCommandRouter Router = CreateLevelRouterStreaming();

    TSharedPtr<FJsonObject> SpawnParams = MakeShared<FJsonObject>();
    SpawnParams->SetStringField(TEXT("class_name"), TEXT("PointLight"));
    TArray<TSharedPtr<FJsonValue>> Location;
    Location.Add(MakeShared<FJsonValueNumber>(0.0));
    Location.Add(MakeShared<FJsonValueNumber>(0.0));
    Location.Add(MakeShared<FJsonValueNumber>(0.0));
    SpawnParams->SetArrayField(TEXT("location"), Location);
    SpawnParams->SetStringField(TEXT("folder"), TEXT("Cortex431Folder"));

    const FCortexCommandResult SpawnResult = Router.Execute(TEXT("level.spawn_actor"), SpawnParams);
    if (!TestTrue(TEXT("spawn_actor succeeds"), SpawnResult.bSuccess) || !SpawnResult.Data.IsValid())
    {
        return false;
    }
    const FString ActorName = SpawnResult.Data->GetStringField(TEXT("name"));

    AActor* SpawnedActor = nullptr;
    for (TActorIterator<AActor> It(TestWorld); It; ++It)
    {
        if (It->GetName() == ActorName)
        {
            SpawnedActor = *It;
            break;
        }
    }
    if (!TestNotNull(TEXT("Spawned actor found"), SpawnedActor))
    {
        return false;
    }

    UPackage* SpawnedPackage = SpawnedActor->GetExternalPackage();
    if (!TestNotNull(TEXT("Spawned actor has an external package"), SpawnedPackage))
    {
        return false;
    }
    ExternalPackageName = SpawnedPackage->GetName();
    TestTrue(TEXT("Never-saved actor package is newly created"), SpawnedPackage->HasAnyPackageFlags(PKG_NewlyCreated));
    TestTrue(TEXT("Spawned actor package starts dirty"), SpawnedPackage->IsDirty());

    UActorFolder* SpawnedFolder = TestWorld->PersistentLevel->GetActorFolder(FName(TEXT("Cortex431Folder")));
    FString FolderPackageName;
    if (TestNotNull(TEXT("Spawned actor folder object exists"), SpawnedFolder))
    {
        FolderPackageName = SpawnedFolder->GetPackage()->GetName();
        TestTrue(TEXT("Never-saved folder package is newly created"), SpawnedFolder->GetPackage()->HasAnyPackageFlags(PKG_NewlyCreated));
        TestTrue(TEXT("Folder package starts dirty"), SpawnedFolder->GetPackage()->IsDirty());
    }

    TSharedPtr<FJsonObject> DeleteParams = MakeShared<FJsonObject>();
    DeleteParams->SetStringField(TEXT("actor"), ActorName);
    const FCortexCommandResult DeleteResult = Router.Execute(TEXT("level.delete_actor"), DeleteParams);
    TestTrue(TEXT("delete_actor succeeds"), DeleteResult.bSuccess);

    if (UPackage* DeletedPackage = FindPackage(nullptr, *ExternalPackageName))
    {
        TestFalse(TEXT("Deleted transient actor's empty external package is not left dirty"), DeletedPackage->IsDirty());
    }
    if (!FolderPackageName.IsEmpty())
    {
        if (UPackage* FolderPackage = FindPackage(nullptr, *FolderPackageName))
        {
            TestFalse(TEXT("Deleted transient actor's empty folder package is not left dirty"), FolderPackage->IsDirty());
        }
    }
    TestNull(TEXT("Transient actor folder is removed with its last actor"),
        TestWorld->PersistentLevel->GetActorFolder(FName(TEXT("Cortex431Folder"))));

    if (TestTrue(TEXT("Delete transaction can be undone"), GEditor->UndoTransaction()))
    {
        AActor* RestoredActor = nullptr;
        for (TActorIterator<AActor> It(TestWorld); It; ++It)
        {
            if (IsValid(*It) && It->GetName() == ActorName)
            {
                RestoredActor = *It;
                break;
            }
        }
        TestNotNull(TEXT("Undo restores the deleted actor"), RestoredActor);
        TestNotNull(TEXT("Undo restores the transient folder"),
            TestWorld->PersistentLevel->GetActorFolder(FName(TEXT("Cortex431Folder"))));
        if (UPackage* UndoPackage = FindPackage(nullptr, *ExternalPackageName))
        {
            TestTrue(TEXT("Undo restores the actor package dirty state"), UndoPackage->IsDirty());
        }
        if (!FolderPackageName.IsEmpty())
        {
            if (UPackage* UndoFolderPackage = FindPackage(nullptr, *FolderPackageName))
            {
                TestTrue(TEXT("Undo restores the folder package dirty state"), UndoFolderPackage->IsDirty());
            }
        }

        const FCortexCommandResult DeleteAgainResult = Router.Execute(TEXT("level.delete_actor"), DeleteParams);
        TestTrue(TEXT("delete_actor after undo succeeds"), DeleteAgainResult.bSuccess);
    }

    FCortexCoreModule& CoreModule = FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"));
    const auto IsExternalPackageListed = [&CoreModule, &ExternalPackageName, &Suffix]()
    {
        const FCortexCommandResult DirtyResult = CoreModule.GetCommandRouter().Execute(TEXT("core.list_dirty_packages"), MakeShared<FJsonObject>());
        if (!DirtyResult.bSuccess || !DirtyResult.Data.IsValid())
        {
            return true;
        }
        const TArray<TSharedPtr<FJsonValue>>* Packages = nullptr;
        if (!DirtyResult.Data->TryGetArrayField(TEXT("packages"), Packages) || Packages == nullptr)
        {
            return true;
        }
        for (const TSharedPtr<FJsonValue>& Value : *Packages)
        {
            const TSharedPtr<FJsonObject>* Entry = nullptr;
            FString Name;
            if (Value.IsValid() && Value->TryGetObject(Entry) && Entry != nullptr
                && (*Entry)->TryGetStringField(TEXT("package"), Name) && (Name == ExternalPackageName || Name.Contains(Suffix)))
            {
                return true;
            }
        }
        return false;
    };
    TestFalse(TEXT("Deleted actor package is not listed as dirty after delete"), IsExternalPackageListed());

    const FCortexCommandResult SaveAllResult = Router.Execute(TEXT("level.save_all"), MakeShared<FJsonObject>());
    TestTrue(FString::Printf(TEXT("save_all succeeds: %s"), *SaveAllResult.ErrorMessage), SaveAllResult.bSuccess);
    if (SaveAllResult.Data.IsValid())
    {
        bool bSaved = false;
        SaveAllResult.Data->TryGetBoolField(TEXT("saved"), bSaved);
        TestTrue(TEXT("save_all reports saved"), bSaved);
    }

    if (UPackage* RemainingPackage = FindPackage(nullptr, *ExternalPackageName))
    {
        TestFalse(TEXT("Deleted actor's empty external package is not left dirty after save_all"), RemainingPackage->IsDirty());
    }
    TestFalse(TEXT("Deleted actor package is not listed as dirty after save_all"), IsExternalPackageListed());

    return true;
}

// Issue 431: a deletion of an actor whose external package was already saved must stay dirty
// until save_all persists it; only never-saved empty packages are transient leftovers.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelDeletedSavedExternalActorSaveAllTest,
    "Cortex.Level.Streaming.DeletedSavedExternalActorSaveAll",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelDeletedSavedExternalActorSaveAllTest::RunTest(const FString& Parameters)
{
    const FCortexLevelDirtyPackagesSetAside SetAside;

    if (!TestNotNull(TEXT("Editor is available"), GEditor))
    {
        return false;
    }

    const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
    const FString MapPackageName = FString::Printf(TEXT("/Game/Temp/CortexLevel431Saved_%s/Map"), *Suffix);
    const FString MapFilename = FPackageName::LongPackageNameToFilename(MapPackageName, FPackageName::GetMapPackageExtension());
    const FString ExternalActorsPath = ULevel::GetExternalActorsPath(MapPackageName);
    const FString ExternalActorsDir = FPackageName::LongPackageNameToFilename(ExternalActorsPath);

    UPackage* MapPackage = CreatePackage(*MapPackageName);
    if (!TestNotNull(TEXT("Temp map package created"), MapPackage))
    {
        return false;
    }
    UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Editor, false, TEXT("Map"), MapPackage);
    if (!TestNotNull(TEXT("Temp world created"), TestWorld))
    {
        MapPackage->MarkAsGarbage();
        return false;
    }

    UWorld* OriginalWorld = GEditor->GetEditorWorldContext().World();
    GEditor->GetEditorWorldContext().SetCurrentWorld(TestWorld);

    FString ExternalPackageName;
    ON_SCOPE_EXIT
    {
        GEditor->GetEditorWorldContext().SetCurrentWorld(OriginalWorld);
        TestWorld->DestroyWorld(false);
        TestWorld->MarkAsGarbage();

        for (TObjectIterator<UPackage> It; It; ++It)
        {
            if (It->GetName().Contains(Suffix))
            {
                It->SetDirtyFlag(false);
                It->MarkAsGarbage();
            }
        }

        IFileManager::Get().Delete(*MapFilename, false, true);
        IFileManager::Get().DeleteDirectory(*ExternalActorsDir, false, true);
        IFileManager::Get().DeleteDirectory(*FPaths::GetPath(ExternalActorsDir), false, true);
        IFileManager::Get().DeleteDirectory(*FPaths::GetPath(MapFilename), false, true);
    };

    TestWorld->SetFlags(RF_Public | RF_Standalone);
    TestWorld->PersistentLevel->SetUseExternalActors(true);
    TestWorld->PersistentLevel->SetUseActorFolders(true, false);

    IFileManager::Get().MakeDirectory(*FPaths::GetPath(MapFilename), true);
    {
        FSavePackageArgs MapArgs;
        MapArgs.TopLevelFlags = RF_Standalone;
        MapArgs.SaveFlags = SAVE_NoError;
        if (!TestTrue(TEXT("Temp map saves"),
            UPackage::SavePackage(MapPackage, TestWorld, *MapFilename, MapArgs)))
        {
            return false;
        }
    }

    FCortexCommandRouter Router = CreateLevelRouterStreaming();

    TSharedPtr<FJsonObject> SpawnParams = MakeShared<FJsonObject>();
    SpawnParams->SetStringField(TEXT("class_name"), TEXT("PointLight"));
    TArray<TSharedPtr<FJsonValue>> Location;
    Location.Add(MakeShared<FJsonValueNumber>(0.0));
    Location.Add(MakeShared<FJsonValueNumber>(0.0));
    Location.Add(MakeShared<FJsonValueNumber>(0.0));
    SpawnParams->SetArrayField(TEXT("location"), Location);

    const FCortexCommandResult SpawnResult = Router.Execute(TEXT("level.spawn_actor"), SpawnParams);
    if (!TestTrue(TEXT("spawn_actor succeeds"), SpawnResult.bSuccess) || !SpawnResult.Data.IsValid())
    {
        return false;
    }
    const FString ActorName = SpawnResult.Data->GetStringField(TEXT("name"));

    AActor* SpawnedActor = nullptr;
    for (TActorIterator<AActor> It(TestWorld); It; ++It)
    {
        if (It->GetName() == ActorName)
        {
            SpawnedActor = *It;
            break;
        }
    }
    if (!TestNotNull(TEXT("Spawned actor found"), SpawnedActor))
    {
        return false;
    }
    UPackage* SpawnedPackage = SpawnedActor->GetExternalPackage();
    if (!TestNotNull(TEXT("Spawned actor has an external package"), SpawnedPackage))
    {
        return false;
    }
    ExternalPackageName = SpawnedPackage->GetName();

    const FCortexCommandResult SaveLevelResult = Router.Execute(TEXT("level.save_level"), MakeShared<FJsonObject>());
    TestTrue(TEXT("save_level succeeds"), SaveLevelResult.bSuccess);
    TestTrue(TEXT("Saved external actor package has a file"), FPackageName::DoesPackageExist(ExternalPackageName));
    TestFalse(TEXT("Saved external actor package is no longer newly created"), SpawnedPackage->HasAnyPackageFlags(PKG_NewlyCreated));
    TestFalse(TEXT("Saved external actor package is clean"), SpawnedPackage->IsDirty());

    TSharedPtr<FJsonObject> DeleteParams = MakeShared<FJsonObject>();
    DeleteParams->SetStringField(TEXT("actor"), ActorName);
    const FCortexCommandResult DeleteResult = Router.Execute(TEXT("level.delete_actor"), DeleteParams);
    TestTrue(TEXT("delete_actor succeeds"), DeleteResult.bSuccess);
    TestTrue(TEXT("Deleting a saved actor leaves its package dirty until saved"), SpawnedPackage->IsDirty());

    FCortexCoreModule& CoreModule = FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"));
    const auto IsPackageListed = [&CoreModule, &ExternalPackageName]()
    {
        const FCortexCommandResult DirtyResult = CoreModule.GetCommandRouter().Execute(TEXT("core.list_dirty_packages"), MakeShared<FJsonObject>());
        if (!DirtyResult.bSuccess || !DirtyResult.Data.IsValid())
        {
            return false;
        }
        const TArray<TSharedPtr<FJsonValue>>* Packages = nullptr;
        if (!DirtyResult.Data->TryGetArrayField(TEXT("packages"), Packages) || Packages == nullptr)
        {
            return false;
        }
        for (const TSharedPtr<FJsonValue>& Value : *Packages)
        {
            const TSharedPtr<FJsonObject>* Entry = nullptr;
            FString Name;
            if (Value.IsValid() && Value->TryGetObject(Entry) && Entry != nullptr
                && (*Entry)->TryGetStringField(TEXT("package"), Name) && Name == ExternalPackageName)
            {
                return true;
            }
        }
        return false;
    };
    TestTrue(TEXT("Unsaved deletion is listed as dirty"), IsPackageListed());

    const FCortexCommandResult SaveAllResult = Router.Execute(TEXT("level.save_all"), MakeShared<FJsonObject>());
    TestTrue(FString::Printf(TEXT("save_all succeeds: %s"), *SaveAllResult.ErrorMessage), SaveAllResult.bSuccess);
    if (UPackage* RemainingPackage = FindPackage(nullptr, *ExternalPackageName))
    {
        TestFalse(TEXT("Saved deletion package is not left dirty"), RemainingPackage->IsDirty());
    }
    TestFalse(TEXT("Saved deletion package is not listed as dirty after save_all"), IsPackageListed());

    return true;
}

// save_all itself must clear empty never-saved external packages left by a path outside
// level.delete_actor (here the editor actor subsystem).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelSaveAllClearsEngineDeletedExternalActorTest,
    "Cortex.Level.Streaming.SaveAllClearsEngineDeletedExternalActor",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelSaveAllClearsEngineDeletedExternalActorTest::RunTest(const FString& Parameters)
{
    const FCortexLevelDirtyPackagesSetAside SetAside;

    FCortexExternalActorTestWorld Fixture;
    if (!TestTrue(TEXT("Temp OFPA world created"), Fixture.Initialize()))
    {
        return false;
    }

    FCortexCommandRouter Router = CreateLevelRouterStreaming();
    bool bSpawnOk = false;
    const FCortexSpawnedLevelActor Spawned = SpawnPointLightForStreaming(Router, Fixture.World, FString(), bSpawnOk);
    if (!TestTrue(TEXT("spawn_actor succeeds"), bSpawnOk) || !TestNotNull(TEXT("Spawned actor"), Spawned.Actor))
    {
        return false;
    }
    if (!TestNotNull(TEXT("Spawned actor external package"), Spawned.Package))
    {
        return false;
    }
    TestTrue(TEXT("Never-saved actor package starts dirty"), Spawned.Package->IsDirty());

    UEditorActorSubsystem* ActorSubsystem = GEditor->GetEditorSubsystem<UEditorActorSubsystem>();
    if (!TestNotNull(TEXT("EditorActorSubsystem available"), ActorSubsystem)
        || !TestTrue(TEXT("Engine DestroyActor succeeds"), ActorSubsystem->DestroyActor(Spawned.Actor)))
    {
        return false;
    }
    if (UPackage* RawPackage = FindPackage(nullptr, *Spawned.PackageName))
    {
        TestTrue(TEXT("Engine DeleteActor leaves empty external package dirty"), RawPackage->IsDirty());
    }

    bool bQueryOk = false;
    TestTrue(TEXT("Raw leftover is listed before save_all"), IsDirtyPackageContaining(Spawned.PackageName, bQueryOk));
    TestTrue(TEXT("list_dirty_packages succeeds before save_all"), bQueryOk);

    const FCortexCommandResult SaveAllResult = Router.Execute(TEXT("level.save_all"), MakeShared<FJsonObject>());
    TestTrue(FString::Printf(TEXT("save_all succeeds: %s"), *SaveAllResult.ErrorMessage), SaveAllResult.bSuccess);
    if (SaveAllResult.Data.IsValid())
    {
        bool bSaved = false;
        SaveAllResult.Data->TryGetBoolField(TEXT("saved"), bSaved);
        TestTrue(TEXT("save_all reports saved"), bSaved);
    }
    if (UPackage* RemainingPackage = FindPackage(nullptr, *Spawned.PackageName))
    {
        TestFalse(TEXT("save_all clears the never-saved empty external package"), RemainingPackage->IsDirty());
    }
    TestFalse(TEXT("Raw leftover is not listed after save_all"), IsDirtyPackageContaining(Spawned.PackageName, bQueryOk));
    TestTrue(TEXT("list_dirty_packages succeeds after save_all"), bQueryOk);

    return true;
}

// Folder cleanup only removes external folders created by Cortex folder assignment, keeps
// referenced/user-created folders, and walks up through tracked parents.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexLevelTransientFolderCleanupTest,
    "Cortex.Level.Streaming.TransientFolderCleanup",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexLevelTransientFolderCleanupTest::RunTest(const FString& Parameters)
{
    FCortexExternalActorTestWorld Fixture;
    if (!TestTrue(TEXT("Temp OFPA world created"), Fixture.Initialize()))
    {
        return false;
    }

    FCortexCommandRouter Router = CreateLevelRouterStreaming();
    ULevel* Level = Fixture.World->PersistentLevel;

    const FFolder WorldRoot = FFolder::GetWorldRootFolder(Fixture.World);
    const FFolder UserFolder(WorldRoot.GetRootObject(), FName(TEXT("UserFolder")));
    if (!TestTrue(TEXT("User-created folder created"), FActorFolders::Get().CreateFolder(*Fixture.World, UserFolder)))
    {
        return false;
    }
    UObject* UserFolderObject = Level->GetActorFolder(FName(TEXT("UserFolder")));
    if (!TestNotNull(TEXT("User-created folder object exists"), UserFolderObject))
    {
        return false;
    }

    bool bSpawnAOk = false;
    const FCortexSpawnedLevelActor A = SpawnPointLightForStreaming(
        Router, Fixture.World, TEXT("UserFolder/Lights"), bSpawnAOk);
    if (!TestTrue(TEXT("spawn_actor A succeeds"), bSpawnAOk) || !TestNotNull(TEXT("Spawned actor A"), A.Actor))
    {
        return false;
    }
    bool bSpawnBOk = false;
    const FCortexSpawnedLevelActor B = SpawnPointLightForStreaming(
        Router, Fixture.World, TEXT("UserFolder/Lights"), bSpawnBOk);
    if (!TestTrue(TEXT("spawn_actor B succeeds"), bSpawnBOk) || !TestNotNull(TEXT("Spawned actor B"), B.Actor))
    {
        return false;
    }

    UObject* LightsFolderObject = Level->GetActorFolder(FName(TEXT("UserFolder/Lights")));
    if (!TestNotNull(TEXT("Tracked child folder exists"), LightsFolderObject))
    {
        return false;
    }
    const FString LightsPackageName = LightsFolderObject->GetPackage()->GetName();

    TSharedPtr<FJsonObject> DeleteAParams = MakeShared<FJsonObject>();
    DeleteAParams->SetStringField(TEXT("actor"), A.Name);
    TestTrue(TEXT("delete_actor A succeeds"), Router.Execute(TEXT("level.delete_actor"), DeleteAParams).bSuccess);
    TestNotNull(TEXT("Folder still referenced by sibling remains"), Level->GetActorFolder(FName(TEXT("UserFolder/Lights"))));
    if (UPackage* APackage = FindPackage(nullptr, *A.PackageName))
    {
        TestFalse(TEXT("Deleted sibling's empty package is clean"), APackage->IsDirty());
    }
    if (UPackage* BPackage = FindPackage(nullptr, *B.PackageName))
    {
        TestTrue(TEXT("Remaining sibling's package is still dirty"), BPackage->IsDirty());
    }

    TSharedPtr<FJsonObject> DeleteBParams = MakeShared<FJsonObject>();
    DeleteBParams->SetStringField(TEXT("actor"), B.Name);
    TestTrue(TEXT("delete_actor B succeeds"), Router.Execute(TEXT("level.delete_actor"), DeleteBParams).bSuccess);
    TestNull(TEXT("Emptied tracked child folder is removed"), Level->GetActorFolder(FName(TEXT("UserFolder/Lights"))));
    TestNotNull(TEXT("User-created parent folder is not removed"), Level->GetActorFolder(FName(TEXT("UserFolder"))));
    if (UPackage* LightsPackage = FindPackage(nullptr, *LightsPackageName))
    {
        TestFalse(TEXT("Removed child folder package is clean"), LightsPackage->IsDirty());
    }
    if (UPackage* BPackage = FindPackage(nullptr, *B.PackageName))
    {
        TestFalse(TEXT("Last deleted actor's package is clean"), BPackage->IsDirty());
    }

    // set_folder creates tracked folders; moving the actor back to the root removes them.
    bool bSpawnCOk = false;
    const FCortexSpawnedLevelActor C = SpawnPointLightForStreaming(Router, Fixture.World, FString(), bSpawnCOk);
    if (!TestTrue(TEXT("spawn_actor C succeeds"), bSpawnCOk) || !TestNotNull(TEXT("Spawned actor C"), C.Actor))
    {
        return false;
    }
    TSharedPtr<FJsonObject> SetFolderParams = MakeShared<FJsonObject>();
    SetFolderParams->SetStringField(TEXT("actor"), C.Name);
    SetFolderParams->SetStringField(TEXT("folder"), TEXT("CortexSetFolder/Child"));
    TestTrue(TEXT("set_folder creates tracked folders"), Router.Execute(TEXT("level.set_folder"), SetFolderParams).bSuccess);
    UObject* SetFolderObject = Level->GetActorFolder(FName(TEXT("CortexSetFolder/Child")));
    if (!TestNotNull(TEXT("set_folder created nested folder object"), SetFolderObject))
    {
        return false;
    }
    const FString SetFolderPackageName = SetFolderObject->GetPackage()->GetName();
    SetFolderParams->SetStringField(TEXT("folder"), TEXT(""));
    TestTrue(TEXT("set_folder back to root succeeds"), Router.Execute(TEXT("level.set_folder"), SetFolderParams).bSuccess);
    TestNull(TEXT("set_folder cleans the emptied tracked child folder"),
        Level->GetActorFolder(FName(TEXT("CortexSetFolder/Child"))));
    TestNull(TEXT("set_folder cleans the emptied tracked parent folder"),
        Level->GetActorFolder(FName(TEXT("CortexSetFolder"))));
    if (UPackage* SetFolderPackage = FindPackage(nullptr, *SetFolderPackageName))
    {
        TestFalse(TEXT("set_folder cleaned folder package is not dirty"), SetFolderPackage->IsDirty());
    }

    return true;
}
