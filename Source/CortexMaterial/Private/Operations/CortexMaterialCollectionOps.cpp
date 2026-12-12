#include "Operations/CortexMaterialCollectionOps.h"
#include "CortexMaterialModule.h"
#include "CortexEditorUtils.h"
#include "Materials/MaterialParameterCollection.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/PackageName.h"
#include "ScopedTransaction.h"
#include "Operations/CortexMaterialAssetOps.h"

namespace
{
/** Error details for HAS_REFERENCES / SERIALIZATION_ERROR responses: the referencer package list. */
TSharedPtr<FJsonObject> MakeReferencerDetails(const TArray<FString>& Referencers)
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
}

UMaterialParameterCollection* FCortexMaterialCollectionOps::LoadCollection(const FString& AssetPath, FCortexCommandResult& OutError)
{
	FString PkgName = FPackageName::ObjectPathToPackageName(AssetPath);
	if (!FindPackage(nullptr, *PkgName) && !FPackageName::DoesPackageExist(PkgName))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::CollectionNotFound,
			FString::Printf(TEXT("Material parameter collection not found: %s"), *AssetPath)
		);
		return nullptr;
	}

	UMaterialParameterCollection* Collection = LoadObject<UMaterialParameterCollection>(nullptr, *AssetPath);
	if (Collection == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::CollectionNotFound,
			FString::Printf(TEXT("Material parameter collection not found: %s"), *AssetPath)
		);
	}
	return Collection;
}

