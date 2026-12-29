#include "CortexEditorUtils.h"
#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/TextBuffer.h"
#include "Modules/ModuleManager.h"
#include "ObjectTools.h"
#include "UObject/Class.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "Engine/DataTable.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Components/ActorComponent.h"
#include "GameFramework/Actor.h"
#include "Serialization/ArchiveUObject.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectIterator.h"

namespace
{
/** Walks one object the way a package save would, looking for a hard, weak or soft reference into the
 *  target packages. */
class FPackageReferenceArchive final : public FArchiveUObject
{
public:
	explicit FPackageReferenceArchive(const TSet<FName>& InTargets)
		: Targets(InTargets)
	{
		ArIsObjectReferenceCollector = true;
		ArShouldSkipBulkData = true;
		// Persistent: transient properties are skipped and soft pointers are visited.
		SetIsPersistent(true);
	}

	bool References(UObject* Object)
	{
		bFound = false;
		Check(Object->GetClass());
		Object->Serialize(*this);

		// Rows are only serialized while loading or saving, so walk them here.
		const UDataTable* Table = Cast<UDataTable>(Object);
		if (const UScriptStruct* RowStruct = Table ? Table->GetRowStruct() : nullptr)
		{
			for (const TPair<FName, uint8*>& Row : Table->GetRowMap())
			{
				if (Row.Value != nullptr)
				{
					const_cast<UScriptStruct*>(RowStruct)->SerializeBin(*this, Row.Value);
				}
			}
		}
		return bFound;
	}

	using FArchiveUObject::operator<<;

	virtual FArchive& operator<<(UObject*& Value) override
	{
		Check(Value);
		return *this;
	}

	virtual FArchive& operator<<(FWeakObjectPtr& Value) override
	{
		Check(Value.Get());
		return *this;
	}

	virtual FArchive& operator<<(FSoftObjectPtr& Value) override
	{
		Check(Value.ToSoftObjectPath());
		return *this;
	}

	virtual FArchive& operator<<(FSoftObjectPath& Value) override
	{
		Check(Value);
		return *this;
	}

private:
	void Check(const UObject* Object)
	{
		bFound = bFound || (Object != nullptr && Targets.Contains(Object->GetPackage()->GetFName()));
	}

	void Check(const FSoftObjectPath& Path)
	{
		bFound = bFound || Targets.Contains(Path.GetLongPackageFName());
	}

	const TSet<FName>& Targets;
	bool bFound = false;
};

FString TrimTrailingSlashExceptRoot(FString Path)
{
	while (Path.Len() > 1 && Path.EndsWith(TEXT("/")))
	{
		Path.LeftChopInline(1, EAllowShrinking::No);
	}

	return Path;
}

FString NormalizeMountRoot(const FString& InRoot)
{
	const FString NormalizedRoot = FCortexEditorUtils::NormalizeMountedContentPath(InRoot);
	if (!NormalizedRoot.StartsWith(TEXT("/")))
	{
		return FString();
	}

	int32 SecondSlashIndex = INDEX_NONE;
	if (NormalizedRoot.FindChar(TEXT('/'), SecondSlashIndex) && SecondSlashIndex == 0)
	{
		const int32 NextSlashIndex = NormalizedRoot.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromStart, 1);
		if (NextSlashIndex != INDEX_NONE)
		{
			return NormalizedRoot.Left(NextSlashIndex);
		}
	}

	return NormalizedRoot;
}

bool ContainsTraversalSegment(const FString& Path)
{
	TArray<FString> Segments;
	Path.ParseIntoArray(Segments, TEXT("/"), true);
	for (const FString& Segment : Segments)
	{
		if (Segment == TEXT(".."))
		{
			return true;
		}
	}

	return false;
}

bool IsRootPath(const FString& Path)
{
	return Path == NormalizeMountRoot(Path);
}

