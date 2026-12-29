#include "Operations/CortexSTAssetOps.h"

#include "CortexCommandRouter.h"
#include "CortexSTTypes.h"
#include "CortexStateTreeModule.h"
#include "CortexEditorUtils.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Factories/Factory.h"
#include "Misc/EngineVersionComparison.h"
#if !UE_VERSION_OLDER_THAN(5, 5, 0)
#include "StateTreeFactory.h"
#endif
#include "IAssetTools.h"
#include "Misc/PackageName.h"
#include "Misc/TextBuffer.h"
#include "Modules/ModuleManager.h"
#include "ObjectTools.h"
#include "ScopedTransaction.h"
#include "StateTree.h"
#include "StateTreeEditorData.h"
#include "StateTreeSchema.h"
#include "StateTreeState.h"
#include "UObject/SavePackage.h"

namespace
{
TArray<TSharedPtr<FJsonValue>> MakeReferencerArray(const TArray<FAssetIdentifier>& Referencers)
{
	TArray<TSharedPtr<FJsonValue>> Values;
	Values.Reserve(Referencers.Num());
	for (const FAssetIdentifier& Referencer : Referencers)
	{
		Values.Add(MakeShared<FJsonValueString>(Referencer.ToString()));
	}
	return Values;
}

bool TryDeletePackageFile(const FString& PackageFilename, const int32 MaxAttempts = 20)
{
	for (int32 Attempt = 0; Attempt < MaxAttempts; ++Attempt)
	{
		if (!FPlatformFileManager::Get().GetPlatformFile().FileExists(*PackageFilename))
		{
			return true;
		}

		if (IFileManager::Get().Delete(*PackageFilename, false, false, true))
		{
			return true;
		}

		FPlatformProcess::Sleep(0.01f);
	}

	return !FPlatformFileManager::Get().GetPlatformFile().FileExists(*PackageFilename);
}

UClass* ResolveSchemaClass(const FString& SchemaClassPath)
{
	if (SchemaClassPath.IsEmpty())
	{
		return nullptr;
	}

	const FString ObjectPath = FPackageName::ExportTextPathToObjectPath(SchemaClassPath);
	const FString CanonicalPath = !ObjectPath.IsEmpty() ? ObjectPath : SchemaClassPath;
	if (CanonicalPath.Contains(TEXT(".")))
	{
		const FString CandidatePackageName = FPackageName::ObjectPathToPackageName(CanonicalPath);
		if (CandidatePackageName.StartsWith(TEXT("/Script/")))
		{
			const FString ModuleName = CandidatePackageName.RightChop(8);
			if (ModuleName.IsEmpty() || !FModuleManager::Get().ModuleExists(*ModuleName))
			{
				return nullptr;
			}
		}
	}

	if (UClass* FoundClass = FindObject<UClass>(nullptr, *SchemaClassPath))
	{
		return FoundClass;
	}

	if (UClass* LooseMatch = FindFirstObject<UClass>(*SchemaClassPath, EFindFirstObjectOptions::NativeFirst))
	{
		return LooseMatch;
	}

	if (ObjectPath.IsEmpty() || !ObjectPath.Contains(TEXT(".")))
	{
		return nullptr;
	}

	const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
	const UPackage* ExistingPackage = FindPackage(nullptr, *PackageName);
	const bool bPackageExists = ExistingPackage != nullptr
		|| (!PackageName.IsEmpty()
			&& FPackageName::IsValidLongPackageName(PackageName, true)
			&& FPackageName::DoesPackageExist(PackageName));
	if (!bPackageExists)
	{
		return nullptr;
	}

	if (UClass* LoadedClass = StaticLoadClass(UStateTreeSchema::StaticClass(), nullptr, *SchemaClassPath))
	{
		return LoadedClass;
	}

	if (UClass* FoundObjectPathClass = FindObject<UClass>(nullptr, *ObjectPath))
	{
		return FoundObjectPathClass;
	}

	if (UClass* LoadedObjectPathClass = StaticLoadClass(UStateTreeSchema::StaticClass(), nullptr, *ObjectPath))
	{
		return LoadedObjectPathClass;
	}

	return LoadObject<UClass>(nullptr, *ObjectPath);
}

FCortexCommandResult MakeInvalidSchemaError(
	const FString& SchemaClassPath,
	const FString& Message,
	const TArray<FString>& RejectedFlags = {})
{
	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetStringField(TEXT("schema_class"), SchemaClassPath);
	if (RejectedFlags.Num() > 0)
	{
		TArray<TSharedPtr<FJsonValue>> RejectedFlagValues;
		RejectedFlagValues.Reserve(RejectedFlags.Num());
		for (const FString& RejectedFlag : RejectedFlags)
		{
			RejectedFlagValues.Add(MakeShared<FJsonValueString>(RejectedFlag));
		}
		Details->SetArrayField(TEXT("rejected_flags"), RejectedFlagValues);
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::StateTreeSchemaInvalid,
		Message,
		Details);
}

FCortexCommandResult ValidateSchemaClassForCreation(UClass* SchemaClass, const FString& SchemaClassPath)
{
	if (!SchemaClass)
	{
		return MakeInvalidSchemaError(
			SchemaClassPath,
			FString::Printf(TEXT("StateTree schema class not found: %s"), *SchemaClassPath));
	}

	if (!SchemaClass->IsChildOf(UStateTreeSchema::StaticClass()))
	{
		return MakeInvalidSchemaError(
			SchemaClassPath,
			FString::Printf(TEXT("Class is not a StateTree schema: %s"), *SchemaClassPath));
	}

	TArray<FString> RejectedFlags;
	if (SchemaClass->HasAnyClassFlags(CLASS_Abstract))
	{
		RejectedFlags.Add(TEXT("Abstract"));
	}
	if (SchemaClass->HasAnyClassFlags(CLASS_Deprecated))
	{
		RejectedFlags.Add(TEXT("Deprecated"));
	}
	if (SchemaClass->HasAnyClassFlags(CLASS_NewerVersionExists))
	{
		RejectedFlags.Add(TEXT("NewerVersionExists"));
	}
	if (SchemaClass->HasAnyClassFlags(CLASS_HideDropDown))
	{
		RejectedFlags.Add(TEXT("HideDropdown"));
	}

	if (RejectedFlags.Num() > 0)
	{
		return MakeInvalidSchemaError(
			SchemaClassPath,
			FString::Printf(TEXT("StateTree schema class is not selectable for asset creation: %s"), *SchemaClassPath),
			RejectedFlags);
	}

	return FCortexCommandRouter::Success(MakeShared<FJsonObject>());
}

TSharedPtr<FJsonObject> MakeListEntry(const FAssetData& AssetData)
{
	TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
	Entry->SetStringField(TEXT("name"), AssetData.AssetName.ToString());
	Entry->SetStringField(TEXT("asset_path"), AssetData.GetObjectPathString());
	Entry->SetStringField(TEXT("package_name"), AssetData.PackageName.ToString());
	return Entry;
}
}

