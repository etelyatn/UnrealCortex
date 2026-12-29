#include "CortexLevelUtils.h"

#include "ActorFolder.h"
#include "Components/ActorComponent.h"
#include "CortexPIEUtils.h"
#include "CortexPropertyUtils.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "EditorActorFolders.h"
#include "Engine/Blueprint.h"
#include "Engine/Engine.h"
#include "Engine/Level.h"
#include "Engine/LevelStreaming.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Folder.h"
#include "GameFramework/Actor.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"

UWorld* FCortexLevelUtils::GetEditorWorld(FCortexCommandResult& OutError)
{
    if (!GEngine)
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::EditorNotReady,
            TEXT("Engine is not available")
        );
        return nullptr;
    }

    UWorld* PreviewFallback = nullptr;
    for (const FWorldContext& Context : GEngine->GetWorldContexts())
    {
        if (Context.WorldType == EWorldType::Editor && Context.World())
        {
            return Context.World();
        }
        if (Context.WorldType == EWorldType::EditorPreview && Context.World() && !PreviewFallback)
        {
            PreviewFallback = Context.World();
        }
    }

    if (PreviewFallback)
    {
        return PreviewFallback;
    }

    OutError = FCortexCommandRouter::Error(
        CortexErrorCodes::EditorNotReady,
        TEXT("No editor world available")
    );
    return nullptr;
}

UWorld* FCortexLevelUtils::ResolveWorld(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
{
    FString WorldMode;
    if (!ParseWorldMode(Params, WorldMode, OutError))
    {
        return nullptr;
    }

    if (WorldMode.Equals(TEXT("editor"), ESearchCase::IgnoreCase))
    {
        return GetEditorWorld(OutError);
    }

    UWorld* PlayWorld = FCortexPIEUtils::GetPIEWorld();
    if (PlayWorld == nullptr)
    {
        OutError = FCortexPIEUtils::PIENotActiveError();
        return nullptr;
    }
    return PlayWorld;
}

bool FCortexLevelUtils::ParseWorldMode(
    const TSharedPtr<FJsonObject>& Params,
    FString& OutWorldMode,
    FCortexCommandResult& OutError)
{
    OutWorldMode = TEXT("editor");
    if (!Params.IsValid() || !Params->HasField(TEXT("world")))
    {
        return true;
    }

    FString RequestedWorld;
    if (!Params->TryGetStringField(TEXT("world"), RequestedWorld) || RequestedWorld.IsEmpty())
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidValue,
            TEXT("world must be 'editor' or 'pie'")
        );
        return false;
    }

    if (!RequestedWorld.Equals(TEXT("editor"), ESearchCase::IgnoreCase)
        && !RequestedWorld.Equals(TEXT("pie"), ESearchCase::IgnoreCase))
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidValue,
            FString::Printf(TEXT("world must be 'editor' or 'pie', got '%s'"), *RequestedWorld)
        );
        return false;
    }

    OutWorldMode = RequestedWorld;
    return true;
}

bool FCortexLevelUtils::ShouldTransact(UWorld* World)
{
    return World != nullptr && World->WorldType != EWorldType::PIE;
}

bool FCortexLevelUtils::IsEmptyNewExternalPackage(UPackage* Package)
{
    return Package != nullptr
        && Package->HasAnyPackageFlags(PKG_NewlyCreated)
        && Package->HasAnyPackageFlags(PKG_ContainsMapData)
        && !Package->HasAnyPackageFlags(PKG_PlayInEditor)
        && UPackage::IsEmptyPackage(Package);
}

void FCortexLevelUtils::ClearEmptyNewExternalPackageDirtyFlags()
{
    for (TObjectIterator<UPackage> It; It; ++It)
    {
        UPackage* Package = *It;
        if (Package->IsDirty() && IsEmptyNewExternalPackage(Package))
        {
            Package->SetDirtyFlag(false);
        }
    }
}