bool ValidateMountedContentPathForWrite(const FString& InPath, const FString& NormalizedPath, FString& OutError)
{
	FString InputPath = InPath;
	InputPath.TrimStartAndEndInline();

	FString SlashPath = InputPath;
	SlashPath.ReplaceInline(TEXT("\\"), TEXT("/"), ESearchCase::CaseSensitive);

	if (SlashPath.Contains(TEXT(":")))
	{
		OutError = FString::Printf(
			TEXT("Invalid mounted content path '%s': drive-colon and object-subpath forms are not writable package paths."),
			*InputPath);
		return false;
	}

	if (SlashPath.Contains(TEXT("//")) || NormalizedPath.Contains(TEXT("//")))
	{
		OutError = FString::Printf(
			TEXT("Invalid mounted content path '%s': duplicate separators are not allowed."),
			*InputPath);
		return false;
	}

	if (ContainsTraversalSegment(SlashPath) || ContainsTraversalSegment(NormalizedPath))
	{
		OutError = FString::Printf(
			TEXT("Invalid mounted content path '%s': '..' traversal segments are not allowed."),
			*InputPath);
		return false;
	}

	FText FailureReason;
	if (!IsRootPath(NormalizedPath) && !FPackageName::IsValidTextForLongPackageName(NormalizedPath, &FailureReason))
	{
		OutError = FString::Printf(
			TEXT("Invalid mounted content path '%s' normalized to '%s': %s"),
			*InputPath,
			*NormalizedPath,
			*FailureReason.ToString());
		return false;
	}

	return true;
}

bool IsDirectoryUnderProject(const FString& InDirectory)
{
	FString ProjectDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	FString Directory = FPaths::ConvertRelativePathToFull(InDirectory);
	FPaths::NormalizeDirectoryName(ProjectDir);
	FPaths::NormalizeDirectoryName(Directory);

	return FPaths::IsUnderDirectory(Directory, ProjectDir);
}

bool IsProjectPlugin(const TSharedRef<IPlugin>& Plugin)
{
	return Plugin->GetLoadedFrom() == EPluginLoadedFrom::Project
		|| IsDirectoryUnderProject(Plugin->GetBaseDir());
}

bool IsProjectContentPlugin(const TSharedRef<IPlugin>& Plugin)
{
	return IsProjectPlugin(Plugin)
		&& IsDirectoryUnderProject(Plugin->GetContentDir());
}

/** Delete a package file, retrying briefly because a queued file watcher or an external indexer can
 *  hold the file open for a moment after the in-memory delete. Returns true when the file is gone. */
bool TryRemovePackageFile(const FString& PackageFilename, const int32 MaxAttempts = 20)
{
	for (int32 Attempt = 0; Attempt < MaxAttempts; ++Attempt)
	{
		if (!IFileManager::Get().FileExists(*PackageFilename))
		{
			return true;
		}

		if (IFileManager::Get().Delete(*PackageFilename, false, false, true))
		{
			return true;
		}

		FPlatformProcess::Sleep(0.01f);
	}

	return !IFileManager::Get().FileExists(*PackageFilename);
}

#if WITH_DEV_AUTOMATION_TESTS
TArray<FString>& GetTestWritableContentRoots()
{
	static TArray<FString> Roots;
	return Roots;
}
#endif
}

void FCortexEditorUtils::NotifyAssetModified(UObject* Asset)
{
	if (Asset == nullptr)
	{
		return;
	}

	// Broadcast PostEditChange so open editors (DataTable viewer, etc.) refresh
	Asset->PostEditChange();

	UE_LOG(LogCortex, Verbose, TEXT("Notified editor of modified asset: %s"), *Asset->GetName());
}

FString FCortexEditorUtils::NormalizeMountedContentPath(const FString& InPath)
{
	FString Path = InPath;
	Path.TrimStartAndEndInline();
	Path.ReplaceInline(TEXT("\\"), TEXT("/"), ESearchCase::CaseSensitive);

	if (Path.IsEmpty())
	{
		return FString();
	}

	if (!Path.StartsWith(TEXT("/")))
	{
		Path = FString::Printf(TEXT("/Game/%s"), *Path);
	}

	return TrimTrailingSlashExceptRoot(Path);
}

