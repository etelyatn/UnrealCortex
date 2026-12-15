#pragma once

#include "CoreMinimal.h"
#include "Containers/TransArray.h"
#include "CortexCommandRouter.h"

class AActor;
class UActorComponent;
class ULevel;
class UWorld;
class UJsonObject;
class UPackage;
struct FFolder;

/** Detaches the editor transaction buffer while a PIE write runs. PIE world clones retain
 *  RF_Transactional and an outer core.batch transaction keeps GUndo active, so an engine setter
 *  (SetActorLabel, SetFolderPath, ...) would otherwise journal transient PIE objects; PIE
 *  teardown then resets the whole undo history. Inactive for editor-world writes. */
class FCortexLevelPIETransactionScope
{
public:
    explicit FCortexLevelPIETransactionScope(UWorld* World);
    ~FCortexLevelPIETransactionScope();

    FCortexLevelPIETransactionScope(const FCortexLevelPIETransactionScope&) = delete;
    FCortexLevelPIETransactionScope& operator=(const FCortexLevelPIETransactionScope&) = delete;

private:
    bool bActive = false;
    ITransaction* PreviousUndo = nullptr;
};

class FCortexLevelUtils
{
public:
    static UWorld* GetEditorWorld(FCortexCommandResult& OutError);

    /** Parse the optional `world` param. Absent means "editor". A present empty, non-string or
     *  unknown value is refused with INVALID_VALUE. */
    static bool ParseWorldMode(const TSharedPtr<FJsonObject>& Params, FString& OutWorldMode, FCortexCommandResult& OutError);

    /** Resolve the optional `world` param: absent or "editor" targets the editor world,
     *  "pie" targets GEditor->PlayWorld (PIE_NOT_ACTIVE when PIE is not running), and any
     *  other value is refused with INVALID_VALUE. */
    static UWorld* ResolveWorld(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError);

    /** Editor-world writes are transactable; PIE writes are transient and must not enter the
     *  editor transaction buffer (PIE teardown resets it and discards editor undo history). */
    static bool ShouldTransact(UWorld* World);

    /** Validate a top-level `world` and copy it into every batch item whose params do not already
     *  set one. Returns false with the same INVALID_VALUE refusal the single-target shape uses. */
    static bool ApplyWorldToBatchRequest(
        const TSharedPtr<FJsonObject>& Params,
        FCortexBatchMutationRequest& Request,
        FCortexCommandResult& OutError);

    static AActor* FindActorByLabelOrPath(UWorld* World, const FString& ActorIdentifier, FCortexCommandResult& OutError);
    static UClass* ResolveActorClass(const FString& ClassIdentifier, FCortexCommandResult& OutError);
    static TSharedPtr<FJsonObject> SerializeActorSummary(AActor* Actor);

    /** World-space AABB of the actor's registered primitive components (non-colliding included,
     *  per-class GetComponentsBoundingBox overrides honored). An invalid box (no registered
     *  primitive component) becomes a point at the actor location; a root-less actor reports the
     *  origin because AActor::GetActorLocation() returns zero. Shared by get_bounds and the
     *  placement metadata so the two surfaces cannot drift. */
    static FBox GetWorldBounds(AActor* Actor);

    /** Add the placement metadata fields to an actor reply: world-space
     *  `bounds {min,max,center,extent}` and `pivot` (the actor's world transform origin). */
    static void AppendPlacementMetadata(AActor* Actor, TSharedPtr<FJsonObject> Json);

    /** True for a never-saved external package (PKG_NewlyCreated external map data) whose objects
     *  are all garbage/transient: a deleted transient actor or folder left nothing to save. */
    static bool IsEmptyNewExternalPackage(UPackage* Package);

    /** Clear the dirty flag on every loaded empty new external package. */
    static void ClearEmptyNewExternalPackageDirtyFlags();

    /** Assign an actor's folder, remembering never-saved external actor folders this command created. */
    static void SetActorFolderTrackingCreated(AActor* Actor, const FName& FolderPath);

    /** True for an external actor folder package created by SetActorFolderTrackingCreated. */
    static bool IsTrackedNewActorFolderPackage(const UPackage* Package);

    /** Delete tracked, newly-created, empty folders at/above StartFolder, clearing their packages. */
    static void CleanupTransientActorFolders(UWorld* World, ULevel* Level, const FFolder& StartFolder);

    /** Resolve a sublevel by short name (e.g. "LVL_Cubic_Campus_BPs") to its loaded ULevel*. */
    static ULevel* ResolveSublevel(UWorld* World, const FString& SublevelName, FCortexCommandResult& OutError);

    /** Append a lightweight components array (name + class) to an actor JSON object. */
    static void AppendComponentSummary(AActor* Actor, TSharedPtr<FJsonObject> Json);

    /** Collect up to MaxSuggestions actor labels/names that substring-match the query. */
    static TSharedPtr<FJsonObject> CollectActorSuggestions(UWorld* World, const FString& Query, int32 MaxSuggestions = 5);

    /** Collect component names as suggestions for COMPONENT_NOT_FOUND errors. */
    static TSharedPtr<FJsonObject> CollectComponentSuggestions(AActor* Actor, int32 MaxSuggestions = 5);

    /** Resolve a component identifier for property read/write: the exact instance name first,
     *  otherwise a component class name with an optional U prefix when exactly one component has
     *  that class. Ambiguous class matches refuse with AMBIGUOUS_COMPONENT and candidates. */
    static UActorComponent* ResolveComponent(AActor* Actor, const FString& Identifier, FCortexCommandResult& OutError);

    /** Resolve an actor property path. The actor UPROPERTY path is tried first. Only when its first
     *  segment is not an actor property is that segment resolved as a component identifier and the
     *  remaining single property name resolved on that component. */
    static bool ResolveActorPropertyPath(
        AActor* Actor,
        const FString& PropertyPath,
        FProperty*& OutProperty,
        void*& OutValuePtr,
        UActorComponent*& OutComponent,
        FString& OutComponentPropertyName,
        FCortexCommandResult& OutError);

    /** Parse an optional [X,Y,Z] JSON array field. Missing keeps DefaultValue; a present non-array, wrong length or non-numeric element is a refusal. */
    static bool TryParseVector(const TSharedPtr<FJsonObject>& Params, const TCHAR* FieldName, const FVector& DefaultValue, FVector& OutVector);

    /** Parse a required [X,Y,Z] JSON array field. Returns false if the field is missing, is not a 3-element array, or has a non-numeric element. */
    static bool ParseVectorField(const TSharedPtr<FJsonObject>& Params, const TCHAR* FieldName, FVector& OutVector);

    /** Serialize a vector as a [X,Y,Z] JSON array field. */
    static void SetVectorArray(TSharedPtr<FJsonObject> Json, const TCHAR* FieldName, const FVector& Vector);
};