FCortexCommandResult FCortexSTAssetOps::ListAssets(const TSharedPtr<FJsonObject>& Params)
{
	FString PathFilter = TEXT("/Game");
	int32 Limit = 1000;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("path_filter"), PathFilter);
		Params->TryGetNumberField(TEXT("limit"), Limit);
	}

	PathFilter = FCortexEditorUtils::NormalizeMountedContentPath(PathFilter);

	Limit = FMath::Max(Limit, 0);

	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();

	FARFilter Filter;
	Filter.ClassPaths.Add(UStateTree::StaticClass()->GetClassPathName());
	Filter.bRecursiveClasses = true;
	if (!PathFilter.IsEmpty())
	{
		Filter.PackagePaths.Add(FName(*PathFilter));
		Filter.bRecursivePaths = true;
	}

	TArray<FAssetData> Assets;
	AssetRegistry.GetAssets(Filter, Assets);
	Assets.Sort([](const FAssetData& A, const FAssetData& B)
	{
		return A.GetObjectPathString() < B.GetObjectPathString();
	});

	TArray<TSharedPtr<FJsonValue>> AssetValues;
	const int32 ResultCount = Limit > 0 ? FMath::Min(Limit, Assets.Num()) : Assets.Num();
	AssetValues.Reserve(ResultCount);
	for (int32 Index = 0; Index < ResultCount; ++Index)
	{
		AssetValues.Add(MakeShared<FJsonValueObject>(MakeListEntry(Assets[Index])));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("assets"), AssetValues);
	Data->SetNumberField(TEXT("count"), AssetValues.Num());
	Data->SetStringField(TEXT("path_filter"), PathFilter);
	return FCortexCommandRouter::Success(Data);
}