UActorComponent* FCortexEditorUtils::FindComponent(
	const AActor* Actor, UClass* ComponentClass, const FString& Name, FCortexCommandResult& OutError)
{
	if (!Name.IsEmpty())
	{
		for (UActorComponent* Component : Actor->GetComponents())
		{
			if (Component == nullptr || Component->GetName() != Name)
			{
				continue;
			}
			if (!Component->IsA(ComponentClass))
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::TypeMismatch,
					FString::Printf(TEXT("Component '%s' on actor '%s' is %s, not a %s"), *Name, *Actor->GetName(),
						*Component->GetClass()->GetName(), *ComponentClass->GetName()));
				return nullptr;
			}
			return Component;
		}
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::ComponentNotFound,
			FString::Printf(TEXT("Component '%s' not found on actor '%s'"), *Name, *Actor->GetName()));
		return nullptr;
	}

	TArray<UActorComponent*> Components;
	for (UActorComponent* Component : Actor->GetComponents())
	{
		if (Component != nullptr && Component->IsA(ComponentClass))
		{
			Components.Add(Component);
		}
	}
	if (Components.IsEmpty())
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::ComponentNotFound,
			FString::Printf(TEXT("Actor '%s' has no %s"), *Actor->GetName(), *ComponentClass->GetName()));
		return nullptr;
	}
	if (Components.Num() > 1)
	{
		TArray<FString> Names;
		for (const UActorComponent* Component : Components)
		{
			Names.Add(Component->GetName());
		}
		Names.Sort();
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AmbiguousComponent,
			FString::Printf(TEXT("Actor '%s' has multiple %ss (%s); specify 'component'"),
				*Actor->GetName(), *ComponentClass->GetName(), *FString::Join(Names, TEXT(", "))));
		return nullptr;
	}
	return Components[0];
}

AActor* FCortexEditorUtils::FindActor(UWorld* World, const FString& ActorIdentifier, FCortexCommandResult& OutError)
{
	if (World == nullptr)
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

		if (PathMatch == nullptr && Actor->GetPathName() == ActorIdentifier)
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
		TArray<TSharedPtr<FJsonValue>> Matches;
		for (const AActor* Match : SharedMatches)
		{
			Matches.Add(MakeShared<FJsonValueString>(Match->GetPathName()));
		}
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetArrayField(TEXT("matches"), Matches);

		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AmbiguousActor,
			FString::Printf(TEXT("Multiple actors found with %s: %s"),
				bByLabel ? TEXT("label") : TEXT("name"), *ActorIdentifier),
			Details);
		return nullptr;
	}

	if (SharedMatches.Num() == 1)
	{
		return SharedMatches[0];
	}

	if (PathMatch != nullptr)
	{
		return PathMatch;
	}

	OutError = FCortexCommandRouter::Error(
		CortexErrorCodes::ActorNotFound,
		FString::Printf(TEXT("Actor not found: %s"), *ActorIdentifier));
	return nullptr;
}

FString FCortexEditorUtils::ResolveAssetObjectPath(const FString& InPath)
{
	const FString Path = NormalizeMountedContentPath(InPath);
	const int32 LastSlash = Path.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	if (Path.IsEmpty() || LastSlash == INDEX_NONE)
	{
		return Path;
	}

	const FString ObjectSegment = Path.Mid(LastSlash + 1);
	if (!ObjectSegment.Contains(TEXT(".")) || !ObjectSegment.EndsWith(TEXT("_C"), ESearchCase::CaseSensitive))
	{
		return Path;
	}

	// The trailing _C is the generated-class convention only when the literal object is not a real
	// asset: try the literal name first so an asset whose own name ends in _C still resolves.
	const FString PackagePath = FPackageName::ObjectPathToPackageName(Path);
	UPackage* Package = FindPackage(nullptr, *PackagePath);
	if (Package == nullptr && FPackageName::DoesPackageExist(PackagePath))
	{
		Package = LoadPackage(nullptr, *PackagePath, LOAD_None);
	}
	if (Package != nullptr)
	{
		const UObject* LiteralObject = FindObject<UObject>(Package, *FPackageName::ObjectPathToObjectName(Path));
		if (LiteralObject == nullptr || LiteralObject->IsA<UClass>())
		{
			return Path.LeftChop(2);
		}
		// A consolidated/moved class leaves a redirector named <Asset>_C whose destination is the
		// class; strip to the owning asset instead of treating the redirector as a real asset.
		if (const UObjectRedirector* Redirector = Cast<UObjectRedirector>(LiteralObject))
		{
			if (Redirector->DestinationObject != nullptr && Redirector->DestinationObject->IsA<UClass>())
			{
				return Path.LeftChop(2);
			}
		}
	}

	return Path;
}

