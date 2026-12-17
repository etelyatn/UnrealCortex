#include "CortexRedirectorOps.h"

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/DataTable.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#include "ObjectTools.h"
#include "ScopedTransaction.h"
#include "UObject/AssetRegistryTagsContext.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/Package.h"
#include "UObject/ReferencerFinder.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr int32 SoftScanMaxDepth = 24;

	struct FRedirectorCandidate
	{
		FString ObjectPath;
		FString PackageName;
		FAssetData SourceData;
		TWeakObjectPtr<UObjectRedirector> Redirector;
	};

	bool ReadStrictBool(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		const bool DefaultValue,
		bool& OutValue,
		FCortexCommandResult& OutError)
	{
		OutValue = DefaultValue;
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}
		const TSharedPtr<FJsonValue> Value = Params->TryGetField(Field);
		bool bParsed = false;
		if (!Value.IsValid() || Value->Type != EJson::Boolean || !Value->TryGetBool(bParsed))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("'%s' must be a boolean"), Field));
			return false;
		}
		OutValue = bParsed;
		return true;
	}

	void CollectMatchingSoftTargets(
		const FProperty* Property,
		const void* ValuePtr,
		const TMap<FString, int32>& CandidateByObjectPath,
		const TMap<FString, TArray<int32>>& CandidatesByPackage,
		TArray<int32>& OutCandidates,
		int32 Depth = 0);

	void CollectMatchingSoftTargetsElement(
		const FProperty* Property,
		const void* ValuePtr,
		const TMap<FString, int32>& CandidateByObjectPath,
		const TMap<FString, TArray<int32>>& CandidatesByPackage,
		TArray<int32>& OutCandidates,
		int32 Depth);

	void MatchSoftPath(
		const FSoftObjectPath& SoftPath,
		const TMap<FString, int32>& CandidateByObjectPath,
		const TMap<FString, TArray<int32>>& CandidatesByPackage,
		TArray<int32>& OutCandidates)
	{
		if (SoftPath.IsNull())
		{
			return;
		}
		const FString FullPath = SoftPath.ToString();
		if (const int32* CandidateIndex = CandidateByObjectPath.Find(FullPath))
		{
			OutCandidates.AddUnique(*CandidateIndex);
		}
		const FString LongPackageName = SoftPath.GetLongPackageName();
		if (const TArray<int32>* Candidates = CandidatesByPackage.Find(LongPackageName))
		{
			for (const int32 CandidateIndex : *Candidates)
			{
				OutCandidates.AddUnique(CandidateIndex);
			}
		}
	}

	void CollectMatchingSoftTargets(
		const FProperty* Property,
		const void* ValuePtr,
		const TMap<FString, int32>& CandidateByObjectPath,
		const TMap<FString, TArray<int32>>& CandidatesByPackage,
		TArray<int32>& OutCandidates,
		const int32 Depth)
	{
		if (Property == nullptr || ValuePtr == nullptr || Depth > SoftScanMaxDepth)
		{
			return;
		}
		const int32 Dim = FMath::Max(1, Property->ArrayDim);
		if (Dim > 1)
		{
			const int32 ElementSize = Property->GetElementSize();
			const uint8* Base = static_cast<const uint8*>(ValuePtr);
			for (int32 Index = 0; Index < Dim; ++Index)
			{
				CollectMatchingSoftTargetsElement(
					Property,
					Base + static_cast<size_t>(Index) * ElementSize,
					CandidateByObjectPath,
					CandidatesByPackage,
					OutCandidates,
					Depth);
			}
			return;
		}
		CollectMatchingSoftTargetsElement(
			Property, ValuePtr, CandidateByObjectPath, CandidatesByPackage, OutCandidates, Depth);
	}

	void CollectMatchingSoftTargetsElement(
		const FProperty* Property,
		const void* ValuePtr,
		const TMap<FString, int32>& CandidateByObjectPath,
		const TMap<FString, TArray<int32>>& CandidatesByPackage,
		TArray<int32>& OutCandidates,
		const int32 Depth)
	{
		if (const FSoftObjectProperty* SoftObjectProperty = CastField<FSoftObjectProperty>(Property))
		{
			// FSoftClassProperty derives from FSoftObjectProperty.
			const FSoftObjectPtr& SoftPtr = SoftObjectProperty->GetPropertyValue(ValuePtr);
			MatchSoftPath(SoftPtr.ToSoftObjectPath(), CandidateByObjectPath, CandidatesByPackage, OutCandidates);
			return;
		}

		if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			if (StructProperty->Struct == TBaseStructure<FSoftObjectPath>::Get())
			{
				MatchSoftPath(*static_cast<const FSoftObjectPath*>(ValuePtr), CandidateByObjectPath, CandidatesByPackage, OutCandidates);
				return;
			}
			for (TFieldIterator<FProperty> It(StructProperty->Struct, EFieldIteratorFlags::IncludeSuper); It; ++It)
			{
				CollectMatchingSoftTargets(
					*It,
					It->ContainerPtrToValuePtr<void>(ValuePtr),
					CandidateByObjectPath,
					CandidatesByPackage,
					OutCandidates,
					Depth + 1);
			}
			return;
		}

		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			FScriptArrayHelper Helper(ArrayProperty, ValuePtr);
			for (int32 Index = 0; Index < Helper.Num(); ++Index)
			{
				CollectMatchingSoftTargets(
					ArrayProperty->Inner,
					Helper.GetRawPtr(Index),
					CandidateByObjectPath,
					CandidatesByPackage,
					OutCandidates,
					Depth + 1);
			}
			return;
		}

		if (const FSetProperty* SetProperty = CastField<FSetProperty>(Property))
		{
			FScriptSetHelper Helper(SetProperty, ValuePtr);
			for (int32 SparseIndex = 0; SparseIndex < Helper.GetMaxIndex(); ++SparseIndex)
			{
				if (!Helper.IsValidIndex(SparseIndex))
				{
					continue;
				}
				CollectMatchingSoftTargets(
					SetProperty->ElementProp,
					Helper.GetElementPtr(SparseIndex),
					CandidateByObjectPath,
					CandidatesByPackage,
					OutCandidates,
					Depth + 1);
			}
			return;
		}

		if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
		{
			FScriptMapHelper Helper(MapProperty, ValuePtr);
			for (int32 SparseIndex = 0; SparseIndex < Helper.GetMaxIndex(); ++SparseIndex)
			{
				if (!Helper.IsValidIndex(SparseIndex))
				{
					continue;
				}
				CollectMatchingSoftTargets(
					MapProperty->KeyProp,
					Helper.GetKeyPtr(SparseIndex),
					CandidateByObjectPath,
					CandidatesByPackage,
					OutCandidates,
					Depth + 1);
				CollectMatchingSoftTargets(
					MapProperty->ValueProp,
					Helper.GetValuePtr(SparseIndex),
					CandidateByObjectPath,
					CandidatesByPackage,
					OutCandidates,
					Depth + 1);
			}
		}
	}

	void CollectSoftTargetsInObject(
		const UObject* Object,
		const TMap<FString, int32>& CandidateByObjectPath,
		const TMap<FString, TArray<int32>>& CandidatesByPackage,
		TArray<int32>& OutCandidates)
	{
		if (Object == nullptr)
		{
			return;
		}
		for (TFieldIterator<FProperty> It(Object->GetClass(), EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			CollectMatchingSoftTargets(
				*It,
				It->ContainerPtrToValuePtr<void>(Object),
				CandidateByObjectPath,
				CandidatesByPackage,
				OutCandidates,
				0);
		}
		if (const UDataTable* DataTable = Cast<UDataTable>(Object))
		{
			const UScriptStruct* RowStruct = DataTable->GetRowStruct();
			if (RowStruct != nullptr)
			{
				for (const TPair<FName, uint8*>& RowPair : DataTable->GetRowMap())
				{
					if (RowPair.Value == nullptr)
					{
						continue;
					}
					for (TFieldIterator<FProperty> RowIt(RowStruct, EFieldIteratorFlags::IncludeSuper); RowIt; ++RowIt)
					{
						CollectMatchingSoftTargets(
							*RowIt,
							RowIt->ContainerPtrToValuePtr<void>(RowPair.Value),
							CandidateByObjectPath,
							CandidatesByPackage,
							OutCandidates,
							0);
					}
				}
			}
		}
	}

	TArray<TSharedPtr<FJsonValue>> ToStringArray(const TArray<FString>& Values)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		Out.Reserve(Values.Num());
		for (const FString& Value : Values)
		{
			Out.Add(MakeShared<FJsonValueString>(Value));
		}
		return Out;
	}

	TArray<FString> SortedKeys(const TSet<FString>& Values)
	{
		TArray<FString> Out = Values.Array();
		Out.Sort([](const FString& A, const FString& B)
		{
			return A.Compare(B, ESearchCase::CaseSensitive) < 0;
		});
		return Out;
	}

	FCortexCommandResult BuildResponse(
		const FString& Path,
		const bool bRecursive,
		const bool bDryRun,
		const int32 FoundCount,
		const int32 FixedCount,
		const int32 UnreferencedCount,
		const int32 ReferencedCount,
		const TArray<FString>& ReferencerPackages,
		const TArray<FString>& DeletedPackages,
		const TArray<FString>& SavedPackages,
		const TArray<FString>& RetainedPackages)
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("path"), Path);
		Data->SetBoolField(TEXT("recursive"), bRecursive);
		Data->SetBoolField(TEXT("dry_run"), bDryRun);
		Data->SetNumberField(TEXT("redirectors_found"), FoundCount);
		Data->SetNumberField(TEXT("redirectors_fixed"), FixedCount);
		Data->SetNumberField(TEXT("unreferenced_redirectors"), UnreferencedCount);
		Data->SetNumberField(TEXT("referenced_redirectors"), ReferencedCount);
		Data->SetArrayField(TEXT("referencer_packages"), ToStringArray(ReferencerPackages));
		Data->SetArrayField(TEXT("deleted_packages"), ToStringArray(DeletedPackages));
		Data->SetArrayField(TEXT("saved_packages"), ToStringArray(SavedPackages));
		Data->SetArrayField(TEXT("retained_packages"), ToStringArray(RetainedPackages));
		return FCortexCommandRouter::Success(Data);
	}
}

