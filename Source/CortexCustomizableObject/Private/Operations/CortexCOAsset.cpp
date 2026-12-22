#include "Operations/CortexCOAsset.h"

#include "CortexEditorUtils.h"
#include "CortexTypes.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "Editor.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "Misc/PackageName.h"
#include "MuCO/CustomizableObject.h"
#include "MuCO/CustomizableObjectInstance.h"
#include "MuCO/CustomizableObjectPrivate.h"
#include "MuCO/CustomizableObjectSystem.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UnrealType.h"

namespace CortexCO
{
	bool LoadCustomizableObject(
		const FString& AssetPath,
		UCustomizableObject*& OutObject,
		FString& OutErrorCode,
		FString& OutError)
	{
		OutObject = nullptr;
		if (AssetPath.IsEmpty())
		{
			OutErrorCode = CortexErrorCodes::InvalidField;
			OutError = TEXT("asset_path must not be empty");
			return false;
		}

		UObject* Found = nullptr;
		FString ResolvedPath;
		const FCortexEditorUtils::EAssetPathStatus Status = FCortexEditorUtils::FindAssetObject(
			AssetPath, UCustomizableObject::StaticClass(), Found, ResolvedPath);
		if (Status != FCortexEditorUtils::EAssetPathStatus::Found || Found == nullptr)
		{
			OutErrorCode = CortexErrorCodes::AssetNotFound;
			OutError = FString::Printf(TEXT("CustomizableObject asset was not found: %s"), *AssetPath);
			return false;
		}

		OutObject = Cast<UCustomizableObject>(Found);
		if (OutObject == nullptr)
		{
			OutErrorCode = CortexErrorCodes::AssetNotFound;
			OutError = FString::Printf(TEXT("Asset is not a CustomizableObject: %s"), *AssetPath);
			return false;
		}
		return true;
	}

	bool LoadInstance(
		const FString& AssetPath,
		UCustomizableObjectInstance*& OutInstance,
		FString& OutErrorCode,
		FString& OutError)
	{
		OutInstance = nullptr;
		if (AssetPath.IsEmpty())
		{
			OutErrorCode = CortexErrorCodes::InvalidField;
			OutError = TEXT("instance must not be empty");
			return false;
		}

		UObject* Found = nullptr;
		FString ResolvedPath;
		const FCortexEditorUtils::EAssetPathStatus Status = FCortexEditorUtils::FindAssetObject(
			AssetPath, UCustomizableObjectInstance::StaticClass(), Found, ResolvedPath);
		if (Status != FCortexEditorUtils::EAssetPathStatus::Found || Found == nullptr)
		{
			OutErrorCode = CortexErrorCodes::InstanceNotFound;
			OutError = FString::Printf(TEXT("CustomizableObjectInstance asset was not found: %s"), *AssetPath);
			return false;
		}

		OutInstance = Cast<UCustomizableObjectInstance>(Found);
		if (OutInstance == nullptr)
		{
			OutErrorCode = CortexErrorCodes::InstanceNotFound;
			OutError = FString::Printf(TEXT("Asset is not a CustomizableObjectInstance: %s"), *AssetPath);
			return false;
		}
		return true;
	}

	UEdGraph* GetSourceGraph(UCustomizableObject* Object)
	{
		if (Object == nullptr)
		{
			return nullptr;
		}
		UCustomizableObjectPrivate* Private = Object->GetPrivate();
		if (Private == nullptr)
		{
			return nullptr;
		}
		return Private->GetSource();
	}