FCortexEditorUtils::EAssetPathStatus FCortexEditorUtils::FindAssetObject(
	const FString& InPath,
	UClass* AssetClass,
	UObject*& OutObject,
	FString& OutResolvedObjectPath)
{
	OutObject = nullptr;
	OutResolvedObjectPath.Reset();

	if (AssetClass == nullptr)
	{
		return EAssetPathStatus::InvalidPackage;
	}

	const FString ObjectPath = ResolveAssetObjectPath(InPath);
	if (ObjectPath.IsEmpty())
	{
		return EAssetPathStatus::Empty;
	}

	const FString PackagePath = FPackageName::ObjectPathToPackageName(ObjectPath);
	if (PackagePath.IsEmpty())
	{
		return EAssetPathStatus::InvalidPackage;
	}

	UPackage* Package = FindPackage(nullptr, *PackagePath);
	if (Package == nullptr)
	{
		if (!FPackageName::DoesPackageExist(PackagePath))
		{
			return EAssetPathStatus::PackageNotFound;
		}
		Package = LoadPackage(nullptr, *PackagePath, LOAD_None);
		if (Package == nullptr)
		{
			return EAssetPathStatus::PackageNotFound;
		}
	}

	const int32 LastSlash = ObjectPath.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	const bool bHasObjectName = LastSlash != INDEX_NONE && ObjectPath.Mid(LastSlash + 1).Contains(TEXT("."));
	const FString ObjectName = bHasObjectName
		? FPackageName::ObjectPathToObjectName(ObjectPath)
		: FPackageName::GetShortName(PackagePath);

	UObject* Exact = FindObject<UObject>(Package, *ObjectName);
	if (Exact == nullptr)
	{
		return EAssetPathStatus::ObjectNotFound;
	}

	if (Exact->IsA(AssetClass))
	{
		OutObject = Exact;
		OutResolvedObjectPath = ObjectPath;
		return EAssetPathStatus::Found;
	}

	if (Exact->IsA<UObjectRedirector>())
	{
		// The literal object exists, so the load cannot warn; StaticLoadObject follows the redirector
		// only when its destination is an AssetClass.
		UObject* Redirected = StaticLoadObject(AssetClass, nullptr, *ObjectPath, FStringView(), LOAD_NoWarn);
		if (Redirected != nullptr)
		{
			OutObject = Redirected;
			OutResolvedObjectPath = ObjectPath;
			return EAssetPathStatus::Found;
		}
	}

	return EAssetPathStatus::WrongClass;
}

bool FCortexEditorUtils::IsWritableMountedContentPath(const FString& InPath, FString& OutError)
{
	OutError.Reset();

	const FString Path = NormalizeMountedContentPath(InPath);
	if (Path.IsEmpty())
	{
		OutError = TEXT("Mounted content path is empty.");
		return false;
	}

	if (!ValidateMountedContentPathForWrite(InPath, Path, OutError))
	{
		return false;
	}

	const FString Root = NormalizeMountRoot(Path);
	if (Root.IsEmpty())
	{
		OutError = FString::Printf(TEXT("Mounted content path '%s' does not name a content root."), *Path);
		return false;
	}

	const TArray<FString> WritableRoots = GetWritableMountedContentRoots();
	if (WritableRoots.Contains(Root))
	{
		return true;
	}

	OutError = FString::Printf(
		TEXT("Mounted content root '%s' is not writable. Writable roots: %s"),
		*Root,
		*FString::Join(WritableRoots, TEXT(", ")));
	return false;
}

bool FCortexEditorUtils::ValidateNewAssetPackageName(const FString& PackageName, FString& OutFilename, FString& OutError)
{
	OutFilename.Reset();

	FText Reason;
	if (!FPackageName::IsValidLongPackageName(PackageName, false, &Reason))
	{
		OutError = FString::Printf(TEXT("Invalid asset package path '%s': %s"), *PackageName, *Reason.ToString());
		return false;
	}

	if (!IsWritableMountedContentPath(PackageName, OutError))
	{
		return false;
	}

	if (!FPackageName::TryConvertLongPackageNameToFilename(PackageName, OutFilename, FPackageName::GetAssetPackageExtension()))
	{
		OutError = FString::Printf(TEXT("Asset package path '%s' does not map to a content directory."), *PackageName);
		return false;
	}

	return true;
}

