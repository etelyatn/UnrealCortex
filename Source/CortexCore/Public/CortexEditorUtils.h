#pragma once

#include "CoreMinimal.h"

class AActor;
class UActorComponent;
class FJsonObject;
class UClass;
class UObject;
class UWorld;
struct FCortexCommandResult;

/** Shared editor utility functions for the UnrealCortex plugin.
 *  For PIE-specific utilities (GetPIEWorld, PIENotActiveError),
 *  use FCortexPIEUtils from CortexEditor module instead. */
class CORTEXCORE_API FCortexEditorUtils
{
public:
	/** How a caller-supplied asset path resolved to an asset object. */
	enum class EAssetPathStatus : uint8
	{
		Found,
		Empty,
		InvalidPackage,
		PackageNotFound,
		ObjectNotFound,
		WrongClass,
	};

	/** Find the actor of World named by label, internal name or object path, in that order, ignoring case.
	 *  A label or internal name shared by several actors is refused with AMBIGUOUS_ACTOR and their object
	 *  paths in the 'matches' detail; no match gives ACTOR_NOT_FOUND. */
	static AActor* FindActor(UWorld* World, const FString& ActorIdentifier, FCortexCommandResult& OutError);

	/** The actor's component of ComponentClass: the one named Name, or the only one when Name is empty.
	 *  Refuses with COMPONENT_NOT_FOUND, TYPE_MISMATCH (Name has another class) or AMBIGUOUS_COMPONENT. */
	static UActorComponent* FindComponent(
		const AActor& Actor, UClass* ComponentClass, const FString& Name, FCortexCommandResult& OutError);

	/** Resolve an asset path that may be a package path, an asset object path or the generated class
	 *  path of that asset (trailing _C). A trailing _C is the generated-class convention only when no
	 *  asset object of that exact name exists, so an asset whose own name ends in _C keeps priority.
	 *  Returns the normalized path unchanged when it names a package, an object path or a missing
	 *  package, so the caller's own not-found error still applies. */
	static FString ResolveAssetObjectPath(const FString& InPath);

	/** Find the top-level asset object of AssetClass named by a package path, asset object path or
	 *  generated class path. Loads the package only when it exists, follows a redirector, and never
	 *  emits a load warning for a missing object or a wrong class. On Found, OutObject and
	 *  OutResolvedObjectPath receive the asset and its object path. */
	static EAssetPathStatus FindAssetObject(
		const FString& InPath,
		UClass* AssetClass,
		UObject*& OutObject,
		FString& OutResolvedObjectPath);

	/** The destination object path of the ObjectRedirector at AssetPath, or empty when there is none. Reads the
	 *  loaded redirector or the Asset Registry tag. Accepts the same path forms as ResolveAssetObjectPath. */
	static FString FindRedirectorDestinationPath(const FString& AssetPath);

	/** For a successful read: names the destination of every asset path parameter that is a redirector, so
	 *  the payload is never silently read as the requested asset's. asset_path and blueprint_path report
	 *  resolved_from_redirector; source_path and target_path report source_/target_resolved_from_redirector. */
	static void AddRedirectorProvenance(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& Result);

	/** Notify the editor that an asset was modified via MCP.
	 *  Broadcasts asset update events so the Content Browser and open editors refresh. */
	static void NotifyAssetModified(UObject* Asset);

	/** Normalize a virtual content path, defaulting relative paths to /Game. */
	static FString NormalizeMountedContentPath(const FString& InPath);

	/** Return true if the path targets a writable mounted content root. */
	static bool IsWritableMountedContentPath(const FString& InPath, FString& OutError);

	/** Validate the long package name of a new asset before CreatePackage: a valid long package name as given,
	 *  under a writable mounted root, mapped to a file. On success OutFilename is the .uasset filename to save to. */
	static bool ValidateNewAssetPackageName(const FString& PackageName, FString& OutFilename, FString& OutError);

	/** Return mounted content roots that Cortex write operations may target. */
	static TArray<FString> GetWritableMountedContentRoots();

	/** Delete the given loaded assets in one ObjectTools::ForceDeleteObjects call, then remove the
	 *  package file of every asset the editor actually deleted. Assets the editor refused (for
	 *  example because an editor vetoed the delete) keep their object and their file.
	 *
	 *  The returned array is aligned with Assets: an empty string means that asset's object was
	 *  deleted and its package file is gone, otherwise the string describes why the asset and its
	 *  file were left alone. One failing asset never prevents the other assets from being deleted.
	 *
	 *  Must be called on the game thread with the editor loaded. */
	static TArray<FString> DeleteLoadedAssets(const TArray<UObject*>& Assets);

	/** Return the sorted, unique package names that reference any package in PackageNames from
	 *  outside that set. Only package dependencies count (an asset must really reference the package);
	 *  AssetManager management edges are ignored, so a primary asset rule or label never blocks a
	 *  delete. References between packages inside the set are not reported, so deleting a folder is
	 *  not blocked by its own assets referencing each other. */
	static TArray<FString> GetExternalReferencers(const TArray<FName>& PackageNames);

	/** Loaded, dirty packages outside PackageNames that reference one of them in memory, by hard, weak
	 *  or soft reference. The asset registry only knows what was saved, so delete commands need this as well. */
	static TArray<FName> GetUnsavedReferencers(const TArray<FName>& PackageNames);

	/** Guard for a delete command that loaded Asset from AssetPath. Refuses a path outside the writable
	 *  content roots, or a redirector path, which would delete the destination, with INVALID_FIELD and,
	 *  unless bForce, an asset that other packages
	 *  reference with HAS_REFERENCES and their names in the 'referencers' detail. */
	static bool CheckAssetDeletable(
		const FString& AssetPath, const UObject* Asset, bool bForce, FCortexCommandResult& OutError);

#if WITH_DEV_AUTOMATION_TESTS
	static void AddTestWritableContentRoot(const FString& InRoot);
	static void RemoveTestWritableContentRoot(const FString& InRoot);
#else
	static void AddTestWritableContentRoot(const FString&) {}
	static void RemoveTestWritableContentRoot(const FString&) {}
#endif
};