FCortexCommandResult FCortexMaterialCollectionOps::ListCollections(const TSharedPtr<FJsonObject>& Params)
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
	Filter.ClassPaths.Add(UMaterialParameterCollection::StaticClass()->GetClassPathName());
	Filter.bRecursiveClasses = true;
	if (!Path.IsEmpty())
	{
		Filter.PackagePaths.Add(FName(*Path));
		Filter.bRecursivePaths = bRecursive;
	}

	TArray<FAssetData> AssetDataList;
	AssetRegistry->GetAssets(Filter, AssetDataList);

	TArray<TSharedPtr<FJsonValue>> CollectionsArray;
	for (const FAssetData& AssetData : AssetDataList)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), AssetData.AssetName.ToString());
		Entry->SetStringField(TEXT("asset_path"), AssetData.GetObjectPathString());
		CollectionsArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("collections"), CollectionsArray);
	Data->SetNumberField(TEXT("count"), CollectionsArray.Num());

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialCollectionOps::GetCollection(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: asset_path"));
	}

	FCortexCommandResult LoadError;
	UMaterialParameterCollection* Collection = LoadCollection(AssetPath, LoadError);
	if (Collection == nullptr)
	{
		return LoadError;
	}

	// Build scalar parameters array
	TArray<TSharedPtr<FJsonValue>> ScalarArray;
	for (const FCollectionScalarParameter& ScalarParam : Collection->ScalarParameters)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), ScalarParam.ParameterName.ToString());
		Entry->SetNumberField(TEXT("value"), ScalarParam.DefaultValue);
		ScalarArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	// Build vector parameters array
	TArray<TSharedPtr<FJsonValue>> VectorArray;
	for (const FCollectionVectorParameter& VectorParam : Collection->VectorParameters)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), VectorParam.ParameterName.ToString());

		TArray<TSharedPtr<FJsonValue>> ValueArray;
		ValueArray.Add(MakeShared<FJsonValueNumber>(VectorParam.DefaultValue.R));
		ValueArray.Add(MakeShared<FJsonValueNumber>(VectorParam.DefaultValue.G));
		ValueArray.Add(MakeShared<FJsonValueNumber>(VectorParam.DefaultValue.B));
		ValueArray.Add(MakeShared<FJsonValueNumber>(VectorParam.DefaultValue.A));
		Entry->SetArrayField(TEXT("value"), ValueArray);

		VectorArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedPtr<FJsonObject> ParametersObj = MakeShared<FJsonObject>();
	ParametersObj->SetArrayField(TEXT("scalar"), ScalarArray);
	ParametersObj->SetArrayField(TEXT("vector"), VectorArray);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("name"), Collection->GetName());
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetObjectField(TEXT("parameters"), ParametersObj);
	Data->SetNumberField(TEXT("parameter_count"), ScalarArray.Num() + VectorArray.Num());

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialCollectionOps::CreateCollection(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FString Name;
	bool bHasParams = Params.IsValid()
		&& Params->TryGetStringField(TEXT("asset_path"), AssetPath)
		&& Params->TryGetStringField(TEXT("name"), Name);

	if (!bHasParams)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: asset_path and name")
		);
	}

	while (AssetPath.EndsWith(TEXT("/")))
	{
		AssetPath.LeftChopInline(1);
	}

	// The package name is validated as given, so a '.' in name is refused rather than split into package and object.
	const FString PkgName = FString::Printf(TEXT("%s/%s"), *AssetPath, *Name);
	const FString& FullPath = PkgName;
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
			FString::Printf(TEXT("Asset already exists: %s"), *FullPath)
		);
	}

	struct FSeedParameter
	{
		FName Name;
		bool bScalar = true;
		float ScalarValue = 0.0f;
		FLinearColor VectorValue = FLinearColor::Transparent;
	};
	TArray<FSeedParameter> SeedParameters;
	if (Params->HasField(TEXT("parameters")))
	{
		const TArray<TSharedPtr<FJsonValue>>* ParameterValues = nullptr;
		if (!Params->TryGetArrayField(TEXT("parameters"), ParameterValues) || ParameterValues == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("parameters must be an array"));
		}

		TSet<FString> SeenNames;
		for (const TSharedPtr<FJsonValue>& Value : *ParameterValues)
		{
			const TSharedPtr<FJsonObject>* Entry = nullptr;
			if (!Value.IsValid() || !Value->TryGetObject(Entry) || Entry == nullptr)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField, TEXT("Each parameters entry must be an object"));
			}

			FString ParameterName;
			FString ParameterType;
			if (!(*Entry)->TryGetStringField(TEXT("name"), ParameterName) || ParameterName.IsEmpty()
				|| !(*Entry)->TryGetStringField(TEXT("type"), ParameterType))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					TEXT("Each parameters entry requires a non-empty name and a type"));
			}

			const FString NameKey = ParameterName.ToLower();
			if (SeenNames.Contains(NameKey))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("Duplicate collection parameter name: %s"), *ParameterName));
			}
			SeenNames.Add(NameKey);

			FSeedParameter Seed;
			Seed.Name = FName(*ParameterName);
			if (ParameterType.Equals(TEXT("scalar"), ESearchCase::IgnoreCase))
			{
				double ScalarValue = 0.0;
				if (!(*Entry)->TryGetNumberField(TEXT("default_value"), ScalarValue)
					|| !FMath::IsFinite(ScalarValue))
				{
					return FCortexCommandRouter::Error(
						CortexErrorCodes::InvalidField,
						FString::Printf(TEXT("Scalar parameter '%s' needs a finite default_value"), *ParameterName));
				}
				Seed.bScalar = true;
				Seed.ScalarValue = static_cast<float>(ScalarValue);
			}
			else if (ParameterType.Equals(TEXT("vector"), ESearchCase::IgnoreCase))
			{
				FLinearColor Color = FLinearColor::Transparent;
				bool bParsed = false;
				const TArray<TSharedPtr<FJsonValue>>* ColorArray = nullptr;
				if ((*Entry)->TryGetArrayField(TEXT("default_value"), ColorArray)
					&& ColorArray != nullptr && ColorArray->Num() == 4)
				{
					double Components[4] = {0.0, 0.0, 0.0, 0.0};
					bParsed = (*ColorArray)[0]->TryGetNumber(Components[0])
						&& (*ColorArray)[1]->TryGetNumber(Components[1])
						&& (*ColorArray)[2]->TryGetNumber(Components[2])
						&& (*ColorArray)[3]->TryGetNumber(Components[3])
						&& FMath::IsFinite(Components[0]) && FMath::IsFinite(Components[1])
						&& FMath::IsFinite(Components[2]) && FMath::IsFinite(Components[3]);
					if (bParsed)
					{
						Color = FLinearColor(
							static_cast<float>(Components[0]), static_cast<float>(Components[1]),
							static_cast<float>(Components[2]), static_cast<float>(Components[3]));
					}
				}
				const TSharedPtr<FJsonObject>* ColorObject = nullptr;
				if (!bParsed
					&& (*Entry)->TryGetObjectField(TEXT("default_value"), ColorObject)
					&& ColorObject != nullptr && (*ColorObject).IsValid())
				{
					double Components[4] = {0.0, 0.0, 0.0, 0.0};
					bParsed = (*ColorObject)->TryGetNumberField(TEXT("R"), Components[0])
						&& (*ColorObject)->TryGetNumberField(TEXT("G"), Components[1])
						&& (*ColorObject)->TryGetNumberField(TEXT("B"), Components[2])
						&& (*ColorObject)->TryGetNumberField(TEXT("A"), Components[3])
						&& FMath::IsFinite(Components[0]) && FMath::IsFinite(Components[1])
						&& FMath::IsFinite(Components[2]) && FMath::IsFinite(Components[3]);
					if (bParsed)
					{
						Color = FLinearColor(
							static_cast<float>(Components[0]), static_cast<float>(Components[1]),
							static_cast<float>(Components[2]), static_cast<float>(Components[3]));
					}
				}
				if (!bParsed)
				{
					return FCortexCommandRouter::Error(
						CortexErrorCodes::InvalidField,
						FString::Printf(
							TEXT("Vector parameter '%s' needs default_value [R,G,B,A] or {R,G,B,A}"), *ParameterName));
				}
				Seed.bScalar = false;
				Seed.VectorValue = Color;
			}
			else
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidParameter,
					FString::Printf(TEXT("Unknown parameter type: %s"), *ParameterType));
			}

			SeedParameters.Add(Seed);
		}
	}

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Create Material Parameter Collection %s"), *Name)
	));

	// Create package
	UPackage* Package = CreatePackage(*PkgName);
	if (Package == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			TEXT("Failed to create package")
		);
	}

	// Create collection
	UMaterialParameterCollection* Collection = NewObject<UMaterialParameterCollection>(
		Package, *Name, RF_Public | RF_Standalone
	);

	if (Collection == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Failed to create collection: %s"), *FullPath)
		);
	}

	if (SeedParameters.Num() > 0)
	{
		// The edit protocol is what creates the uniform-buffer struct and a new StateId; a bare
		// NewObject never runs PostLoad for an in-session asset.
		Collection->PreEditChange(nullptr);
		for (const FSeedParameter& Seed : SeedParameters)
		{
			if (Seed.bScalar)
			{
				FCollectionScalarParameter NewParameter;
				NewParameter.ParameterName = Seed.Name;
				NewParameter.DefaultValue = Seed.ScalarValue;
				NewParameter.Id = FGuid::NewGuid();
				Collection->ScalarParameters.Add(NewParameter);
			}
			else
			{
				FCollectionVectorParameter NewParameter;
				NewParameter.ParameterName = Seed.Name;
				NewParameter.DefaultValue = Seed.VectorValue;
				NewParameter.Id = FGuid::NewGuid();
				Collection->VectorParameters.Add(NewParameter);
			}
		}
		Collection->PostEditChange();
		Collection->SetupWorldParameterCollectionInstances();
		Collection->MarkPackageDirty();
	}

	// Save to disk
	FCortexCommandResult SaveError;
	if (!FCortexMaterialAssetOps::SaveNewAsset(Collection, PackageFilename, SaveError))
	{
		return SaveError;
	}

	FCortexEditorUtils::NotifyAssetModified(Collection);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), FullPath);
	Data->SetStringField(TEXT("name"), Name);
	Data->SetBoolField(TEXT("created"), true);
	Data->SetNumberField(TEXT("parameter_count"), SeedParameters.Num());

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialCollectionOps::DeleteCollection(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: asset_path"));
	}

	bool bForce = false;
	Params->TryGetBoolField(TEXT("force"), bForce);

	// Validate the mount on the package name so an object path ("/Game/A/B.B") is checked too.
	const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);

	FString MountError;
	if (!FCortexEditorUtils::IsWritableMountedContentPath(PackageName, MountError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, MountError);
	}

	FCortexCommandResult LoadError;
	UMaterialParameterCollection* Collection = LoadCollection(AssetPath, LoadError);
	if (Collection == nullptr)
	{
		return LoadError;
	}

	// LoadObject follows a UObjectRedirector, so the loaded collection can live in a different package
	// than the requested one. The mount check above and the referencer check below both use the
	// requested package, so deleting here would delete the redirector's destination with the wrong
	// guards (including inside a non-writable mount).
	const FString LoadedCollectionPackage = Collection->GetOutermost()->GetName();
	if (!LoadedCollectionPackage.Equals(PackageName, ESearchCase::IgnoreCase))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(
				TEXT("'%s' is a redirector to '%s'. Delete the destination by its own path."),
				*PackageName,
				*LoadedCollectionPackage));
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
				TEXT("Collection '%s' is referenced by %d package(s). Use force=true to delete anyway."),
				*AssetPath,
				Referencers.Num()),
			MakeReferencerDetails(Referencers));
	}

	TArray<UObject*> AssetsToDelete;
	AssetsToDelete.Add(Collection);
	const TArray<FString> DeleteErrors = FCortexEditorUtils::DeleteLoadedAssets(AssetsToDelete);
	if (!DeleteErrors[0].IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("%s (asset_path: %s)"), *DeleteErrors[0], *AssetPath),
			MakeReferencerDetails(Referencers));
	}

	UE_LOG(LogCortexMaterial, Log, TEXT("Deleted material parameter collection: %s"), *AssetPath);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetBoolField(TEXT("deleted"), true);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialCollectionOps::AddCollectionParameter(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath, ParameterName, ParameterType;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath)
		|| !Params->TryGetStringField(TEXT("parameter_name"), ParameterName)
		|| !Params->TryGetStringField(TEXT("parameter_type"), ParameterType))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: asset_path, parameter_name, parameter_type"));
	}

	FCortexCommandResult LoadError;
	UMaterialParameterCollection* Collection = LoadCollection(AssetPath, LoadError);
	if (Collection == nullptr)
	{
		return LoadError;
	}

	// Check 1024 limit
	int32 TotalParams = Collection->ScalarParameters.Num() + Collection->VectorParameters.Num();
	if (TotalParams >= 1024)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::LimitExceeded,
			TEXT("Collection parameter limit (1024) exceeded"));
	}

	// Validate the whole request before the edit protocol so a refusal leaves no pending edit.
	FCollectionScalarParameter NewScalar;
	FCollectionVectorParameter NewVector;
	if (ParameterType == TEXT("scalar"))
	{
		double DefaultValue = 0.0;
		Params->TryGetNumberField(TEXT("default_value"), DefaultValue);

		NewScalar.ParameterName = FName(*ParameterName);
		NewScalar.DefaultValue = static_cast<float>(DefaultValue);
		NewScalar.Id = FGuid::NewGuid();
	}
	else if (ParameterType == TEXT("vector"))
	{
		FLinearColor DefaultValue(0, 0, 0, 1);

		const TArray<TSharedPtr<FJsonValue>>* DefaultValueArray = nullptr;
		if (Params->HasField(TEXT("default_value"))
			&& (!Params->TryGetArrayField(TEXT("default_value"), DefaultValueArray)
				|| DefaultValueArray == nullptr || DefaultValueArray->Num() != 4))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField, TEXT("Vector default_value must be [R, G, B, A]"));
		}
		if (DefaultValueArray != nullptr)
		{
			DefaultValue = FLinearColor(
				static_cast<float>((*DefaultValueArray)[0]->AsNumber()),
				static_cast<float>((*DefaultValueArray)[1]->AsNumber()),
				static_cast<float>((*DefaultValueArray)[2]->AsNumber()),
				static_cast<float>((*DefaultValueArray)[3]->AsNumber()));
		}

		NewVector.ParameterName = FName(*ParameterName);
		NewVector.DefaultValue = DefaultValue;
		NewVector.Id = FGuid::NewGuid();
	}
	else
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidParameter,
			FString::Printf(TEXT("Unknown parameter type: %s"), *ParameterType));
	}

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Add Collection Parameter %s"), *ParameterName)
	));

	Collection->PreEditChange(nullptr);
	if (ParameterType == TEXT("scalar"))
	{
		Collection->ScalarParameters.Add(NewScalar);
	}
	else
	{
		Collection->VectorParameters.Add(NewVector);
	}
	Collection->PostEditChange();
	Collection->MarkPackageDirty();

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("parameter_name"), ParameterName);
	Data->SetStringField(TEXT("parameter_type"), ParameterType);
	Data->SetBoolField(TEXT("added"), true);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialCollectionOps::RemoveCollectionParameter(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath, ParameterName;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath)
		|| !Params->TryGetStringField(TEXT("parameter_name"), ParameterName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: asset_path, parameter_name"));
	}

	FCortexCommandResult LoadError;
	UMaterialParameterCollection* Collection = LoadCollection(AssetPath, LoadError);
	if (Collection == nullptr)
	{
		return LoadError;
	}

	const FName ParamFName(*ParameterName);
	int32 ScalarIndex = INDEX_NONE;
	int32 VectorIndex = INDEX_NONE;
	for (int32 Index = 0; Index < Collection->ScalarParameters.Num(); ++Index)
	{
		if (Collection->ScalarParameters[Index].ParameterName == ParamFName)
		{
			ScalarIndex = Index;
			break;
		}
	}
	if (ScalarIndex == INDEX_NONE)
	{
		for (int32 Index = 0; Index < Collection->VectorParameters.Num(); ++Index)
		{
			if (Collection->VectorParameters[Index].ParameterName == ParamFName)
			{
				VectorIndex = Index;
				break;
			}
		}
	}
	if (ScalarIndex == INDEX_NONE && VectorIndex == INDEX_NONE)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::ParameterNotFound,
			FString::Printf(TEXT("Parameter not found: %s"), *ParameterName));
	}

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Remove Collection Parameter %s"), *ParameterName)
	));

	Collection->PreEditChange(nullptr);
	if (ScalarIndex != INDEX_NONE)
	{
		Collection->ScalarParameters.RemoveAt(ScalarIndex);
	}
	else
	{
		Collection->VectorParameters.RemoveAt(VectorIndex);
	}
	Collection->PostEditChange();
	Collection->MarkPackageDirty();

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("parameter_name"), ParameterName);
	Data->SetBoolField(TEXT("removed"), true);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexMaterialCollectionOps::SetCollectionParameter(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath, ParameterName;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath)
		|| !Params->TryGetStringField(TEXT("parameter_name"), ParameterName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: asset_path, parameter_name"));
	}

	FCortexCommandResult LoadError;
	UMaterialParameterCollection* Collection = LoadCollection(AssetPath, LoadError);
	if (Collection == nullptr)
	{
		return LoadError;
	}

	const FName ParamFName(*ParameterName);

	int32 ScalarIndex = INDEX_NONE;
	int32 VectorIndex = INDEX_NONE;
	for (int32 Index = 0; Index < Collection->ScalarParameters.Num(); ++Index)
	{
		if (Collection->ScalarParameters[Index].ParameterName == ParamFName)
		{
			ScalarIndex = Index;
			break;
		}
	}
	for (int32 Index = 0; Index < Collection->VectorParameters.Num(); ++Index)
	{
		if (Collection->VectorParameters[Index].ParameterName == ParamFName)
		{
			VectorIndex = Index;
			break;
		}
	}

	if (ScalarIndex == INDEX_NONE && VectorIndex == INDEX_NONE)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::ParameterNotFound,
			FString::Printf(TEXT("Parameter not found: %s"), *ParameterName));
	}

	double ValueNumber = 0.0;
	bool bHasNumber = Params->TryGetNumberField(TEXT("value"), ValueNumber);
	const TArray<TSharedPtr<FJsonValue>>* ValueArray = nullptr;
	bool bHasVector = Params->TryGetArrayField(TEXT("value"), ValueArray)
		&& ValueArray != nullptr && ValueArray->Num() == 4;
	if ((bHasNumber && ScalarIndex == INDEX_NONE)
		|| (!bHasNumber && (!bHasVector || VectorIndex == INDEX_NONE)))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidParameter,
			FString::Printf(TEXT("Value shape does not match collection parameter: %s"), *ParameterName));
	}

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Set Collection Parameter %s"), *ParameterName)
	));

	Collection->PreEditChange(nullptr);
	if (bHasNumber && ScalarIndex != INDEX_NONE)
	{
		Collection->ScalarParameters[ScalarIndex].DefaultValue = static_cast<float>(ValueNumber);
	}
	else
	{
		FCollectionVectorParameter& VectorParam = Collection->VectorParameters[VectorIndex];
		VectorParam.DefaultValue.R = static_cast<float>((*ValueArray)[0]->AsNumber());
		VectorParam.DefaultValue.G = static_cast<float>((*ValueArray)[1]->AsNumber());
		VectorParam.DefaultValue.B = static_cast<float>((*ValueArray)[2]->AsNumber());
		VectorParam.DefaultValue.A = static_cast<float>((*ValueArray)[3]->AsNumber());
	}

	Collection->PostEditChange();
	Collection->MarkPackageDirty();

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("parameter_name"), ParameterName);
	Data->SetBoolField(TEXT("updated"), true);

	return FCortexCommandRouter::Success(Data);
}