bool FCortexSTAssetOps::ResolveCreatableSchema(
	const FString& SchemaClassPath,
	const UStateTreeSchema*& OutSchema,
	FCortexCommandResult& OutError)
{
	UClass* SchemaClass = ResolveSchemaClass(SchemaClassPath);
	const FCortexCommandResult Validation = ValidateSchemaClassForCreation(SchemaClass, SchemaClassPath);
	if (!Validation.bSuccess)
	{
		OutError = Validation;
		return false;
	}
	OutSchema = SchemaClass->GetDefaultObject<UStateTreeSchema>();
	return true;
}

FCortexCommandResult FCortexSTAssetOps::CreateAsset(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FCortexCommandResult Error;
	if (!CortexST::GetRequiredString(Params, TEXT("asset_path"), AssetPath, Error))
	{
		return Error;
	}
	if (CortexST::CheckMutationBlocked(AssetPath, Error))
	{
		return Error;
	}

	FString PackageName;
	if (!CortexST::ValidateWritablePackage(AssetPath, PackageName, Error))
	{
		return Error;
	}

	if (FindPackage(nullptr, *PackageName) || FPackageName::DoesPackageExist(PackageName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::StateTreeAlreadyExists,
			FString::Printf(TEXT("StateTree already exists: %s"), *AssetPath));
	}

	FString SchemaClassPath;
	if (!CortexST::GetRequiredString(Params, TEXT("schema_class"), SchemaClassPath, Error))
	{
		return Error;
	}

	UClass* SchemaClass = ResolveSchemaClass(SchemaClassPath);
	const FCortexCommandResult SchemaValidation = ValidateSchemaClassForCreation(SchemaClass, SchemaClassPath);
	if (!SchemaValidation.bSuccess)
	{
		return SchemaValidation;
	}

	if (CortexST::GetOptionalBool(Params, TEXT("dry_run"), false))
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), CortexST::NormalizeAssetPath(AssetPath));
		Data->SetStringField(TEXT("schema_class"), SchemaClass->GetPathName());
		Data->SetBoolField(TEXT("dry_run"), true);
		return FCortexCommandRouter::Success(Data);
	}

	FString RootName;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("root_name"), RootName);
	}

	const FString NormalizedAssetPath = CortexST::NormalizeAssetPath(AssetPath);
	const FString AssetName = FPackageName::GetShortName(PackageName);
	const FString AssetFolder = FPackageName::GetLongPackagePath(PackageName);

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Create StateTree %s"), *AssetName)));

#if UE_VERSION_OLDER_THAN(5, 5, 0)
	// StateTreeFactory.h is private in 5.4 (the class itself is module-exported):
	// construct via reflection and set the protected StateTreeSchemaClass
	// property directly. FactoryCreateNew honors it the same way SetSchemaClass
	// does on 5.5+.
	UClass* FactoryClass = FindObject<UClass>(nullptr, TEXT("/Script/StateTreeEditorModule.StateTreeFactory"));
	if (FactoryClass == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("StateTreeFactory class not found in StateTreeEditorModule"));
	}
	UFactory* Factory = NewObject<UFactory>(GetTransientPackage(), FactoryClass);
	if (FObjectPropertyBase* SchemaProperty = CastField<FObjectPropertyBase>(FactoryClass->FindPropertyByName(TEXT("StateTreeSchemaClass"))))
	{
		SchemaProperty->SetObjectPropertyValue_InContainer(Factory, SchemaClass);
	}
#else
	UStateTreeFactory* Factory = NewObject<UStateTreeFactory>();
	Factory->SetSchemaClass(SchemaClass);