TArray<FString> FCortexEditorUtils::GetWritableMountedContentRoots()
{
	TArray<FString> Roots;
	Roots.Add(TEXT("/Game"));

	for (const TSharedRef<IPlugin>& Plugin : IPluginManager::Get().GetEnabledPluginsWithContent())
	{
		if (!Plugin->CanContainContent() || !IsProjectContentPlugin(Plugin))
		{
			continue;
		}

		const FString Root = NormalizeMountRoot(Plugin->GetMountedAssetPath());
		if (!Root.IsEmpty())
		{
			Roots.AddUnique(Root);
		}
	}

#if WITH_DEV_AUTOMATION_TESTS
	for (const FString& Root : GetTestWritableContentRoots())
	{
		Roots.AddUnique(Root);
	}
#endif

	return Roots;
}

TArray<FString> FCortexEditorUtils::DeleteLoadedAssets(const TArray<UObject*>& Assets)
{
	TArray<FString> Errors;
	Errors.Init(FString(), Assets.Num());
	if (Assets.Num() == 0)
	{
		return Errors;
	}

	TArray<FString> PackageFilenames;
	PackageFilenames.Reserve(Assets.Num());
	TArray<TWeakObjectPtr<UObject>> WeakAssets;
	WeakAssets.Reserve(Assets.Num());
	TArray<UObject*> ObjectsToDelete;
	ObjectsToDelete.Reserve(Assets.Num());

	// One guard object per package keeps the package non-empty while ForceDeleteObjects runs, so a
	// queued file watcher event cannot report the package as deleted but modified on disk. The guards
	// are held weakly because ForceDeleteObjects may run a garbage collection (blueprint instances)
	// that can free them together with their package.
	TMap<UPackage*, TWeakObjectPtr<UTextBuffer>> DeleteGuards;

	for (int32 Index = 0; Index < Assets.Num(); ++Index)
	{
		UObject* Asset = Assets[Index];
		WeakAssets.Add(Asset);
		PackageFilenames.Add(FString());

		if (Asset == nullptr)
		{
			Errors[Index] = TEXT("Cannot delete a null asset.");
			continue;
		}

		UPackage* Package = Asset->GetOutermost();
		if (Package == nullptr)
		{
			Errors[Index] = FString::Printf(
				TEXT("Cannot delete asset '%s' without a package."),
				*GetPathNameSafe(Asset));
			continue;
		}

		PackageFilenames[Index] = FPackageName::LongPackageNameToFilename(
			Package->GetName(),
			FPackageName::GetAssetPackageExtension());

		if (!DeleteGuards.Contains(Package))
		{
			DeleteGuards.Add(
				Package,
				NewObject<UTextBuffer>(Package, TEXT("__CortexDeleteGuard__"), RF_Public));
		}

		ObjectsToDelete.Add(Asset);
	}

	if (ObjectsToDelete.Num() > 0)
	{
		// ForceDeleteObjects resets the transaction buffer internally when undo references exist, so
		// wrapping it in an FScopedTransaction would only emit a warning.
		ObjectTools::ForceDeleteObjects(ObjectsToDelete, false);
	}

	for (const TPair<UPackage*, TWeakObjectPtr<UTextBuffer>>& DeleteGuard : DeleteGuards)
	{
		if (UTextBuffer* GuardObject = DeleteGuard.Value.Get())
		{
			GuardObject->ClearFlags(RF_Public | RF_Standalone);
		}
	}

	for (int32 Index = 0; Index < Assets.Num(); ++Index)
	{
		if (!Errors[Index].IsEmpty())
		{
			continue;
		}

		// ObjectTools::DeleteSingleObject clears RF_Standalone | RF_Public, so a surviving asset is
		// the one signal that the editor refused this entry while still deleting the others.
		const UObject* SurvivingAsset = WeakAssets[Index].Get();
		if (SurvivingAsset != nullptr && SurvivingAsset->HasAnyFlags(RF_Public))
		{
			Errors[Index] = FString::Printf(
				TEXT("The editor refused to delete asset '%s'; it is still loaded and its file was kept."),
				*GetPathNameSafe(Assets[Index]));
			continue;
		}

		if (!PackageFilenames[Index].IsEmpty() && !TryRemovePackageFile(PackageFilenames[Index]))
		{
			Errors[Index] = FString::Printf(
				TEXT("Failed to remove asset package file: %s"),
				*PackageFilenames[Index]);
		}
	}

	return Errors;
}