	UEdGraphNode* FindBaseObjectNode(UCustomizableObject* Object)
	{
		UEdGraph* Graph = GetSourceGraph(Object);
		if (Graph == nullptr)
		{
			return nullptr;
		}
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node == nullptr)
			{
				continue;
			}
			const FBoolProperty* IsBaseProperty = FindFProperty<FBoolProperty>(Node->GetClass(), TEXT("bIsBase"));
			if (IsBaseProperty != nullptr && IsBaseProperty->GetPropertyValue_InContainer(Node))
			{
				return Node;
			}
		}
		return nullptr;
	}

	bool ReadParentObject(UCustomizableObject* Object, UCustomizableObject*& OutParent, bool& bOutHasBaseNode)
	{
		OutParent = nullptr;
		bOutHasBaseNode = false;
		UEdGraphNode* BaseNode = FindBaseObjectNode(Object);
		if (BaseNode == nullptr)
		{
			return false;
		}
		bOutHasBaseNode = true;
		const FObjectProperty* ParentProperty = FindFProperty<FObjectProperty>(BaseNode->GetClass(), TEXT("ParentObject"));
		if (ParentProperty != nullptr)
		{
			OutParent = Cast<UCustomizableObject>(ParentProperty->GetObjectPropertyValue_InContainer(BaseNode));
		}
		return true;
	}

	bool ResolveRootObjectGuarded(UCustomizableObject* Object, UCustomizableObject*& OutRoot, FString& OutError)
	{
		OutRoot = nullptr;
		if (Object == nullptr)
		{
			OutError = TEXT("CustomizableObject is null");
			return false;
		}

		TSet<UCustomizableObject*> Visited;
		UCustomizableObject* Current = Object;
		for (int32 Depth = 0; Depth < 64; ++Depth)
		{
			if (!IsValid(Current))
			{
				OutError = TEXT("Parent CustomizableObject chain contains an invalid object");
				return false;
			}
			if (Visited.Contains(Current))
			{
				OutError = FString::Printf(TEXT("Parent CustomizableObject chain has a cycle at %s"), *Current->GetPathName());
				return false;
			}
			Visited.Add(Current);

			UCustomizableObject* Parent = nullptr;
			bool bHasBaseNode = false;
			ReadParentObject(Current, Parent, bHasBaseNode);
			if (!bHasBaseNode)
			{
				if (Current == Object)
				{
					// A root CO with no base node must still reach compile so the compiler reports
					// its normal "No base object node found" diagnostics.
					OutRoot = Current;
					return true;
				}
				OutError = FString::Printf(
					TEXT("Parent CustomizableObject %s has no base Object node; parent chain cannot be traversed"),
					*Current->GetPathName());
				return false;
			}

			if (Parent == nullptr)
			{
				OutRoot = Current;
				return true;
			}
			Current = Parent;
		}

		OutError = TEXT("Parent CustomizableObject chain exceeded the maximum depth");
		return false;
	}

	bool IsMutableActive()
	{
		return UCustomizableObjectSystem::IsActive();
	}

	FString GetNodeClassShortName(const UEdGraphNode* Node)
	{
		return Node != nullptr && Node->GetClass() != nullptr ? Node->GetClass()->GetName() : FString();
	}

	bool SaveAssetPackage(UObject* Asset, FString& OutError)
	{
		if (Asset == nullptr)
		{
			OutError = TEXT("Asset is null");
			return false;
		}

		UPackage* Package = Asset->GetOutermost();
		if (Package == nullptr)
		{
			OutError = TEXT("Asset has no package");
			return false;
		}

		const FString PackageName = Package->GetName();
		const FString PackageFilename = FPackageName::LongPackageNameToFilename(
			PackageName, FPackageName::GetAssetPackageExtension());
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		if (!UPackage::SavePackage(Package, Asset, *PackageFilename, SaveArgs))
		{
			OutError = FString::Printf(TEXT("Failed to save package: %s"), *PackageName);
			return false;
		}
		return true;
	}

	void NotifyModified(UObject* Asset)
	{
		if (Asset != nullptr)
		{
			FCortexEditorUtils::NotifyAssetModified(Asset);
		}
	}

	bool TryGetStringFieldOrError(
		const TSharedPtr<FJsonObject>& Params,
		const FString& Field,
		FString& OutValue,
		FString& OutError)
	{
		if (!Params.IsValid() || !Params->TryGetStringField(Field, OutValue) || OutValue.IsEmpty())
		{
			OutError = FString::Printf(TEXT("%s is required"), *Field);
			return false;
		}
		return true;
	}

	FString FormatSecondsNow()
	{
		return FString::Printf(TEXT("%.3f"), FPlatformTime::Seconds());
	}

	FCortexCOTransaction::FCortexCOTransaction(const FString& Title, const TArray<UObject*>& ObjectsToSnapshot)
	{
		SnapshotDirtyFlags(ObjectsToSnapshot);
		SnapshotPinNames(ObjectsToSnapshot);
		Transaction = new FScopedTransaction(FText::FromString(Title));
	}

	FCortexCOTransaction::~FCortexCOTransaction()
	{
		if (Transaction != nullptr)
		{
			// Default destruction commits; callers that need rollback call Rollback() first.
			delete Transaction;
			Transaction = nullptr;
		}
	}

	void FCortexCOTransaction::SnapshotDirtyFlags(const TArray<UObject*>& ObjectsToSnapshot)
	{
		for (UObject* Object : ObjectsToSnapshot)
		{
			UPackage* Package = Object != nullptr ? Object->GetOutermost() : nullptr;
			if (Package == nullptr)
			{
				continue;
			}
			if (DirtyFlags.ContainsByPredicate([Package](const TPair<TWeakObjectPtr<UPackage>, bool>& Entry)
			{
				return Entry.Key.Get() == Package;
			}))
			{
				continue;
			}
			DirtyFlags.Emplace(Package, Package->IsDirty());
		}
	}

	void FCortexCOTransaction::Commit()
	{
		if (bClosed)
		{
			return;
		}
		if (Transaction != nullptr)
		{
			delete Transaction;
			Transaction = nullptr;
		}
		PinNamesByNode.Reset();
		bClosed = true;
	}

	void FCortexCOTransaction::CancelNoMutation()
	{
		if (bClosed)
		{
			return;
		}
		if (Transaction != nullptr)
		{
			Transaction->Cancel();
			delete Transaction;
			Transaction = nullptr;
		}
		PinNamesByNode.Reset();
		bClosed = true;
	}

	bool FCortexCOTransaction::Rollback()
	{
		if (bClosed)
		{
			return false;
		}

		if (Transaction != nullptr)
		{
			delete Transaction;
			Transaction = nullptr;
		}

		bool bUndone = false;
		if (GEditor != nullptr)
		{
			bUndone = GEditor->UndoTransaction(false);
		}
		RestorePinNames();

		for (const TPair<TWeakObjectPtr<UPackage>, bool>& Entry : DirtyFlags)
		{
			if (UPackage* Package = Entry.Key.Get())
			{
				Package->SetDirtyFlag(Entry.Value);
			}
		}

		bClosed = true;
		return bUndone;
	}

	void FCortexCOTransaction::SnapshotPinNames(const TArray<UObject*>& ObjectsToSnapshot)
	{
		for (UObject* Object : ObjectsToSnapshot)
		{
			UCustomizableObject* CustomizableObject = Cast<UCustomizableObject>(Object);
			if (CustomizableObject == nullptr)
			{
				continue;
			}
			UEdGraph* Graph = GetSourceGraph(CustomizableObject);
			if (Graph == nullptr)
			{
				continue;
			}
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node == nullptr)
				{
					continue;
				}
				TMap<FGuid, FPinNaming>& Names = PinNamesByNode.FindOrAdd(Node);
				for (UEdGraphPin* Pin : Node->Pins)
				{
					if (Pin != nullptr)
					{
						Names.Add(Pin->PinId, FPinNaming{ Pin->PinName, Pin->PinType.PinCategory, Pin->PinType.PinSubCategory });
					}
				}
			}
		}
	}

	void FCortexCOTransaction::RestorePinNames()
	{
		// UEdGraphPin transaction serialization compares PinName to PinType.PinCategory
		// with an FName (case-insensitive) equality, so a pin named "Object" for category
		// "object" reloads as lowercase, and a category can come back with another casing
		// ("enum" as "Enum"), which changes the graph fingerprint. Restore the pre-call
		// casing of the name and the type after undo.
		for (TPair<TWeakObjectPtr<UObject>, TMap<FGuid, FPinNaming>>& Entry : PinNamesByNode)
		{
			UEdGraphNode* Node = Cast<UEdGraphNode>(Entry.Key.Get());
			if (Node == nullptr)
			{
				continue;
			}
			for (UEdGraphPin* Pin : Node->Pins)
			{
				if (Pin == nullptr)
				{
					continue;
				}
				if (const FPinNaming* Saved = Entry.Value.Find(Pin->PinId))
				{
					Pin->PinName = Saved->Name;
					Pin->PinType.PinCategory = Saved->Category;
					Pin->PinType.PinSubCategory = Saved->SubCategory;
				}
			}
		}
		PinNamesByNode.Reset();
	}
}
