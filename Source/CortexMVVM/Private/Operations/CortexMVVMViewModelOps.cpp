#include "Operations/CortexMVVMViewModelOps.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "CortexMVVMErrorCodes.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "EdGraphSchema_K2.h"
#include "Components/Widget.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Editor.h"
#include "FieldNotificationDeclaration.h"
#include "INotifyFieldValueChanged.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "MVVMViewModelBase.h"
#include "Operations/CortexMVVMCommon.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"

namespace CortexMVVM
{
	namespace
	{
		/** Resolve a user-facing viewmodel property type; array<T> makes an array of T. Null category means unresolved. */
		bool ResolvePropertyType(const FString& InType, FEdGraphPinType& OutType)
		{
			FString TypeText = InType.TrimStartAndEnd();
			bool bArray = false;
			if (TypeText.StartsWith(TEXT("array<")) && TypeText.EndsWith(TEXT(">")))
			{
				bArray = true;
				TypeText = TypeText.Mid(6, TypeText.Len() - 7).TrimStartAndEnd();
			}

			FEdGraphPinType PinType;
			if (TypeText == TEXT("bool"))
			{
				PinType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
			}
			else if (TypeText == TEXT("int") || TypeText == TEXT("int32"))
			{
				PinType.PinCategory = UEdGraphSchema_K2::PC_Int;
			}
			else if (TypeText == TEXT("float"))
			{
				PinType.PinCategory = UEdGraphSchema_K2::PC_Real;
				PinType.PinSubCategory = UEdGraphSchema_K2::PC_Float;
			}
			else if (TypeText == TEXT("double"))
			{
				PinType.PinCategory = UEdGraphSchema_K2::PC_Real;
				PinType.PinSubCategory = UEdGraphSchema_K2::PC_Double;
			}
			else if (TypeText == TEXT("string") || TypeText == TEXT("FString"))
			{
				PinType.PinCategory = UEdGraphSchema_K2::PC_String;
			}
			else if (TypeText == TEXT("name") || TypeText == TEXT("FName"))
			{
				PinType.PinCategory = UEdGraphSchema_K2::PC_Name;
			}
			else if (TypeText == TEXT("text") || TypeText == TEXT("FText"))
			{
				PinType.PinCategory = UEdGraphSchema_K2::PC_Text;
			}
			else if (UClass* ObjectClass = FindFirstObject<UClass>(*TypeText, EFindFirstObjectOptions::NativeFirst))
			{
				PinType.PinCategory = UEdGraphSchema_K2::PC_Object;
				PinType.PinSubCategoryObject = ObjectClass;
			}
			else if (UScriptStruct* Struct = FindFirstObject<UScriptStruct>(*TypeText, EFindFirstObjectOptions::NativeFirst))
			{
				PinType.PinCategory = UEdGraphSchema_K2::PC_Struct;
				PinType.PinSubCategoryObject = Struct;
			}
			else
			{
				return false;
			}

			if (bArray)
			{
				PinType.ContainerType = EPinContainerType::Array;
			}
			OutType = PinType;
			return true;
		}

		FString FriendlyPropertyType(const FEdGraphPinType& PinType)
		{
			FString Base;
			const FName Category = PinType.PinCategory;
			if (Category == UEdGraphSchema_K2::PC_Boolean)
			{
				Base = TEXT("bool");
			}
			else if (Category == UEdGraphSchema_K2::PC_Int)
			{
				Base = TEXT("int");
			}
			else if (Category == UEdGraphSchema_K2::PC_Real)
			{
				Base = PinType.PinSubCategory == UEdGraphSchema_K2::PC_Double ? TEXT("double") : TEXT("float");
			}
			else if (Category == UEdGraphSchema_K2::PC_String)
			{
				Base = TEXT("string");
			}
			else if (Category == UEdGraphSchema_K2::PC_Name)
			{
				Base = TEXT("name");
			}
			else if (Category == UEdGraphSchema_K2::PC_Text)
			{
				Base = TEXT("text");
			}
			else if (const UObject* SubObject = PinType.PinSubCategoryObject.Get())
			{
				Base = SubObject->GetName();
			}
			else
			{
				Base = Category.ToString();
			}
			return PinType.ContainerType == EPinContainerType::Array ? FString::Printf(TEXT("array<%s>"), *Base) : Base;
		}

		bool IsFieldNotifyRegistered(UClass* Class, FName FieldName)
		{
			if (Class == nullptr)
			{
				return false;
			}
			const INotifyFieldValueChanged* Notifier = Cast<INotifyFieldValueChanged>(Class->GetDefaultObject());
			if (Notifier == nullptr)
			{
				return false;
			}
			bool bFound = false;
			Notifier->GetFieldNotificationDescriptor().ForEachField(
				Class,
				[&bFound, FieldName](UE::FieldNotification::FFieldId FieldId)
				{
					if (FieldId.GetName() == FieldName)
					{
						bFound = true;
						return false;
					}
					return true;
				});
			return bFound;
		}
	}