namespace
{
TSet<FName> GTransientActorFolderPackages;

void CollectActorFolderPackagesAlongPath(ULevel* Level, const FName& FolderPath, TSet<FName>& OutPackages)
{
    if (!Level || FolderPath.IsNone())
    {
        return;
    }

    TArray<FString> Parts;
    FolderPath.ToString().ParseIntoArray(Parts, TEXT("/"), true);
    FString Prefix;
    for (const FString& Part : Parts)
    {
        if (!Prefix.IsEmpty())
        {
            Prefix += TEXT("/");
        }
        Prefix += Part;
        if (UObject* FolderObject = Level->GetActorFolder(FName(*Prefix)))
        {
            if (UPackage* Package = FolderObject->GetPackage())
            {
                OutPackages.Add(Package->GetFName());
            }
        }
    }
}

/** True when nothing in the world still points at this tracked transient actor folder. */
bool IsTransientActorFolderUnreferenced(UWorld* World, const FFolder& Folder)
{
    const FName FolderPath = Folder.GetPath();
    if (FolderPath.IsNone())
    {
        return false;
    }

    const FString FolderPathString = FolderPath.ToString();
    const FString ChildPrefix = FolderPathString + TEXT("/");
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        const AActor* Actor = *It;
        if (!IsValid(Actor) || Actor->GetFolderRootObject() != Folder.GetRootObject())
        {
            continue;
        }
        const FString ActorFolderPath = Actor->GetFolderPath().ToString();
        if (ActorFolderPath == FolderPathString || ActorFolderPath.StartsWith(ChildPrefix, ESearchCase::IgnoreCase))
        {
            return false;
        }
    }

    bool bHasChildFolder = false;
    FActorFolders::Get().ForEachFolder(*World, [&](const FFolder& OtherFolder)
    {
        if (OtherFolder.GetRootObject() != Folder.GetRootObject())
        {
            return true;
        }
        if (OtherFolder.GetPath() == FolderPath)
        {
            return true;
        }
        if (OtherFolder.GetPath().ToString().StartsWith(ChildPrefix, ESearchCase::IgnoreCase))
        {
            bHasChildFolder = true;
            return false;
        }
        return true;
    });
    if (bHasChildFolder)
    {
        return false;
    }

    TSet<FName> FolderPathsToCheck;
    FolderPathsToCheck.Add(FolderPath);
    bool bHasUnloadedActor = false;
    FActorFolders::ForEachActorDescInstanceInFolders(*World, FolderPathsToCheck,
        [&bHasUnloadedActor](const FWorldPartitionActorDescInstance*)
        {
            bHasUnloadedActor = true;
            return false;
        }, Folder.GetRootObject());
    return !bHasUnloadedActor;
}
}

void FCortexLevelUtils::SetActorFolderTrackingCreated(AActor* Actor, const FName& FolderPath)
{
    if (!Actor)
    {
        return;
    }

    ULevel* Level = Actor->GetLevel();
    UWorld* World = Actor->GetWorld();
    const bool bEditorActorFolderLevel = Level && World
        && World->WorldType != EWorldType::PIE
        && Level->IsUsingActorFolders()
        && !FolderPath.IsNone();

    TSet<FName> ExistingPackages;
    if (bEditorActorFolderLevel)
    {
        CollectActorFolderPackagesAlongPath(Level, FolderPath, ExistingPackages);
    }

    Actor->SetFolderPath(FolderPath);

    if (!bEditorActorFolderLevel)
    {
        return;
    }

    TSet<FName> CurrentPackages;
    CollectActorFolderPackagesAlongPath(Level, Actor->GetFolderPath(), CurrentPackages);
    for (const FName& PackageName : CurrentPackages)
    {
        if (ExistingPackages.Contains(PackageName))
        {
            continue;
        }
        UPackage* Package = FindPackage(nullptr, *PackageName.ToString());
        if (Package
            && Package->HasAnyPackageFlags(PKG_NewlyCreated)
            && Package->HasAnyPackageFlags(PKG_ContainsMapData))
        {
            GTransientActorFolderPackages.Add(PackageName);
        }
    }
}