FCortexCommandResult FCortexRedirectorOps::FixupRedirectors(const TSharedPtr<FJsonObject>& Params)
{
	if (!Params.IsValid())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params object"));
	}

	FString Path;
	if (!Params->TryGetStringField(TEXT("path"), Path) || Path.IsEmpty())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required param: path"));
	}

	bool bRecursive = true;
	FCortexCommandResult BoolError;
	if (!ReadStrictBool(Params, TEXT("recursive"), true, bRecursive, BoolError))
	{
		return BoolError;
	}
	bool bDryRun = false;
	if (!ReadStrictBool(Params, TEXT("dry_run"), false, bDryRun, BoolError))
	{
		return BoolError;
	}

	Path = FCortexEditorUtils::NormalizeMountedContentPath(Path);
	FString ValidationError;
	if (!FCortexEditorUtils::IsWritableMountedContentPath(Path, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
	}

	FAssetRegistryModule& AssetRegistryModule =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	IAssetRegistry& Registry = AssetRegistryModule.Get();
	if (Registry.IsGathering())
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("path"), Path);
		Details->SetBoolField(TEXT("recursive"), bRecursive);
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotReady,
			TEXT("Asset Registry is still gathering assets; retry fixup_redirectors after discovery completes"),
			Details);
	}

	FARFilter Filter;
	Filter.ClassPaths.Add(UObjectRedirector::StaticClass()->GetClassPathName());
	Filter.PackagePaths.Add(FName(*Path));
	Filter.bRecursivePaths = bRecursive;

	TArray<FAssetData> RedirectorAssets;
	Registry.GetAssets(Filter, RedirectorAssets);

	const auto InScope = [&Path, bRecursive](const FString& PackageName)
	{
		return bRecursive
			? (PackageName == Path || PackageName.StartsWith(Path + TEXT("/")))
			: FPackageName::GetLongPackagePath(PackageName) == Path;
	};

	TMap<FString, FRedirectorCandidate> CandidateMap;
	for (const FAssetData& AssetData : RedirectorAssets)
	{
		const FString ObjectPath = AssetData.GetObjectPathString();
		if (ObjectPath.IsEmpty() || CandidateMap.Contains(ObjectPath))
		{
			continue;
		}
		FRedirectorCandidate Candidate;
		Candidate.ObjectPath = ObjectPath;
		Candidate.PackageName = AssetData.PackageName.ToString();
		Candidate.SourceData = AssetData;
		Candidate.Redirector = FindObject<UObjectRedirector>(nullptr, *ObjectPath);
		CandidateMap.Add(ObjectPath, MoveTemp(Candidate));
	}

	for (TObjectIterator<UObjectRedirector> It; It; ++It)
	{
		UObjectRedirector* Redirector = *It;
		if (!IsValid(Redirector) || Redirector->HasAnyFlags(RF_Transient | RF_ClassDefaultObject))
		{
			continue;
		}
		const FString PackageName = Redirector->GetOutermost() ? Redirector->GetOutermost()->GetName() : FString();
		const FString ObjectPath = Redirector->GetPathName();
		if (PackageName.IsEmpty() || ObjectPath.IsEmpty() || CandidateMap.Contains(ObjectPath) || !InScope(PackageName))
		{
			continue;
		}
		FRedirectorCandidate Candidate;
		Candidate.ObjectPath = ObjectPath;
		Candidate.PackageName = PackageName;
		Candidate.SourceData = FAssetData(Redirector, FAssetData::ECreationFlags::None, EAssetRegistryTagsCaller::AssetRegistryQuery);
		Candidate.Redirector = Redirector;
		CandidateMap.Add(ObjectPath, MoveTemp(Candidate));
	}

	TArray<FString> SortedPaths;
	CandidateMap.GetKeys(SortedPaths);
	SortedPaths.Sort([](const FString& A, const FString& B)
	{
		return A.Compare(B, ESearchCase::CaseSensitive) < 0;
	});
	TArray<FRedirectorCandidate> Candidates;
	Candidates.Reserve(SortedPaths.Num());
	for (const FString& ObjectPath : SortedPaths)
	{
		Candidates.Add(CandidateMap[ObjectPath]);
	}

	const int32 FoundCount = Candidates.Num();
	if (FoundCount == 0)
	{
		return BuildResponse(Path, bRecursive, bDryRun, 0, 0, 0, 0, {}, {}, {}, {});
	}

	// For a real call, resolve every redirector object before live reference scanning; dry_run never loads
	// registry-only redirectors.
	if (!bDryRun)
	{
		for (FRedirectorCandidate& Candidate : Candidates)
		{
			if (UObjectRedirector* Resident = Candidate.Redirector.Get())
			{
				continue;
			}
			if (UObjectRedirector* Loaded = Cast<UObjectRedirector>(Candidate.SourceData.GetAsset()))
			{
				Candidate.Redirector = Loaded;
			}
		}
	}

	TMap<FString, int32> CandidateByObjectPath;
	TMap<FString, TArray<int32>> CandidatesByPackage;
	for (int32 Index = 0; Index < Candidates.Num(); ++Index)
	{
		CandidateByObjectPath.Add(Candidates[Index].ObjectPath, Index);
		CandidatesByPackage.FindOrAdd(Candidates[Index].PackageName).Add(Index);
	}

	TArray<TSet<FString>> ReferencerSets;
	ReferencerSets.SetNum(Candidates.Num());
	const FString TransientPackageName = GetTransientPackage()->GetName();

	// On-disk referencers (package category, matching AssetTools).
	for (int32 Index = 0; Index < Candidates.Num(); ++Index)
	{
		TArray<FName> DiskReferencers;
		Registry.GetReferencers(FName(*Candidates[Index].PackageName), DiskReferencers, UE::AssetRegistry::EDependencyCategory::Package);
		for (const FName& Referencer : DiskReferencers)
		{
			const FString ReferencePackage = Referencer.ToString();
			if (!ReferencePackage.IsEmpty() && ReferencePackage != Candidates[Index].PackageName && !ReferencePackage.StartsWith(TEXT("/Script/")))
			{
				ReferencerSets[Index].Add(ReferencePackage);
			}
		}
	}

	// Live hard/weak-object referencers for resident redirectors.
	for (int32 Index = 0; Index < Candidates.Num(); ++Index)
	{
		UObjectRedirector* Redirector = Candidates[Index].Redirector.Get();
		if (Redirector == nullptr)
		{
			continue;
		}
		TSet<UObject*> Ignore;
		Ignore.Add(Redirector);
		if (Redirector->GetOutermost() != nullptr)
		{
			Ignore.Add(Redirector->GetOutermost());
		}
		const TArray<UObject*> Referencers = FReferencerFinder::GetAllReferencers(
			TArray<UObject*>{ Redirector },
			&Ignore,
			EReferencerFinderFlags::SkipInnerReferences);
		for (UObject* Referencer : Referencers)
		{
			if (Referencer == nullptr || Referencer == Redirector)
			{
				continue;
			}
			UPackage* ReferencePackage = Referencer->GetOutermost();
			if (ReferencePackage == nullptr)
			{
				continue;
			}
			const FString ReferencePackageName = ReferencePackage->GetName();
			if (ReferencePackageName == Candidates[Index].PackageName
				|| ReferencePackageName.StartsWith(TEXT("/Script/"))
				|| ReferencePackageName == TransientPackageName)
			{
				continue;
			}
			ReferencerSets[Index].Add(ReferencePackageName);
		}
	}

	// Live soft-path referencers in loaded objects, including serializable CDOs, owned subobjects,
	// and unreflected DataTable rows. IsAsset() alone misses unsaved CDO defaults and subobjects.
	// TObjectIterator defaults to excluding RF_ClassDefaultObject, so request RF_NoFlags.
	for (TObjectIterator<UObject> It(RF_NoFlags); It; ++It)
	{
		UObject* Object = *It;
		if (!IsValid(Object) || Object->HasAnyFlags(RF_Transient) || Object->IsA<UPackage>())
		{
			continue;
		}
		UPackage* ObjectPackage = Object->GetOutermost();
		if (ObjectPackage == nullptr)
		{
			continue;
		}
		const FString ObjectPackageName = ObjectPackage->GetName();
		if (ObjectPackageName.IsEmpty()
			|| ObjectPackageName.StartsWith(TEXT("/Script/"))
			|| ObjectPackageName == TransientPackageName
			|| CandidatesByPackage.Contains(ObjectPackageName))
		{
			continue;
		}
		TArray<int32> MatchedCandidates;
		CollectSoftTargetsInObject(Object, CandidateByObjectPath, CandidatesByPackage, MatchedCandidates);
		for (const int32 CandidateIndex : MatchedCandidates)
		{
			ReferencerSets[CandidateIndex].Add(ObjectPackageName);
		}
	}

	int32 ReferencedCount = 0;
	TSet<FString> AllReferencerPackages;
	for (int32 Index = 0; Index < Candidates.Num(); ++Index)
	{
		if (ReferencerSets[Index].Num() > 0)
		{
			++ReferencedCount;
			AllReferencerPackages.Append(ReferencerSets[Index]);
		}
	}
	const int32 UnreferencedCount = FoundCount - ReferencedCount;
	const TArray<FString> ReferencerPackages = SortedKeys(AllReferencerPackages);

	if (bDryRun)
	{
		return BuildResponse(Path, bRecursive, true, FoundCount, 0, UnreferencedCount, ReferencedCount, ReferencerPackages, {}, {}, {});
	}

	if (ReferencedCount > 0)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("path"), Path);
		Details->SetBoolField(TEXT("recursive"), bRecursive);
		Details->SetNumberField(TEXT("unreferenced_redirectors"), UnreferencedCount);
		Details->SetNumberField(TEXT("referenced_redirectors"), ReferencedCount);
		Details->SetArrayField(TEXT("referencer_packages"), ToStringArray(ReferencerPackages));
		return FCortexCommandRouter::Error(
			CortexErrorCodes::UnsupportedOperation,
			FString::Printf(
				TEXT("Cannot fix %d referenced redirector(s) headlessly: Unreal's redirector fixup requires the interactive Redirector Update Report dialog. Inspect them with dry_run or core.list_redirectors and fix referenced redirectors in the editor UI."),
				ReferencedCount),
			Details);
	}

	TArray<UObject*> ObjectsToDelete;
	ObjectsToDelete.Reserve(Candidates.Num());
	for (const FRedirectorCandidate& Candidate : Candidates)
	{
		if (UObjectRedirector* Redirector = Candidate.Redirector.Get())
		{
			ObjectsToDelete.Add(Redirector);
		}
	}

	// ForceDeleteObjects expands the list via AddExtraObjectsToDelete and broadcasts OnAssetsCanDelete
	// before showing an uncancellable CannotDelete dialog. Preflight the same expanded set so a veto
	// becomes a structured refusal before any mutation.
	if (ObjectsToDelete.Num() > 0)
	{
		TArray<UObject*> PreflightObjects = ObjectsToDelete;
		ObjectTools::AddExtraObjectsToDelete(PreflightObjects);

		// Validate the file state of the actual expanded delete set too: an OnAddExtraObjectsToDelete
		// addition may be a read-only asset that would trigger the writability dialog inside
		// ForceDeleteObjects.
		TSet<FString> ReadOnlyPackages;
		for (UObject* Object : PreflightObjects)
		{
			if (Object == nullptr || Object->GetOutermost() == nullptr)
			{
				continue;
			}
			const FString PackageName = Object->GetOutermost()->GetName();
			FString PackageFilename;
			if (FPackageName::DoesPackageExist(PackageName, &PackageFilename)
				&& IFileManager::Get().IsReadOnly(*PackageFilename))
			{
				ReadOnlyPackages.Add(PackageName);
			}
		}
		if (ReadOnlyPackages.Num() > 0)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("path"), Path);
			Details->SetBoolField(TEXT("recursive"), bRecursive);
			Details->SetArrayField(TEXT("read_only_packages"), ToStringArray(SortedKeys(ReadOnlyPackages)));
			return FCortexCommandRouter::Error(
				CortexErrorCodes::UnsupportedOperation,
				TEXT("Cannot fix up read-only redirector package files headlessly: make the package files writable or delete them in the editor UI."),
				Details);
		}

		FCanDeleteAssetResult CanDeleteResult;
		FEditorDelegates::OnAssetsCanDelete.Broadcast(PreflightObjects, CanDeleteResult);
		if (!CanDeleteResult.Get())
		{
			TSet<FString> VetoedNames;
			for (UObject* Object : PreflightObjects)
			{
				if (Object != nullptr && Object->GetOutermost() != nullptr)
				{
					VetoedNames.Add(Object->GetOutermost()->GetName());
				}
			}
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("path"), Path);
			Details->SetBoolField(TEXT("recursive"), bRecursive);
			Details->SetArrayField(TEXT("vetoed_packages"), ToStringArray(SortedKeys(VetoedNames)));
			return FCortexCommandRouter::Error(
				CortexErrorCodes::UnsupportedOperation,
				TEXT("Cannot delete redirector packages: the editor's asset-delete validation vetoed deletion; nothing was changed"),
				Details);
		}
	}

	TSet<FString> SavedPackageNames;
	FDelegateHandle SavedHandle = UPackage::PackageSavedWithContextEvent.AddLambda(
		[&SavedPackageNames](const FString&, UPackage* Package, FObjectPostSaveContext)
		{
			if (Package != nullptr)
			{
				SavedPackageNames.Add(Package->GetName());
			}
		});

	if (ObjectsToDelete.Num() > 0)
	{
		ObjectTools::ForceDeleteObjects(ObjectsToDelete, false);
	}
	UPackage::PackageSavedWithContextEvent.Remove(SavedHandle);

	TSet<FString> DeletedPackageNames;
	TSet<FString> RetainedPackageNames;
	int32 DeletedRedirectorCount = 0;
	for (const FRedirectorCandidate& Candidate : Candidates)
	{
		const bool bFileExists = FPackageName::DoesPackageExist(Candidate.PackageName);
		const bool bResidentGone = !IsValid(Candidate.Redirector.Get());
		// Report a package as deleted only when both the resident object is gone and the file is
		// actually removed; a failed source-control deletion can unload the object but keep the file.
		if (bResidentGone && !bFileExists)
		{
			++DeletedRedirectorCount;
			DeletedPackageNames.Add(Candidate.PackageName);
		}
		else
		{
			RetainedPackageNames.Add(Candidate.PackageName);
		}
	}
	const TArray<FString> DeletedPackages = SortedKeys(DeletedPackageNames);
	const TArray<FString> SavedPackages = SortedKeys(SavedPackageNames);
	const TArray<FString> RetainedPackages = SortedKeys(RetainedPackageNames);

	return BuildResponse(
		Path,
		bRecursive,
		false,
		FoundCount,
		DeletedRedirectorCount,
		UnreferencedCount,
		ReferencedCount,
		ReferencerPackages,
		DeletedPackages,
		SavedPackages,
		RetainedPackages);
}