#endif

	IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
	UObject* CreatedObject = AssetTools.CreateAsset(AssetName, AssetFolder, UStateTree::StaticClass(), Factory);
	UStateTree* StateTree = Cast<UStateTree>(CreatedObject);
	if (!StateTree)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Failed to create StateTree asset: %s"), *AssetPath));
	}

	UStateTreeEditorData* EditorData = Cast<UStateTreeEditorData>(StateTree->EditorData);
	if (!EditorData)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Created StateTree has no editor data: %s"), *AssetPath));
	}

	if (EditorData->SubTrees.IsEmpty())
	{
		if (!RootName.IsEmpty())
		{
			EditorData->AddSubTree(FName(*RootName));
		}
		else
		{
			EditorData->AddRootState();
		}
	}
	else if (!RootName.IsEmpty() && EditorData->SubTrees[0] != nullptr)
	{
		EditorData->SubTrees[0]->Modify();
		EditorData->SubTrees[0]->Name = FName(*RootName);
	}

	StateTree->MarkPackageDirty();

	if (CortexST::GetOptionalBool(Params, TEXT("save"), false))
	{
		FCortexCommandResult SaveResult = SaveAsset(NormalizedAssetPath);
		if (!SaveResult.bSuccess)
		{
			return SaveResult;
		}
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), NormalizedAssetPath);
	Data->SetBoolField(TEXT("created"), true);
	Data->SetObjectField(TEXT("fingerprint"), CortexST::MakeFingerprint(StateTree));

	UE_LOG(LogCortexStateTree, Log, TEXT("Created StateTree: %s"), *NormalizedAssetPath);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexSTAssetOps::DuplicateAsset(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FCortexCommandResult Error;
	if (!CortexST::GetRequiredString(Params, TEXT("asset_path"), AssetPath, Error))
	{
		return Error;
	}
	if (CortexST::CheckMutationBlocked(AssetPath, Error))
	{
		return Error;
	}

	FString NewAssetPath;
	if (!CortexST::GetRequiredString(Params, TEXT("new_asset_path"), NewAssetPath, Error))
	{
		return Error;
	}
	// The destination is a write target too: copying over a quarantined path must not resurrect it.
	if (CortexST::CheckMutationBlocked(NewAssetPath, Error))
	{
		return Error;
	}

	FCortexSTAssetContext SourceContext;
	if (!CortexST::LoadAssetContext(AssetPath, SourceContext, Error))
	{
		return Error;
	}

	FString DestinationPackageName;
	if (!CortexST::ValidateWritablePackage(NewAssetPath, DestinationPackageName, Error))
	{
		return Error;
	}

	if (FindPackage(nullptr, *DestinationPackageName) || FPackageName::DoesPackageExist(DestinationPackageName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::StateTreeAlreadyExists,
			FString::Printf(TEXT("StateTree already exists: %s"), *NewAssetPath));
	}

	const FString NormalizedDestinationPath = CortexST::NormalizeAssetPath(NewAssetPath);
	const FString DestinationName = FPackageName::GetShortName(DestinationPackageName);

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Duplicate StateTree %s"), *DestinationName)));

	UPackage* DestinationPackage = CreatePackage(*DestinationPackageName);
	UStateTree* DuplicatedTree = Cast<UStateTree>(
		StaticDuplicateObject(SourceContext.StateTree, DestinationPackage, FName(*DestinationName)));
	if (!DuplicatedTree)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Failed to duplicate StateTree: %s"), *AssetPath));
	}

	FAssetRegistryModule::AssetCreated(DuplicatedTree);
	DestinationPackage->MarkPackageDirty();

	if (CortexST::GetOptionalBool(Params, TEXT("save"), false))
	{
		FCortexCommandResult SaveResult = SaveAsset(NormalizedDestinationPath);
		if (!SaveResult.bSuccess)
		{
			return SaveResult;
		}
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("source"), SourceContext.AssetPath);
	Data->SetStringField(TEXT("new_asset_path"), NormalizedDestinationPath);
	Data->SetBoolField(TEXT("duplicated"), true);
	Data->SetObjectField(TEXT("fingerprint"), CortexST::MakeFingerprint(DuplicatedTree));

	UE_LOG(LogCortexStateTree, Log, TEXT("Duplicated StateTree: %s -> %s"), *SourceContext.AssetPath, *NormalizedDestinationPath);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexSTAssetOps::DeleteAsset(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FCortexCommandResult Error;
	if (!CortexST::GetRequiredString(Params, TEXT("asset_path"), AssetPath, Error))
	{
		return Error;
	}
	if (CortexST::CheckMutationBlocked(AssetPath, Error))
	{
		return Error;
	}
	// Refused before the load: a delete outside the writable roots must not even dry-run.
	FString WritablePackageName;
	if (!CortexST::ValidateWritablePackage(AssetPath, WritablePackageName, Error))
	{
		return Error;
	}

	FCortexSTAssetContext Context;
	if (!CortexST::LoadAssetContext(AssetPath, Context, Error))
	{
		return Error;
	}
	// Loading follows a redirector. Forced here: references are handled below.
	if (!FCortexEditorUtils::CheckAssetDeletable(Context.AssetPath, Context.StateTree, true, Error))
	{
		return Error;
	}

	const bool bDryRun = CortexST::GetOptionalBool(Params, TEXT("dry_run"), false);
	const bool bForce = CortexST::GetOptionalBool(Params, TEXT("force"), false);

	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	TArray<FAssetIdentifier> Referencers;
	AssetRegistry.GetReferencers(FAssetIdentifier(Context.StateTree->GetOutermost()->GetFName()), Referencers);
	// The dry run reports them too; a forced delete has no use for the scan.
	if (bDryRun || !bForce)
	{
		for (const FName& Referencer : FCortexEditorUtils::GetUnsavedReferencers({Context.StateTree->GetOutermost()->GetFName()}))
		{
			Referencers.AddUnique(FAssetIdentifier(Referencer));
		}
	}

	TSharedPtr<FJsonObject> ReferencerDetails = MakeShared<FJsonObject>();
	ReferencerDetails->SetArrayField(TEXT("referencers"), MakeReferencerArray(Referencers));

	if (bDryRun)
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetBoolField(TEXT("deleted"), false);
		Data->SetBoolField(TEXT("would_delete"), true);
		Data->SetStringField(TEXT("asset_path"), Context.AssetPath);
		Data->SetArrayField(TEXT("referencers"), MakeReferencerArray(Referencers));
		return FCortexCommandRouter::Success(Data);
	}

	if (!CortexST::CheckExpectedFingerprint(Context.StateTree, Params, Error))
	{
		return Error;
	}

	if (Referencers.Num() > 0 && !bForce)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::HasReferences,
			FString::Printf(TEXT("StateTree has %d references. Use force=true to delete anyway."), Referencers.Num()),
			ReferencerDetails);
	}

	UPackage* Package = Context.StateTree->GetOutermost();
	FString PackageFilename = FPackageName::LongPackageNameToFilename(
		Package->GetName(),
		FPackageName::GetAssetPackageExtension());

	UTextBuffer* DeleteGuard = nullptr;
	if (IsValid(Package))
	{
		DeleteGuard = NewObject<UTextBuffer>(Package, TEXT("__CortexDeleteGuard__"), RF_Public);
	}

	TArray<UObject*> ObjectsToDelete;
	ObjectsToDelete.Add(Context.StateTree);
	// ForceDeleteObjects resets the transaction buffer internally when undo references exist.
	// Wrapping it in another FScopedTransaction leaves ActiveCount > 0 during Reset and emits a warning.
	const int32 DeletedCount = ObjectTools::ForceDeleteObjects(ObjectsToDelete, false);

	if (DeleteGuard != nullptr)
	{
		DeleteGuard->ClearFlags(RF_Public | RF_Standalone);
	}

	if (DeletedCount == 0)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Failed to delete StateTree: %s"), *Context.AssetPath),
			ReferencerDetails);
	}

	if (FPlatformFileManager::Get().GetPlatformFile().FileExists(*PackageFilename))
	{
		TryDeletePackageFile(PackageFilename);
	}

	if (FPlatformFileManager::Get().GetPlatformFile().FileExists(*PackageFilename))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Failed to remove StateTree package file: %s"), *PackageFilename),
			ReferencerDetails);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("deleted"), true);
	Data->SetStringField(TEXT("asset_path"), Context.AssetPath);

	UE_LOG(LogCortexStateTree, Log, TEXT("Deleted StateTree: %s"), *Context.AssetPath);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexSTAssetOps::SaveAsset(const FString& AssetPath)
{
	FCortexCommandResult Blocked;
	if (CortexST::CheckMutationBlocked(AssetPath, Blocked))
	{
		return Blocked;
	}

	UStateTree* StateTree = LoadObject<UStateTree>(nullptr, *AssetPath);
	if (!StateTree)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::StateTreeNotFound,
			FString::Printf(TEXT("StateTree not found: %s"), *AssetPath));
	}

	UPackage* Package = StateTree->GetOutermost();
	FString PackageFilename;
	if (!FPackageName::TryConvertLongPackageNameToFilename(
		Package->GetName(),
		PackageFilename,
		FPackageName::GetAssetPackageExtension()))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Failed to resolve StateTree package filename: %s"), *Package->GetName()));
	}

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	// A refused save is the caller's error to report; without SAVE_NoError the engine logs the refusal
	// through the save context, which asserts in a headless automation run.
	SaveArgs.SaveFlags = SAVE_NoError;
	if (!UPackage::SavePackage(Package, StateTree, *PackageFilename, SaveArgs))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SaveFailed,
			FString::Printf(TEXT("Failed to save StateTree: %s"), *AssetPath));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("saved"), true);
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetObjectField(TEXT("fingerprint"), CortexST::MakeFingerprint(StateTree));
	return FCortexCommandRouter::Success(Data);
}