bool FCortexLevelUtils::IsTrackedNewActorFolderPackage(const UPackage* Package)
{
    return Package != nullptr && GTransientActorFolderPackages.Contains(Package->GetFName());
}

void FCortexLevelUtils::CleanupTransientActorFolders(UWorld* World, ULevel* Level, const FFolder& StartFolder)
{
    if (!World || !Level || !Level->IsUsingActorFolders())
    {
        return;
    }

    FFolder Folder = StartFolder;
    while (Folder.IsValid() && !Folder.IsNone())
    {
        UObject* FolderObject = Level->GetActorFolder(Folder.GetPath());
        if (!FolderObject)
        {
            break;
        }
        UPackage* FolderPackage = FolderObject->GetPackage();
        if (!IsTrackedNewActorFolderPackage(FolderPackage)
            || !FolderPackage->HasAnyPackageFlags(PKG_NewlyCreated)
            || !FolderPackage->HasAnyPackageFlags(PKG_ContainsMapData)
            || !IsTransientActorFolderUnreferenced(World, Folder))
        {
            break;
        }

        FActorFolders::Get().DeleteFolder(*World, Folder);
        if (IsEmptyNewExternalPackage(FolderPackage))
        {
            FolderPackage->SetDirtyFlag(false);
        }
        Folder = Folder.GetParent();
    }
}

bool FCortexLevelUtils::ApplyWorldToBatchRequest(
    const TSharedPtr<FJsonObject>& Params,
    FCortexBatchMutationRequest& Request,
    FCortexCommandResult& OutError)
{
    FString WorldMode;
    if (!ParseWorldMode(Params, WorldMode, OutError))
    {
        return false;
    }

    if (!Params.IsValid() || !Params->HasField(TEXT("world")))
    {
        return true;
    }

    for (FCortexBatchMutationItem& Item : Request.Items)
    {
        if (Item.Params.IsValid() && !Item.Params->HasField(TEXT("world")))
        {
            Item.Params->SetStringField(TEXT("world"), WorldMode);
        }
    }
    return true;
}

FCortexLevelPIETransactionScope::FCortexLevelPIETransactionScope(UWorld* World)
    : bActive(World != nullptr && World->WorldType == EWorldType::PIE)
    , PreviousUndo(GUndo)
{
    if (bActive)
    {
        GUndo = nullptr;
    }
}

FCortexLevelPIETransactionScope::~FCortexLevelPIETransactionScope()
{
    if (bActive)
    {
        GUndo = PreviousUndo;
    }
}

AActor* FCortexLevelUtils::FindActorByLabelOrPath(UWorld* World, const FString& ActorIdentifier, FCortexCommandResult& OutError)
{
    if (!World)
    {
        OutError = FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady, TEXT("World is not available"));
        return nullptr;
    }

    TArray<AActor*> LabelMatches;
    TArray<AActor*> NameMatches;
    AActor* PathMatch = nullptr;

    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* Actor = *It;
        if (!IsValid(Actor))
        {
            continue;
        }

        if (Actor->GetActorLabel() == ActorIdentifier)
        {
            LabelMatches.Add(Actor);
        }

        if (Actor->GetFName().ToString() == ActorIdentifier)
        {
            NameMatches.Add(Actor);
        }

        if (!PathMatch && Actor->GetPathName() == ActorIdentifier)
        {
            PathMatch = Actor;
        }
    }

    // A label wins over an internal name. Either one shared by several actors is refused:
    // internal names are unique only inside their level.
    const bool bByLabel = LabelMatches.Num() > 0;
    const TArray<AActor*>& SharedMatches = bByLabel ? LabelMatches : NameMatches;

    if (SharedMatches.Num() > 1)
    {
        TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
        TArray<TSharedPtr<FJsonValue>> Matches;
        for (AActor* Match : SharedMatches)
        {
            Matches.Add(MakeShared<FJsonValueString>(Match->GetPathName()));
        }
        Details->SetArrayField(TEXT("matches"), Matches);

        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::AmbiguousActor,
            FString::Printf(TEXT("Multiple actors found with %s: %s"),
                bByLabel ? TEXT("label") : TEXT("name"), *ActorIdentifier),
            Details
        );
        return nullptr;
    }

    if (SharedMatches.Num() == 1)
    {
        return SharedMatches[0];
    }

    if (PathMatch)
    {
        return PathMatch;
    }

    TSharedPtr<FJsonObject> SuggestionDetails = CollectActorSuggestions(World, ActorIdentifier);
    OutError = FCortexCommandRouter::Error(
        CortexErrorCodes::ActorNotFound,
        FString::Printf(TEXT("Actor not found: %s"), *ActorIdentifier),
        SuggestionDetails
    );
    return nullptr;
}