TArray<FString> FCortexEditorUtils::GetExternalReferencers(const TArray<FName>& PackageNames)
{
	TArray<FString> ExternalReferencers;
	if (PackageNames.Num() == 0)
	{
		return ExternalReferencers;
	}

	const TSet<FName> PackageSet(PackageNames);
	IAssetRegistry& AssetRegistry =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();

	for (const FName& PackageName : PackageNames)
	{
		if (PackageName.IsNone())
		{
			continue;
		}

		TArray<FName> Referencers;
		// Package category only: the default All also reports AssetManager management edges, whose
		// managers are not packages (primary asset ids where PackageName is empty, or a label package
		// that manages others) and must never block deleting an asset.
		AssetRegistry.GetReferencers(
			PackageName,
			Referencers,
			UE::AssetRegistry::EDependencyCategory::Package);

		for (const FName& Referencer : Referencers)
		{
			if (PackageSet.Contains(Referencer))
			{
				continue;
			}

			ExternalReferencers.AddUnique(Referencer.ToString());
		}
	}

	for (const FName& Referencer : GetUnsavedReferencers(PackageNames))
	{
		ExternalReferencers.AddUnique(Referencer.ToString());
	}

	ExternalReferencers.Sort();
	return ExternalReferencers;
}

TArray<FName> FCortexEditorUtils::GetUnsavedReferencers(const TArray<FName>& PackageNames)
{
	const TSet<FName> Targets(PackageNames);
	TArray<FName> Referencers;
	FPackageReferenceArchive Archive(Targets);

	for (TObjectIterator<UPackage> It; It; ++It)
	{
		UPackage* Package = *It;
		if (!Package->IsDirty() || Package == GetTransientPackage() || Targets.Contains(Package->GetFName())
			|| Package->HasAnyFlags(RF_Transient) || Package->HasAnyPackageFlags(PKG_CompiledIn | PKG_PlayInEditor))
		{
			continue;
		}

		// Collected first: serializing may create objects, which the object hash iteration forbids.
		TArray<UObject*> Objects;
		GetObjectsWithPackage(Package, Objects);
		for (UObject* Object : Objects)
		{
			// An external package of a target (a map's actor packages) is part of the target itself.
			if (IsValid(Object) && !Object->HasAnyFlags(RF_Transient)
				&& !Targets.Contains(Object->GetOutermost()->GetFName()) && Archive.References(Object))
			{
				Referencers.Add(Package->GetFName());
				break;
			}
		}
	}

	Referencers.Sort(FNameLexicalLess());
	return Referencers;
}

bool FCortexEditorUtils::CheckAssetDeletable(
	const FString& AssetPath, const UObject* Asset, const bool bForce, FCortexCommandResult& OutError)
{
	check(Asset);

	// Loading follows a redirector, so the loaded asset can live in another package than the requested one.
	const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);

	// Before the force check: force overrides references, not the writable content roots.
	FString MountError;
	if (!IsWritableMountedContentPath(PackageName, MountError))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, MountError);
		return false;
	}

	const FString LoadedPackageName = Asset->GetOutermost()->GetName();
	if (!LoadedPackageName.Equals(PackageName, ESearchCase::IgnoreCase))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("'%s' is a redirector to '%s'. Delete the destination by its own path."),
				*PackageName, *LoadedPackageName));
		return false;
	}

	if (bForce)
	{
		return true;
	}

	const TArray<FString> Referencers = GetExternalReferencers({FName(*PackageName)});
	if (Referencers.Num() == 0)
	{
		return true;
	}

	TArray<TSharedPtr<FJsonValue>> Values;
	Values.Reserve(Referencers.Num());
	for (const FString& Referencer : Referencers)
	{
		Values.Add(MakeShared<FJsonValueString>(Referencer));
	}
	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetArrayField(TEXT("referencers"), Values);

	OutError = FCortexCommandRouter::Error(
		CortexErrorCodes::HasReferences,
		FString::Printf(TEXT("Asset '%s' is referenced by %d package(s). Use force=true to delete anyway."),
			*AssetPath, Referencers.Num()),
		Details);
	return false;
}

