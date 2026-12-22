#include "Operations/CortexCOCreateOps.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexTypes.h"
#include "Factories/Factory.h"
#include "Misc/PackageName.h"
#include "MuCO/CustomizableObject.h"
#include "MuCO/CustomizableObjectInstance.h"
#include "MuCOE/CustomizableObjectFactory.h"
#include "Operations/CortexCOAsset.h"
#include "Operations/CortexCOGraphReadOps.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace CortexCO
{
	namespace
	{
		bool ReadSaveFlag(const TSharedPtr<FJsonObject>& Params, bool& bOutSave, FString& OutError)
		{
			bOutSave = false;
			if (Params.IsValid() && Params->HasField(TEXT("save")) && !Params->TryGetBoolField(TEXT("save"), bOutSave))
			{
				OutError = TEXT("save must be a boolean");
				return false;
			}
			return true;
		}

		/**
		 * Resolve asset_path to a long package name that is valid, writable and unused. Accepts a package name
		 * or an object path whose asset name equals the package's short name.
		 */
		bool ResolveNewAssetPackage(
			const FString& AssetPath,
			FString& OutPackageName,
			FString& OutAssetName,
			FCortexCommandResult& OutError)
		{
			FString PackageName = AssetPath;
			int32 DotIndex = INDEX_NONE;
			if (AssetPath.FindChar(TEXT('.'), DotIndex))
			{
				PackageName = AssetPath.Left(DotIndex);
				if (AssetPath.Mid(DotIndex + 1) != FPackageName::GetShortName(PackageName))
				{
					OutError = FCortexCommandRouter::Error(
						CortexErrorCodes::InvalidValue,
						FString::Printf(TEXT("asset_path '%s' must be a package path or an object path whose asset name equals the package name"), *AssetPath));
					return false;
				}
			}

			FString Filename;
			FString ValidationError;
			if (!FCortexEditorUtils::ValidateNewAssetPackageName(PackageName, Filename, ValidationError))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue, ValidationError);
				return false;
			}
			if (FindPackage(nullptr, *PackageName) != nullptr || FPackageName::DoesPackageExist(PackageName))
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("asset_path"), PackageName);
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::AssetAlreadyExists,
					FString::Printf(TEXT("An asset already exists at '%s'"), *PackageName),
					Details);
				return false;
			}

			OutPackageName = PackageName;
			OutAssetName = FPackageName::GetShortName(PackageName);
			return true;
		}

		/** Undo a creation that failed after the package and asset existed. */
		void DiscardCreatedAsset(UObject* Asset, UPackage* Package)
		{
			if (Asset != nullptr)
			{
				FAssetRegistryModule::AssetDeleted(Asset);
				Asset->ClearFlags(RF_Public | RF_Standalone);
				Asset->MarkAsGarbage();
			}
			if (Package != nullptr)
			{
				Package->SetDirtyFlag(false);
				Package->MarkAsGarbage();
			}
		}

		void AddSavedPackage(const TSharedPtr<FJsonObject>& Data, UObject* Asset)
		{
			TArray<TSharedPtr<FJsonValue>> Saved;
			Saved.Add(MakeShared<FJsonValueString>(Asset->GetOutermost()->GetName()));
			Data->SetArrayField(TEXT("saved_packages"), Saved);
		}
	}

	FCortexCommandResult CreateObject(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path is required"));
		}

		FString RootName;
		const bool bHasRootName = Params->HasField(TEXT("root_object_name"));
		if (bHasRootName && (!Params->TryGetStringField(TEXT("root_object_name"), RootName) || RootName.IsEmpty()))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("root_object_name must be a non-empty string"));
		}

		bool bSave = false;
		FString FieldError;
		if (!ReadSaveFlag(Params, bSave, FieldError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FieldError);
		}

		FString PackageName;
		FString AssetName;
		FCortexCommandResult PathError;
		if (!ResolveNewAssetPackage(AssetPath, PackageName, AssetName, PathError))
		{
			return PathError;
		}

		UPackage* Package = CreatePackage(*PackageName);
		if (Package == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, FString::Printf(TEXT("Could not create package %s"), *PackageName));
		}

		UFactory* Factory = NewObject<UFactory>(
			GetTransientPackage(), UCustomizableObjectFactory::StaticClass(), NAME_None, RF_Transient);
		UCustomizableObject* Object = Factory != nullptr
			? Cast<UCustomizableObject>(Factory->FactoryCreateNew(
				UCustomizableObject::StaticClass(), Package, FName(*AssetName), RF_Public | RF_Standalone, nullptr, GWarn))
			: nullptr;
		if (Object == nullptr)
		{
			DiscardCreatedAsset(nullptr, Package);
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("CustomizableObjectFactory did not create an asset"));
		}

		UEdGraphNode* BaseNode = FindBaseObjectNode(Object);
		if (BaseNode == nullptr)
		{
			DiscardCreatedAsset(Object, Package);
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("The created CustomizableObject has no base Object node"));
		}

		if (bHasRootName)
		{
			// Set the node's reflected name directly: the pin setter opens its own undo entry, and
			// asset creation is deliberately not undoable.
			FStrProperty* NameProperty = FindFProperty<FStrProperty>(BaseNode->GetClass(), TEXT("ObjectName"));
			if (NameProperty == nullptr)
			{
				DiscardCreatedAsset(Object, Package);
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("The base Object node has no ObjectName property"));
			}
			NameProperty->SetPropertyValue_InContainer(BaseNode, RootName);
			if (GetNodeEditableName(BaseNode) != RootName)
			{
				DiscardCreatedAsset(Object, Package);
				return FCortexCommandRouter::Error(CortexErrorCodes::ReadbackMismatch, TEXT("root_object_name did not read back from the base Object node"));
			}
		}

		FAssetRegistryModule::AssetCreated(Object);
		Package->MarkPackageDirty();

		if (bSave)
		{
			FString SaveError;
			if (!SaveAssetPackage(Object, SaveError))
			{
				DiscardCreatedAsset(Object, Package);
				return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError);
			}
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), PackageName);
		Data->SetStringField(TEXT("object_path"), Object->GetPathName());
		Data->SetStringField(TEXT("base_node"), BaseNode->GetName());
		Data->SetStringField(TEXT("root_object_name"), GetNodeEditableName(BaseNode));
		Data->SetBoolField(TEXT("compiled"), Object->IsCompiled());
		if (bSave)
		{
			AddSavedPackage(Data, Object);
		}
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult CreateInstance(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		FString ObjectPath;
		if (!Params.IsValid()
			|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty()
			|| !Params->TryGetStringField(TEXT("customizable_object"), ObjectPath) || ObjectPath.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path and customizable_object are required"));
		}

		bool bSave = false;
		FString FieldError;
		if (!ReadSaveFlag(Params, bSave, FieldError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FieldError);
		}

		UCustomizableObject* Object = nullptr;
		FString ErrorCode;
		FString Error;
		if (!LoadCustomizableObject(ObjectPath, Object, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}

		FString PackageName;
		FString AssetName;
		FCortexCommandResult PathError;
		if (!ResolveNewAssetPackage(AssetPath, PackageName, AssetName, PathError))
		{
			return PathError;
		}

		if (bSave && !FPackageName::DoesPackageExist(Object->GetOutermost()->GetName()))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				TEXT("save:true would persist an instance that references an unsaved CustomizableObject; save the object first (create_object with save:true)"));
		}

		UPackage* Package = CreatePackage(*PackageName);
		if (Package == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, FString::Printf(TEXT("Could not create package %s"), *PackageName));
		}
		UCustomizableObjectInstance* Instance = NewObject<UCustomizableObjectInstance>(
			Package, FName(*AssetName), RF_Public | RF_Standalone);
		if (Instance == nullptr)
		{
			DiscardCreatedAsset(nullptr, Package);
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Could not create the CustomizableObjectInstance"));
		}
		Instance->SetObject(Object);
		if (Instance->GetCustomizableObject() != Object)
		{
			DiscardCreatedAsset(Instance, Package);
			return FCortexCommandRouter::Error(CortexErrorCodes::ReadbackMismatch, TEXT("The instance did not keep its owning CustomizableObject"));
		}

		FAssetRegistryModule::AssetCreated(Instance);
		Package->MarkPackageDirty();

		if (bSave)
		{
			FString SaveError;
			if (!SaveAssetPackage(Instance, SaveError))
			{
				DiscardCreatedAsset(Instance, Package);
				return FCortexCommandRouter::Error(CortexErrorCodes::SaveFailed, SaveError);
			}
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), PackageName);
		Data->SetStringField(TEXT("object_path"), Instance->GetPathName());
		Data->SetStringField(TEXT("customizable_object"), Object->GetPathName());
		Data->SetBoolField(TEXT("compiled"), Object->IsCompiled());
		if (bSave)
		{
			AddSavedPackage(Data, Instance);
		}
		return FCortexCommandRouter::Success(Data);
	}
}