UClass* FCortexLevelUtils::ResolveActorClass(const FString& ClassIdentifier, FCortexCommandResult& OutError)
{
    if (ClassIdentifier.IsEmpty())
    {
        OutError = FCortexCommandRouter::Error(CortexErrorCodes::ClassNotFound, TEXT("Class identifier is empty"));
        return nullptr;
    }

    UClass* ResolvedClass = FindObject<UClass>(nullptr, *ClassIdentifier);

    if (!ResolvedClass && !ClassIdentifier.StartsWith(TEXT("/")))
    {
        const FString EnginePath = FString::Printf(TEXT("/Script/Engine.%s"), *ClassIdentifier);
        ResolvedClass = FindObject<UClass>(nullptr, *EnginePath);
    }

    if (!ResolvedClass)
    {
        for (TObjectIterator<UClass> It; It; ++It)
        {
            UClass* Candidate = *It;
            if (!IsValid(Candidate))
            {
                continue;
            }

            if (Candidate->GetName() == ClassIdentifier || Candidate->GetPathName() == ClassIdentifier)
            {
                ResolvedClass = Candidate;
                break;
            }
        }
    }

    if (!ResolvedClass)
    {
        const FString PkgName = FPackageName::ObjectPathToPackageName(ClassIdentifier);
        // Only call DoesPackageExist for valid mount-point paths (starting with "/") —
        // bare class names like "NonExistentClass_XYZ" are not valid package paths and
        // will trigger a LogPackageName warning inside DoesPackageExist.
        if (PkgName.StartsWith(TEXT("/")) && (FindPackage(nullptr, *PkgName) || FPackageName::DoesPackageExist(PkgName)))
        {
            UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *ClassIdentifier);
            if (Blueprint)
            {
                ResolvedClass = Blueprint->GeneratedClass;
            }
        }
    }

    if (!ResolvedClass || !ResolvedClass->IsChildOf(AActor::StaticClass()))
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::ClassNotFound,
            FString::Printf(TEXT("Actor class not found: %s"), *ClassIdentifier)
        );
        return nullptr;
    }

    return ResolvedClass;
}

FBox FCortexLevelUtils::GetWorldBounds(AActor* Actor)
{
    if (!Actor)
    {
        return FBox(ForceInit);
    }

    // World-space geometry bounds: registered primitive components, non-colliding included,
    // through the virtual so per-class overrides (e.g. ALevelBounds) are honored.
    FBox Box = Actor->GetComponentsBoundingBox(/*bNonColliding=*/true);
    if (!Box.IsValid)
    {
        const FVector Location = Actor->GetActorLocation();
        Box = FBox(Location, Location);
    }
    return Box;
}

