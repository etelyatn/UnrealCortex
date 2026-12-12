#include "Operations/CortexMaterialFunctionOps.h"

#include "CortexEditorUtils.h"
#include "CortexMaterialModule.h"
#include "Operations/CortexMaterialAssetOps.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "AssetToolsModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Factories/MaterialFunctionFactoryNew.h"
#include "MaterialEditingLibrary.h"
#include "Materials/MaterialExpressionFunctionInput.h"
#include "Materials/MaterialExpressionFunctionOutput.h"
#include "Materials/MaterialExpressionMaterialFunctionCall.h"
#include "Materials/MaterialFunction.h"
#include "Misc/PackageName.h"
#include "ScopedTransaction.h"

namespace
{
	TSharedPtr<FJsonObject> MakeFunctionReferencerDetails(const TArray<FString>& Referencers)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(Referencers.Num());
		for (const FString& Referencer : Referencers)
		{
			Values.Add(MakeShared<FJsonValueString>(Referencer));
		}

		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetArrayField(TEXT("referencers"), Values);
		return Details;
	}

	FString FunctionSignatureTypeName(EFunctionInputType Type)
	{
		if (const UEnum* Enum = StaticEnum<EFunctionInputType>())
		{
			return Enum->GetNameStringByValue(static_cast<int64>(Type));
		}
		return FString::FromInt(static_cast<int32>(Type));
	}

	void AddFunctionSignature(const UMaterialFunction* Function, TSharedPtr<FJsonObject>& Data)
	{
		TArray<FFunctionExpressionInput> Inputs;
		TArray<FFunctionExpressionOutput> Outputs;
		Function->GetInputsAndOutputs(Inputs, Outputs);

		TArray<TSharedPtr<FJsonValue>> InputArray;
		for (const FFunctionExpressionInput& Input : Inputs)
		{
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("id"), Input.ExpressionInputId.ToString(EGuidFormats::DigitsWithHyphens));
			if (Input.ExpressionInput != nullptr)
			{
				Entry->SetStringField(TEXT("name"), Input.ExpressionInput->InputName.ToString());
				Entry->SetStringField(TEXT("type"), FunctionSignatureTypeName(Input.ExpressionInput->InputType));
				Entry->SetNumberField(TEXT("sort_priority"), Input.ExpressionInput->SortPriority);
			}
			InputArray.Add(MakeShared<FJsonValueObject>(Entry));
		}

		TArray<TSharedPtr<FJsonValue>> OutputArray;
		for (const FFunctionExpressionOutput& Output : Outputs)
		{
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("id"), Output.ExpressionOutputId.ToString(EGuidFormats::DigitsWithHyphens));
			if (Output.ExpressionOutput != nullptr)
			{
				Entry->SetStringField(TEXT("name"), Output.ExpressionOutput->OutputName.ToString());
				Entry->SetNumberField(TEXT("sort_priority"), Output.ExpressionOutput->SortPriority);
			}
			OutputArray.Add(MakeShared<FJsonValueObject>(Entry));
		}

		Data->SetArrayField(TEXT("inputs"), InputArray);
		Data->SetArrayField(TEXT("outputs"), OutputArray);
	}

	TArray<TSharedPtr<FJsonValue>> LibraryCategoriesToJson(const UMaterialFunction* Function)
	{
		TArray<TSharedPtr<FJsonValue>> Categories;
		for (const FText& Category : Function->LibraryCategoriesText)
		{
			Categories.Add(MakeShared<FJsonValueString>(Category.ToString()));
		}
		return Categories;
	}
}

UMaterialFunction* FCortexMaterialFunctionOps::LoadFunction(
	const FString& AssetPath,
	FCortexCommandResult& OutError)
{
	const FString PkgName = FPackageName::ObjectPathToPackageName(AssetPath);
	if (!FindPackage(nullptr, *PkgName) && !FPackageName::DoesPackageExist(PkgName))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::MaterialNotFound,
			FString::Printf(TEXT("Material function not found: %s"), *AssetPath));
		return nullptr;
	}

	UObject* LoadedObject = LoadObject<UObject>(nullptr, *AssetPath);
	UMaterialFunction* Function = Cast<UMaterialFunction>(LoadedObject);
	if (Function == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::MaterialNotFound,
			FString::Printf(TEXT("Material function not found: %s"), *AssetPath));
	}
	return Function;
}