#if WITH_DEV_AUTOMATION_TESTS
void FCortexEditorUtils::AddTestWritableContentRoot(const FString& InRoot)
{
	const FString Root = NormalizeMountRoot(InRoot);
	if (!Root.IsEmpty())
	{
		GetTestWritableContentRoots().AddUnique(Root);
	}
}

void FCortexEditorUtils::RemoveTestWritableContentRoot(const FString& InRoot)
{
	const FString Root = NormalizeMountRoot(InRoot);
	if (!Root.IsEmpty())
	{
		GetTestWritableContentRoots().Remove(Root);
	}
}
#endif

FString FCortexEditorUtils::FindRedirectorDestinationPath(const FString& AssetPath)
{
	// The same resolution the asset loaders apply, so a project-relative or generated-class (_C) request
	// is recognized. A _C request may load the package, which the read it describes already has.
	const FString NormalizedPath = ResolveAssetObjectPath(AssetPath);
	const FString ObjectPath = FPackageName::ExportTextPathToObjectPath(
		NormalizedPath.IsEmpty() ? AssetPath : NormalizedPath);
	const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
	// A package-only path has no object delimiter; UE's load retry uses the package short name as the object name.
	const FString ObjectName = ObjectPath.Contains(TEXT(".")) || ObjectPath.Contains(TEXT(":"))
		? FPackageName::ObjectPathToObjectName(ObjectPath)
		: FPackageName::GetShortName(PackageName);
	if (!FPackageName::IsValidLongPackageName(PackageName) || ObjectName.IsEmpty())
	{
		return FString();
	}

	if (const UPackage* Package = FindPackage(nullptr, *PackageName))
	{
		if (const UObject* Object = StaticFindObjectFast(UObject::StaticClass(), const_cast<UPackage*>(Package), FName(*ObjectName)))
		{
			const UObjectRedirector* Redirector = Cast<UObjectRedirector>(Object);
			return Redirector && Redirector->DestinationObject ? Redirector->DestinationObject->GetPathName() : FString();
		}
	}

	IAssetRegistry* AssetRegistry = IAssetRegistry::Get();
	if (AssetRegistry == nullptr)
	{
		return FString();
	}
	TArray<FAssetData> Assets;
	AssetRegistry->GetAssetsByPackageName(FName(*PackageName), Assets, /*bIncludeOnlyOnDiskAssets=*/true, /*bSkipARFilteredAssets=*/false);
	for (const FAssetData& Asset : Assets)
	{
		if (!Asset.IsValid() || Asset.AssetName.ToString() != ObjectName)
		{
			continue;
		}
		if (Asset.AssetClassPath != UObjectRedirector::StaticClass()->GetClassPathName())
		{
			return FString();
		}
		const FAssetTagValueRef DestinationTag = Asset.TagsAndValues.FindTag(TEXT("DestinationObject"));
		return DestinationTag.IsSet()
			? FPackageName::ExportTextPathToObjectPath(DestinationTag.AsString())
			: FString();
	}
	return FString();
}

void FCortexEditorUtils::AddRedirectorProvenance(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& Result)
{
	if (!Params.IsValid() || !Result.bSuccess || !Result.Data.IsValid())
	{
		return;
	}
	const TPair<const TCHAR*, const TCHAR*> PathFields[] = {
		{ TEXT("asset_path"), TEXT("resolved_from_redirector") },
		{ TEXT("blueprint_path"), TEXT("resolved_from_redirector") },
		{ TEXT("source_path"), TEXT("source_resolved_from_redirector") },
		{ TEXT("target_path"), TEXT("target_resolved_from_redirector") },
	};
	for (const TPair<const TCHAR*, const TCHAR*>& PathField : PathFields)
	{
		// blueprint_path is the alternate the commands ignore when asset_path is present.
		if (FCString::Strcmp(PathField.Key, TEXT("blueprint_path")) == 0 && Params->HasTypedField<EJson::String>(TEXT("asset_path")))
		{
			continue;
		}
		FString Path;
		if (Params->TryGetStringField(PathField.Key, Path) && !Path.IsEmpty())
		{
			const FString Destination = FindRedirectorDestinationPath(Path);
			if (!Destination.IsEmpty())
			{
				Result.Data->SetStringField(PathField.Value, Destination);
			}
		}
	}
}