void FCortexLevelUtils::AppendPlacementMetadata(AActor* Actor, TSharedPtr<FJsonObject> Json)
{
    if (!Actor || !Json.IsValid())
    {
        return;
    }

    const FBox Box = GetWorldBounds(Actor);
    TSharedPtr<FJsonObject> Bounds = MakeShared<FJsonObject>();
    SetVectorArray(Bounds, TEXT("min"), Box.Min);
    SetVectorArray(Bounds, TEXT("max"), Box.Max);
    SetVectorArray(Bounds, TEXT("center"), Box.GetCenter());
    SetVectorArray(Bounds, TEXT("extent"), Box.GetExtent());
    Json->SetObjectField(TEXT("bounds"), Bounds);
    SetVectorArray(Json, TEXT("pivot"), Actor->GetActorLocation());
}

TSharedPtr<FJsonObject> FCortexLevelUtils::SerializeActorSummary(AActor* Actor)
{
    TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
    if (!Actor)
    {
        return Json;
    }

    Json->SetStringField(TEXT("name"), Actor->GetName());
    Json->SetStringField(TEXT("label"), Actor->GetActorLabel());
    Json->SetStringField(TEXT("class"), Actor->GetClass()->GetName());
    Json->SetStringField(TEXT("object_path"), Actor->GetPathName());

    SetVectorArray(Json, TEXT("location"), Actor->GetActorLocation());

    Json->SetStringField(TEXT("folder"), Actor->GetFolderPath().ToString());

    TArray<TSharedPtr<FJsonValue>> Tags;
    for (const FName& Tag : Actor->Tags)
    {
        Tags.Add(MakeShared<FJsonValueString>(Tag.ToString()));
    }
    Json->SetArrayField(TEXT("tags"), Tags);

    return Json;
}

void FCortexLevelUtils::AppendComponentSummary(AActor* Actor, TSharedPtr<FJsonObject> Json)
{
    if (!Actor || !Json.IsValid())
    {
        return;
    }

    TArray<UActorComponent*> Components;
    Actor->GetComponents(Components);

    TArray<TSharedPtr<FJsonValue>> ComponentArray;
    for (UActorComponent* Component : Components)
    {
        if (!IsValid(Component))
        {
            continue;
        }

        TSharedPtr<FJsonObject> CompObj = MakeShared<FJsonObject>();
        CompObj->SetStringField(TEXT("name"), Component->GetName());
        CompObj->SetStringField(TEXT("class"), Component->GetClass()->GetName());
        CompObj->SetStringField(TEXT("object_path"), Component->GetPathName());
        ComponentArray.Add(MakeShared<FJsonValueObject>(CompObj));
    }

    Json->SetArrayField(TEXT("components"), ComponentArray);
    Json->SetNumberField(TEXT("component_count"), ComponentArray.Num());
}

TSharedPtr<FJsonObject> FCortexLevelUtils::CollectActorSuggestions(UWorld* World, const FString& Query, int32 MaxSuggestions)
{
    TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
    TArray<TSharedPtr<FJsonValue>> Suggestions;

    if (!World || Query.IsEmpty())
    {
        Details->SetArrayField(TEXT("suggestions"), Suggestions);
        return Details;
    }

    const FString QueryLower = Query.ToLower();

    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* Actor = *It;
        if (!IsValid(Actor))
        {
            continue;
        }

        const FString Label = Actor->GetActorLabel();
        const FString Name = Actor->GetName();

        if (Label.ToLower().Contains(QueryLower))
        {
            Suggestions.Add(MakeShared<FJsonValueString>(
                FString::Printf(TEXT("%s (label)"), *Label)));
        }
        else if (Name.ToLower().Contains(QueryLower))
        {
            Suggestions.Add(MakeShared<FJsonValueString>(
                FString::Printf(TEXT("%s (name)"), *Name)));
        }

        if (Suggestions.Num() >= MaxSuggestions)
        {
            break;
        }
    }

    Details->SetArrayField(TEXT("suggestions"), Suggestions);
    return Details;
}