FCortexCommandResult FCortexMaterialFunctionOps::CreateFunction(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FString Name;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath)
		|| !Params->TryGetStringField(TEXT("name"), Name))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: asset_path and name"));
	}

	while (AssetPath.EndsWith(TEXT("/")))
	{
		AssetPath.LeftChopInline(1);
	}

	const FString PkgName = FString::Printf(TEXT("%s/%s"), *AssetPath, *Name);
	FString PackageFilename;
	FString PathError;
	if (!FCortexEditorUtils::ValidateNewAssetPackageName(PkgName, PackageFilename, PathError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, PathError);
	}

	if (FindPackage(nullptr, *PkgName) || FPackageName::DoesPackageExist(PkgName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::AssetAlreadyExists,
			FString::Printf(TEXT("Asset already exists: %s"), *PkgName));
	}

	IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();
	UMaterialFunctionFactoryNew* Factory = NewObject<UMaterialFunctionFactoryNew>();

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Create Material Function %s"), *Name)));

	UObject* NewAsset = AssetTools.CreateAsset(Name, AssetPath, UMaterialFunction::StaticClass(), Factory);
	if (NewAsset == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Failed to create material function: %s"), *PkgName));
	}

	FCortexCommandResult SaveError;
	if (!FCortexMaterialAssetOps::SaveNewAsset(NewAsset, PackageFilename, SaveError))
	{
		return SaveError;
	}

	FCortexEditorUtils::NotifyAssetModified(NewAsset);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), PkgName);
	Data->SetStringField(TEXT("name"), Name);
	Data->SetBoolField(TEXT("created"), true);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialFunctionOps::ListFunctions(const TSharedPtr<FJsonObject>& Params)
{
	FString Path = TEXT("/Game/");
	bool bRecursive = true;
	if (Params.IsValid())
	{
		Params->TryGetStringField(TEXT("path"), Path);
		Params->TryGetBoolField(TEXT("recursive"), bRecursive);
	}

	IAssetRegistry* AssetRegistry = IAssetRegistry::Get();
	if (AssetRegistry == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotReady, TEXT("Asset Registry not available"));
	}

	FARFilter Filter;
	Filter.ClassPaths.Add(UMaterialFunction::StaticClass()->GetClassPathName());
	Filter.bRecursiveClasses = true;
	if (!Path.IsEmpty())
	{
		Filter.PackagePaths.Add(FName(*Path));
		Filter.bRecursivePaths = bRecursive;
	}

	TArray<FAssetData> AssetDataList;
	AssetRegistry->GetAssets(Filter, AssetDataList);

	TArray<TSharedPtr<FJsonValue>> FunctionsArray;
	for (const FAssetData& AssetData : AssetDataList)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), AssetData.AssetName.ToString());
		Entry->SetStringField(TEXT("asset_path"), AssetData.GetObjectPathString());
		FunctionsArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("functions"), FunctionsArray);
	Data->SetNumberField(TEXT("count"), FunctionsArray.Num());

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialFunctionOps::GetFunction(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: asset_path"));
	}

	FCortexCommandResult LoadError;
	UMaterialFunction* Function = LoadFunction(AssetPath, LoadError);
	if (Function == nullptr)
	{
		return LoadError;
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("name"), Function->GetName());
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetStringField(TEXT("description"), Function->Description);
	Data->SetStringField(TEXT("user_exposed_caption"), Function->UserExposedCaption);
	Data->SetBoolField(TEXT("expose_to_library"), Function->bExposeToLibrary != 0);
	Data->SetArrayField(TEXT("library_categories"), LibraryCategoriesToJson(Function));
	Data->SetNumberField(TEXT("node_count"), Function->GetExpressionCollection().Expressions.Num());
	AddFunctionSignature(Function, Data);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialFunctionOps::UpdateFunction(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: asset_path"));
	}

	FCortexCommandResult LoadError;
	UMaterialFunction* Function = LoadFunction(AssetPath, LoadError);
	if (Function == nullptr)
	{
		return LoadError;
	}

	FString Description;
	FString UserExposedCaption;
	bool bExposeToLibrary = false;
	bool bHasExposeToLibrary = false;
	TArray<FText> LibraryCategories;
	bool bHasLibraryCategories = false;

	const TSharedPtr<FJsonValue> DescriptionValue = Params->TryGetField(TEXT("description"));
	if (DescriptionValue.IsValid())
	{
		if (DescriptionValue->Type != EJson::String || !DescriptionValue->TryGetString(Description))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("description must be a string"));
		}
	}

	const TSharedPtr<FJsonValue> CaptionValue = Params->TryGetField(TEXT("user_exposed_caption"));
	if (CaptionValue.IsValid())
	{
		if (CaptionValue->Type != EJson::String || !CaptionValue->TryGetString(UserExposedCaption))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("user_exposed_caption must be a string"));
		}
	}

	if (Params->HasField(TEXT("expose_to_library")))
	{
		if (!Params->TryGetBoolField(TEXT("expose_to_library"), bExposeToLibrary))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("expose_to_library must be a boolean"));
		}
		bHasExposeToLibrary = true;
	}

	const TArray<TSharedPtr<FJsonValue>>* CategoryValues = nullptr;
	if (Params->HasField(TEXT("library_categories")))
	{
		if (!Params->TryGetArrayField(TEXT("library_categories"), CategoryValues) || CategoryValues == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("library_categories must be an array of strings"));
		}
		for (const TSharedPtr<FJsonValue>& Value : *CategoryValues)
		{
			FString Category;
			if (!Value.IsValid() || Value->Type != EJson::String || !Value->TryGetString(Category) || Category.IsEmpty())
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField, TEXT("library_categories entries must be non-empty strings"));
			}
			LibraryCategories.Add(FText::FromString(Category));
		}
		bHasLibraryCategories = true;
	}

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Update Material Function %s"), *Function->GetName())));
	Function->Modify();

	if (DescriptionValue.IsValid())
	{
		Function->Description = Description;
	}
	if (CaptionValue.IsValid())
	{
		Function->UserExposedCaption = UserExposedCaption;
	}
	if (bHasExposeToLibrary)
	{
		Function->bExposeToLibrary = bExposeToLibrary ? 1 : 0;
	}
	if (bHasLibraryCategories)
	{
		Function->LibraryCategoriesText = LibraryCategories;
	}

	Function->PostEditChange();
	Function->MarkPackageDirty();
	UMaterialEditingLibrary::UpdateMaterialFunction(Function, nullptr);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetBoolField(TEXT("updated"), true);
	Data->SetStringField(TEXT("description"), Function->Description);
	Data->SetStringField(TEXT("user_exposed_caption"), Function->UserExposedCaption);
	Data->SetBoolField(TEXT("expose_to_library"), Function->bExposeToLibrary != 0);
	Data->SetArrayField(TEXT("library_categories"), LibraryCategoriesToJson(Function));

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialFunctionOps::PublishFunction(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: asset_path"));
	}

	FCortexCommandResult LoadError;
	UMaterialFunction* Function = LoadFunction(AssetPath, LoadError);
	if (Function == nullptr)
	{
		return LoadError;
	}

	UMaterialEditingLibrary::UpdateMaterialFunction(Function, nullptr);

	const FString PackageFilename = FPackageName::LongPackageNameToFilename(
		Function->GetPackage()->GetName(), FPackageName::GetAssetPackageExtension());
	FCortexCommandResult SaveError;
	if (!FCortexMaterialAssetOps::SaveNewAsset(Function, PackageFilename, SaveError))
	{
		return SaveError;
	}

	FCortexEditorUtils::NotifyAssetModified(Function);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetBoolField(TEXT("published"), true);
	AddFunctionSignature(Function, Data);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialFunctionOps::DeleteFunction(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: asset_path"));
	}

	bool bForce = false;
	Params->TryGetBoolField(TEXT("force"), bForce);

	const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
	FString MountError;
	if (!FCortexEditorUtils::IsWritableMountedContentPath(PackageName, MountError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, MountError);
	}

	FCortexCommandResult LoadError;
	UMaterialFunction* Function = LoadFunction(AssetPath, LoadError);
	if (Function == nullptr)
	{
		return LoadError;
	}

	const FString LoadedPackage = Function->GetOutermost()->GetName();
	if (!LoadedPackage.Equals(PackageName, ESearchCase::IgnoreCase))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(
				TEXT("'%s' is a redirector to '%s'. Delete the destination by its own path."),
				*PackageName, *LoadedPackage));
	}

	TArray<FString> Referencers;
	if (!bForce)
	{
		TArray<FName> PackageNames;
		PackageNames.Add(FName(*PackageName));
		Referencers = FCortexEditorUtils::GetExternalReferencers(PackageNames);
	}

	if (Referencers.Num() > 0)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::HasReferences,
			FString::Printf(
				TEXT("Material function '%s' is referenced by %d package(s). Use force=true to delete anyway."),
				*AssetPath, Referencers.Num()),
			MakeFunctionReferencerDetails(Referencers));
	}

	TArray<UObject*> AssetsToDelete;
	AssetsToDelete.Add(Function);
	const TArray<FString> DeleteErrors = FCortexEditorUtils::DeleteLoadedAssets(AssetsToDelete);
	if (DeleteErrors.Num() > 0 && !DeleteErrors[0].IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("%s (asset_path: %s)"), *DeleteErrors[0], *AssetPath),
			MakeFunctionReferencerDetails(Referencers));
	}

	UE_LOG(LogCortexMaterial, Log, TEXT("Deleted material function: %s"), *AssetPath);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetBoolField(TEXT("deleted"), true);

	return FCortexCommandRouter::Success(Data);
}