	FCortexCommandResult CreateViewModel(const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCommandResult Error;
		FString AssetPath;
		if (!RequireString(Params, TEXT("asset_path"), AssetPath, Error))
		{
			return Error;
		}
		FString ParentReference;
		bool bHasParent = false;
		if (!OptionalString(Params, TEXT("parent"), ParentReference, bHasParent, Error))
		{
			return Error;
		}
		bool bSave = true;
		if (!OptionalBool(Params, TEXT("save"), bSave, Error))
		{
			return Error;
		}

		UClass* ParentClass = UMVVMViewModelBase::StaticClass();
		if (bHasParent)
		{
			ParentClass = ResolveViewModelClass(ParentReference, Error);
			if (ParentClass == nullptr)
			{
				return Error;
			}
		}
		if (!FKismetEditorUtilities::CanCreateBlueprintOfClass(ParentClass))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidParentClass,
				FString::Printf(TEXT("A Blueprint cannot be created from %s"), *ParentClass->GetName()));
		}

		const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
		if (!FPackageName::IsValidLongPackageName(PackageName))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("asset_path must be a /Game/... asset path: %s"), *AssetPath));
		}
		if (FPackageName::DoesPackageExist(PackageName) || FindPackage(nullptr, *PackageName) != nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::BlueprintAlreadyExists,
				FString::Printf(TEXT("Asset already exists: %s"), *PackageName));
		}
		const FString AssetName = FPackageName::GetShortName(PackageName);

		const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("Cortex: Create viewmodel %s"), *AssetName)));
		UPackage* Package = CreatePackage(*PackageName);
		UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
			ParentClass,
			Package,
			FName(*AssetName),
			BPTYPE_Normal,
			UBlueprint::StaticClass(),
			UBlueprintGeneratedClass::StaticClass(),
			FName(TEXT("CortexMVVM")));
		if (Blueprint == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::SerializationError,
				FString::Printf(TEXT("Failed to create a viewmodel Blueprint at %s"), *PackageName));
		}
		FAssetRegistryModule::AssetCreated(Blueprint);
		Package->MarkPackageDirty();
		FKismetEditorUtilities::CompileBlueprint(Blueprint);

		if (bSave && !SaveBlueprint(Blueprint, Error))
		{
			return Error;
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Data->SetStringField(TEXT("class_path"), Blueprint->GeneratedClass != nullptr ? Blueprint->GeneratedClass->GetPathName() : FString());
		Data->SetStringField(TEXT("parent_class"), ParentClass->GetPathName());
		Data->SetBoolField(TEXT("saved"), bSave);
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult AddProperty(const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCommandResult Error;
		FString ViewModelPath;
		FString NameText;
		FString TypeText;
		if (!RequireString(Params, TEXT("viewmodel"), ViewModelPath, Error)
			|| !RequireString(Params, TEXT("name"), NameText, Error)
			|| !RequireString(Params, TEXT("type"), TypeText, Error))
		{
			return Error;
		}
		bool bNotify = true;
		bool bSave = false;
		if (!OptionalBool(Params, TEXT("notify"), bNotify, Error) || !OptionalBool(Params, TEXT("save"), bSave, Error))
		{
			return Error;
		}

		UBlueprint* Blueprint = LoadBlueprintAsset(ViewModelPath, Error);
		if (Blueprint == nullptr)
		{
			return Error;
		}
		if (Blueprint->ParentClass == nullptr || Blueprint->ParentClass->IsChildOf(UWidget::StaticClass())
			|| !Blueprint->ParentClass->ImplementsInterface(UNotifyFieldValueChanged::StaticClass()))
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::ViewModelNotFound,
				FString::Printf(TEXT("%s is not a viewmodel Blueprint (its parent class does not notify field changes)"), *ViewModelPath));
		}

		const FName Name(*NameText);
		if (!FName::IsValidXName(NameText, INVALID_OBJECTNAME_CHARACTERS) || NameText.Contains(TEXT(" ")))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("'%s' is not a valid property name"), *NameText));
		}
		const bool bExists = FBlueprintEditorUtils::FindNewVariableIndex(Blueprint, Name) != INDEX_NONE
			|| (Blueprint->SkeletonGeneratedClass != nullptr && Blueprint->SkeletonGeneratedClass->FindPropertyByName(Name) != nullptr);
		if (bExists)
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::PropertyExists,
				FString::Printf(TEXT("Viewmodel %s already has a property or variable '%s'"), *Blueprint->GetName(), *NameText));
		}

		FEdGraphPinType PinType;
		if (!ResolvePropertyType(TypeText, PinType))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(
					TEXT("Unknown property type '%s'. Use bool, int, float, double, string, name, text, a class or struct name, or array<T>"),
					*TypeText));
		}

		const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("Cortex: Add viewmodel property %s"), *NameText)));
		Blueprint->Modify();
		if (!FBlueprintEditorUtils::AddMemberVariable(Blueprint, Name, PinType))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("The engine refused to add variable '%s'"), *NameText));
		}
		if (bNotify)
		{
			// The same metadata the Blueprint details "Field Notify" checkbox writes; the generated setter then broadcasts.
			FBlueprintEditorUtils::SetBlueprintVariableMetaData(Blueprint, Name, nullptr, FBlueprintMetadata::MD_FieldNotify, TEXT(""));
		}
		FKismetEditorUtilities::CompileBlueprint(Blueprint);

		const bool bRegistered = IsFieldNotifyRegistered(Blueprint->GeneratedClass, Name);
		if (bNotify && !bRegistered)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::VerificationFailed,
				FString::Printf(
					TEXT("Property '%s' was added with Field Notify but the compiled class does not register it as a notifiable field"),
					*NameText));
		}
		if (bSave && !SaveBlueprint(Blueprint, Error))
		{
			return Error;
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("viewmodel"), Blueprint->GetPathName());
		Data->SetStringField(TEXT("name"), NameText);
		Data->SetStringField(TEXT("type"), FriendlyPropertyType(PinType));
		Data->SetBoolField(TEXT("notify"), bNotify);
		Data->SetBoolField(TEXT("field_notify_registered"), bRegistered);
		Data->SetStringField(TEXT("compile_status"), BlueprintStatusName(static_cast<uint8>(Blueprint->Status)));
		Data->SetBoolField(TEXT("saved"), bSave);
		return FCortexCommandRouter::Success(Data);
	}
}