TSharedPtr<FJsonObject> FCortexLevelUtils::CollectComponentSuggestions(AActor* Actor, int32 MaxSuggestions)
{
    TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
    TArray<TSharedPtr<FJsonValue>> Suggestions;

    if (Actor)
    {
        TArray<UActorComponent*> Components;
        Actor->GetComponents(Components);

        int32 Count = 0;
        for (UActorComponent* Comp : Components)
        {
            if (!IsValid(Comp))
            {
                continue;
            }

            Suggestions.Add(MakeShared<FJsonValueString>(
                FString::Printf(TEXT("%s (%s)"), *Comp->GetName(), *Comp->GetClass()->GetName())));

            if (++Count >= MaxSuggestions)
            {
                break;
            }
        }
    }

    Details->SetArrayField(TEXT("suggestions"), Suggestions);
    return Details;
}

UActorComponent* FCortexLevelUtils::ResolveComponent(
    AActor* Actor,
    const FString& Identifier,
    FCortexCommandResult& OutError)
{
    if (!Actor || Identifier.IsEmpty())
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::ComponentNotFound,
            FString::Printf(TEXT("Component not found: %s"), *Identifier));
        return nullptr;
    }

    TArray<UActorComponent*> Components;
    Actor->GetComponents(Components);

    for (UActorComponent* Component : Components)
    {
        if (IsValid(Component) && Component->GetName() == Identifier)
        {
            return Component;
        }
    }

    const FString ClassIdentifier = Identifier.StartsWith(TEXT("U")) ? Identifier.RightChop(1) : Identifier;
    TArray<UActorComponent*> ClassMatches;
    for (UActorComponent* Component : Components)
    {
        if (!IsValid(Component))
        {
            continue;
        }

        const FString ComponentClass = Component->GetClass()->GetName();
        if (ComponentClass == Identifier || ComponentClass == ClassIdentifier)
        {
            ClassMatches.Add(Component);
        }
    }

    if (ClassMatches.Num() == 1)
    {
        return ClassMatches[0];
    }

    if (ClassMatches.Num() > 1)
    {
        TArray<FString> CandidateNames;
        CandidateNames.Reserve(ClassMatches.Num());
        for (UActorComponent* Component : ClassMatches)
        {
            CandidateNames.Add(Component->GetName());
        }

        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::AmbiguousComponent,
            FString::Printf(
                TEXT("Component identifier '%s' matches %d components on '%s'; pass an instance name"),
                *Identifier, ClassMatches.Num(), *Actor->GetName()));
        OutError.AddContext(TEXT("candidates"), CandidateNames);
        return nullptr;
    }

    OutError = FCortexCommandRouter::Error(
        CortexErrorCodes::ComponentNotFound,
        FString::Printf(TEXT("Component not found: %s"), *Identifier),
        CollectComponentSuggestions(Actor));
    return nullptr;
}

bool FCortexLevelUtils::ResolveActorPropertyPath(
    AActor* Actor,
    const FString& PropertyPath,
    FProperty*& OutProperty,
    void*& OutValuePtr,
    UActorComponent*& OutComponent,
    FString& OutComponentPropertyName,
    FCortexCommandResult& OutError)
{
    OutComponent = nullptr;
    OutComponentPropertyName.Reset();

    if (FCortexPropertyUtils::ResolvePropertyPath(Actor, PropertyPath, OutProperty, OutValuePtr))
    {
        return true;
    }

    FString ComponentIdentifier;
    FString Remainder;
    if (!PropertyPath.Split(TEXT("."), &ComponentIdentifier, &Remainder)
        || ComponentIdentifier.IsEmpty()
        || Remainder.IsEmpty())
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::PropertyNotFound,
            FString::Printf(TEXT("Property path not found: %s"), *PropertyPath));
        return false;
    }

    // An actor property path that failed deeper keeps its property-not-found result instead of
    // being reinterpreted as a component lookup.
    if (Actor->GetClass()->FindPropertyByName(FName(*ComponentIdentifier)))
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::PropertyNotFound,
            FString::Printf(TEXT("Property path not found: %s"), *PropertyPath));
        return false;
    }

    FCortexCommandResult ComponentError;
    UActorComponent* Component = ResolveComponent(Actor, ComponentIdentifier, ComponentError);
    if (!Component)
    {
        OutError = ComponentError;
        return false;
    }

    FProperty* Property = Component->GetClass()->FindPropertyByName(FName(*Remainder));
    if (!Property)
    {
        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::PropertyNotFound,
            FString::Printf(TEXT("Property path not found: %s"), *PropertyPath));
        return false;
    }

    OutProperty = Property;
    OutValuePtr = Property->ContainerPtrToValuePtr<void>(Component);
    OutComponent = Component;
    OutComponentPropertyName = Remainder;
    return true;
}

namespace
{
    /** Vector components must be JSON numbers; a string, null or object element is a refusal. */
    bool TryReadVectorElements(const TArray<TSharedPtr<FJsonValue>>& Values, FVector& OutVector)
    {
        double X = 0.0;
        double Y = 0.0;
        double Z = 0.0;
        if (!Values[0].IsValid() || Values[0]->Type != EJson::Number
            || !Values[1].IsValid() || Values[1]->Type != EJson::Number
            || !Values[2].IsValid() || Values[2]->Type != EJson::Number)
        {
            return false;
        }

        Values[0]->TryGetNumber(X);
        Values[1]->TryGetNumber(Y);
        Values[2]->TryGetNumber(Z);

        OutVector = FVector(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z));
        return true;
    }
}

bool FCortexLevelUtils::TryParseVector(const TSharedPtr<FJsonObject>& Params, const TCHAR* FieldName, const FVector& DefaultValue, FVector& OutVector)
{
    OutVector = DefaultValue;

    // An absent field means "keep the default"; a present field of any other shape is a refusal.
    if (!Params.IsValid() || !Params->HasField(FieldName))
    {
        return true;
    }

    const TArray<TSharedPtr<FJsonValue>>* ArrayValue = nullptr;
    if (!Params->TryGetArrayField(FieldName, ArrayValue) || !ArrayValue || ArrayValue->Num() != 3)
    {
        return false;
    }

    return TryReadVectorElements(*ArrayValue, OutVector);
}

bool FCortexLevelUtils::ParseVectorField(const TSharedPtr<FJsonObject>& Params, const TCHAR* FieldName, FVector& OutVector)
{
    const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
    if (!Params.IsValid() || !Params->TryGetArrayField(FieldName, Values))
    {
        return false;
    }

    if (!Values || Values->Num() != 3)
    {
        return false;
    }

    return TryReadVectorElements(*Values, OutVector);
}

void FCortexLevelUtils::SetVectorArray(TSharedPtr<FJsonObject> Json, const TCHAR* FieldName, const FVector& Vector)
{
    TArray<TSharedPtr<FJsonValue>> Values;
    Values.Add(MakeShared<FJsonValueNumber>(Vector.X));
    Values.Add(MakeShared<FJsonValueNumber>(Vector.Y));
    Values.Add(MakeShared<FJsonValueNumber>(Vector.Z));
    Json->SetArrayField(FieldName, Values);
}

ULevel* FCortexLevelUtils::ResolveSublevel(UWorld* World, const FString& SublevelName, FCortexCommandResult& OutError)
{
    if (!World)
    {
        OutError = FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady, TEXT("World is not available"));
        return nullptr;
    }

    for (ULevelStreaming* StreamingLevel : World->GetStreamingLevels())
    {
        if (!StreamingLevel || !StreamingLevel->GetLoadedLevel())
        {
            continue;
        }

        const FString PackageName = StreamingLevel->GetWorldAssetPackageFName().ToString();
        if (PackageName.EndsWith(SublevelName) || StreamingLevel->GetWorldAsset().GetAssetName() == SublevelName)
        {
            return StreamingLevel->GetLoadedLevel();
        }
    }

    OutError = FCortexCommandRouter::Error(
        CortexErrorCodes::InvalidValue,
        FString::Printf(TEXT("Sublevel not found or not loaded: %s"), *SublevelName)
    );
    return nullptr;
}
