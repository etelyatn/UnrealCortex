// Issue 444: data user-defined struct (UDS) and enum (UDE) creation and editing commands.

#include "Misc/AutomationTest.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexCommandRouter.h"
#include "CortexDataCommandHandler.h"
#include "CortexDataTypeReplacementTestTypes.h"
#include "CortexTypes.h"
#include "Operations/CortexDataUserTypeOps.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/DataAsset.h"
#include "Engine/DataTable.h"
#include "Engine/UserDefinedEnum.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/StructureEditorUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "PackageTools.h"
#include "StructUtils/UserDefinedStruct.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UnrealType.h"
#include "UserDefinedStructure/UserDefinedStructEditorData.h"

namespace CortexIssue444DataTest
{
	inline void ResetUndoHistory444()
	{
		if (GEditor != nullptr && GEditor->Trans != nullptr)
		{
			GEditor->Trans->Reset(FText::FromString(TEXT("Retire issue 444 test fixture")));
		}
	}

	inline TSharedPtr<FJsonObject> MakeField444(
		const FString& Name,
		const FString& Type,
		const FString& Default = FString(),
		const FString& Tooltip = FString())
	{
		TSharedPtr<FJsonObject> Field = MakeShared<FJsonObject>();
		Field->SetStringField(TEXT("name"), Name);
		Field->SetStringField(TEXT("type"), Type);
		if (!Default.IsEmpty())
		{
			Field->SetStringField(TEXT("default"), Default);
		}
		if (!Tooltip.IsEmpty())
		{
			Field->SetStringField(TEXT("tooltip"), Tooltip);
		}
		return Field;
	}

	inline TSharedPtr<FJsonObject> MakeValue444(const FString& Name, const FString& DisplayName = FString())
	{
		TSharedPtr<FJsonObject> Value = MakeShared<FJsonObject>();
		Value->SetStringField(TEXT("name"), Name);
		if (!DisplayName.IsEmpty())
		{
			Value->SetStringField(TEXT("display_name"), DisplayName);
		}
		return Value;
	}

	inline TArray<TSharedPtr<FJsonValue>> FieldArray444(std::initializer_list<TSharedPtr<FJsonObject>> Fields)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const TSharedPtr<FJsonObject>& Field : Fields)
		{
			Values.Add(MakeShared<FJsonValueObject>(Field));
		}
		return Values;
	}

	inline TArray<TSharedPtr<FJsonValue>> StringArray444(std::initializer_list<FString> Strings)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FString& String : Strings)
		{
			Values.Add(MakeShared<FJsonValueString>(String));
		}
		return Values;
	}

	inline TArray<TSharedPtr<FJsonObject>> Objects444(const TSharedPtr<FJsonObject>& Data, const TCHAR* Field)
	{
		TArray<TSharedPtr<FJsonObject>> Out;
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (Data.IsValid() && Data->TryGetArrayField(Field, Values) && Values != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				if (Value.IsValid() && Value->Type == EJson::Object)
				{
					Out.Add(Value->AsObject());
				}
			}
		}
		return Out;
	}

	inline TArray<FString> Strings444(const TSharedPtr<FJsonObject>& Data, const TCHAR* Field)
	{
		TArray<FString> Out;
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (Data.IsValid() && Data->TryGetArrayField(Field, Values) && Values != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				if (Value.IsValid())
				{
					FString String;
					if (Value->TryGetString(String))
					{
						Out.Add(String);
					}
				}
			}
		}
		return Out;
	}

	inline TSharedPtr<FJsonObject> FindNamed444(
		const TArray<TSharedPtr<FJsonObject>>& Entries,
		const TCHAR* KeyField,
		const FString& KeyValue)
	{
		for (const TSharedPtr<FJsonObject>& Entry : Entries)
		{
			FString Value;
			if (Entry.IsValid() && Entry->TryGetStringField(KeyField, Value) && Value == KeyValue)
			{
				return Entry;
			}
		}
		return nullptr;
	}

	inline bool ContainsPath444(const TArray<TSharedPtr<FJsonObject>>& Entries, const FString& Path, const TCHAR* Field = TEXT("asset_path"))
	{
		for (const TSharedPtr<FJsonObject>& Entry : Entries)
		{
			FString Value;
			if (Entry.IsValid() && Entry->TryGetStringField(Field, Value) && Value == Path)
			{
				return true;
			}
		}
		return false;
	}

	/** Saved assets under /Game/Temp/Issue444_<8 hex>; everything is retired when the fixture goes out of scope. */
	struct FFixture444
	{
		FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
		FString Dir = FString::Printf(TEXT("/Game/Temp/Issue444_%s"), *Suffix);
		bool bCleaned = false;

		FFixture444() = default;
		FFixture444(const FFixture444&) = delete;
		FFixture444& operator=(const FFixture444&) = delete;

		~FFixture444()
		{
			Cleanup();
		}

		FString PackagePath(const FString& Name) const
		{
			return FString::Printf(TEXT("%s/%s"), *Dir, *Name);
		}

		FString ObjectPath(const FString& Name) const
		{
			return FString::Printf(TEXT("%s/%s.%s"), *Dir, *Name, *Name);
		}

		static FCortexCommandRouter MakeRouter()
		{
			FCortexCommandRouter Router;
			Router.RegisterDomain(
				TEXT("data"),
				TEXT("Cortex Data"),
				TEXT("1.0.1"),
				MakeShared<FCortexDataCommandHandler>());
			return Router;
		}

		void SaveAsset444(UObject* Asset)
		{
			if (Asset == nullptr)
			{
				return;
			}
			UPackage* Package = Asset->GetOutermost();
			const FString Filename = FPackageName::LongPackageNameToFilename(
				Package->GetName(), FPackageName::GetAssetPackageExtension());
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
			FSavePackageArgs SaveArgs;
			SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			SaveArgs.SaveFlags = SAVE_NoError;
			UPackage::SavePackage(Package, Asset, *Filename, SaveArgs);
			IAssetRegistry::GetChecked().ScanFilesSynchronous({ Filename }, true);
		}

		void SaveBlueprint444(UBlueprint* Blueprint)
		{
			SaveAsset444(Blueprint);
		}

		UBlueprint* MakeBlueprintWithEnumVariable(
			const FString& Name,
			UEnum* Enum,
			const FName VariableName,
			const FString& Default)
		{
			UPackage* Package = CreatePackage(*PackagePath(Name));
			UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
				AActor::StaticClass(),
				Package,
				FName(*Name),
				BPTYPE_Normal,
				UBlueprint::StaticClass(),
				UBlueprintGeneratedClass::StaticClass(),
				NAME_None);
			if (Blueprint != nullptr)
			{
				FEdGraphPinType Type;
				Type.PinCategory = UEdGraphSchema_K2::PC_Byte;
				Type.PinSubCategoryObject = Enum;
				FBlueprintEditorUtils::AddMemberVariable(Blueprint, VariableName, Type, Default);
				FKismetEditorUtilities::CompileBlueprint(Blueprint);
				SaveBlueprint444(Blueprint);
			}
			return Blueprint;
		}

		UBlueprint* MakeDataAssetBlueprintClassWithEnumVariable(
			const FString& Name,
			UEnum* Enum,
			const FName VariableName,
			const FString& Default)
		{
			UPackage* Package = CreatePackage(*PackagePath(Name));
			UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
				UDataAsset::StaticClass(),
				Package,
				FName(*Name),
				BPTYPE_Normal,
				UBlueprint::StaticClass(),
				UBlueprintGeneratedClass::StaticClass(),
				NAME_None);
			if (Blueprint != nullptr)
			{
				FEdGraphPinType Type;
				Type.PinCategory = UEdGraphSchema_K2::PC_Byte;
				Type.PinSubCategoryObject = Enum;
				FBlueprintEditorUtils::AddMemberVariable(Blueprint, VariableName, Type, Default);
				FKismetEditorUtilities::CompileBlueprint(Blueprint);
				SaveBlueprint444(Blueprint);
			}
			return Blueprint;
		}

		UBlueprint* MakeDataAssetBlueprintClassWithEnumArrayVariable(
			const FString& Name,
			UEnum* Enum,
			const FName VariableName)
		{
			UPackage* Package = CreatePackage(*PackagePath(Name));
			UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
				UDataAsset::StaticClass(),
				Package,
				FName(*Name),
				BPTYPE_Normal,
				UBlueprint::StaticClass(),
				UBlueprintGeneratedClass::StaticClass(),
				NAME_None);
			if (Blueprint != nullptr)
			{
				FEdGraphPinType Type;
				Type.PinCategory = UEdGraphSchema_K2::PC_Byte;
				Type.PinSubCategoryObject = Enum;
				Type.ContainerType = EPinContainerType::Array;
				FBlueprintEditorUtils::AddMemberVariable(Blueprint, VariableName, Type, FString());
				FKismetEditorUtilities::CompileBlueprint(Blueprint);
				SaveBlueprint444(Blueprint);
			}
			return Blueprint;
		}

		UBlueprint* MakeDataAssetBlueprintClassWithEnumMapVariable(
			const FString& Name,
			UEnum* Enum,
			const FName VariableName)
		{
			UPackage* Package = CreatePackage(*PackagePath(Name));
			UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
				UDataAsset::StaticClass(),
				Package,
				FName(*Name),
				BPTYPE_Normal,
				UBlueprint::StaticClass(),
				UBlueprintGeneratedClass::StaticClass(),
				NAME_None);
			if (Blueprint != nullptr)
			{
				FEdGraphPinType Type;
				Type.PinCategory = UEdGraphSchema_K2::PC_Byte;
				Type.PinSubCategoryObject = Enum;
				Type.ContainerType = EPinContainerType::Map;
				Type.PinValueType.TerminalCategory = UEdGraphSchema_K2::PC_Int;
				FBlueprintEditorUtils::AddMemberVariable(Blueprint, VariableName, Type, FString());
				FKismetEditorUtilities::CompileBlueprint(Blueprint);
				SaveBlueprint444(Blueprint);
			}
			return Blueprint;
		}

		UBlueprint* MakeBlueprintWithStructVariable(const FString& Name, UScriptStruct* Struct, FName VariableName)
		{
			UPackage* Package = CreatePackage(*PackagePath(Name));
			UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
				AActor::StaticClass(),
				Package,
				FName(*Name),
				BPTYPE_Normal,
				UBlueprint::StaticClass(),
				UBlueprintGeneratedClass::StaticClass(),
				NAME_None);
			if (Blueprint != nullptr)
			{
				FEdGraphPinType Type;
				Type.PinCategory = UEdGraphSchema_K2::PC_Struct;
				Type.PinSubCategoryObject = Struct;
				FBlueprintEditorUtils::AddMemberVariable(Blueprint, VariableName, Type, FString());
				FKismetEditorUtilities::CompileBlueprint(Blueprint);
			}
			return Blueprint;
		}

		UBlueprint* MakeDataAssetBlueprintClass(const FString& Name, UScriptStruct* PayloadStruct)
		{
			UPackage* Package = CreatePackage(*PackagePath(Name));
			UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
				UDataAsset::StaticClass(),
				Package,
				FName(*Name),
				BPTYPE_Normal,
				UBlueprint::StaticClass(),
				UBlueprintGeneratedClass::StaticClass(),
				NAME_None);
			if (Blueprint != nullptr)
			{
				FEdGraphPinType Type;
				Type.PinCategory = UEdGraphSchema_K2::PC_Struct;
				Type.PinSubCategoryObject = PayloadStruct;
				FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Payload"), Type, FString());
				FKismetEditorUtilities::CompileBlueprint(Blueprint);
				SaveBlueprint444(Blueprint);
			}
			return Blueprint;
		}

		static bool UnloadPackages444(const TArray<FString>& ObjectPaths)
		{
			TArray<UPackage*> Packages;
			for (const FString& Path : ObjectPaths)
			{
				const FString PackageName = FPackageName::ObjectPathToPackageName(Path);
				if (UPackage* Package = FindPackage(nullptr, *PackageName))
				{
					Packages.AddUnique(Package);
				}
			}
			if (Packages.Num() == 0)
			{
				return true;
			}
			ResetUndoHistory444();
			FText Error;
			return UPackageTools::UnloadPackages(Packages, Error, true);
		}

		void Cleanup()
		{
			if (bCleaned)
			{
				return;
			}
			bCleaned = true;

			IAssetRegistry::GetChecked().WaitForCompletion();
			ResetUndoHistory444();

			TArray<UObject*> Retired;
			for (TObjectIterator<UObject> It; It; ++It)
			{
				UObject* Object = *It;
				if (Object && Object->IsAsset() && Object->GetOutermost()->GetName().StartsWith(Dir))
				{
					Retired.Add(Object);
				}
			}
			for (UObject* Asset : Retired)
			{
				Asset->GetOutermost()->ClearDirtyFlag();
				if (UBlueprint* Blueprint = Cast<UBlueprint>(Asset))
				{
					if (Blueprint->GeneratedClass)
					{
						Blueprint->GeneratedClass->MarkAsGarbage();
					}
					if (Blueprint->SkeletonGeneratedClass)
					{
						Blueprint->SkeletonGeneratedClass->MarkAsGarbage();
					}
				}
				Asset->ClearFlags(RF_Public | RF_Standalone);
				Asset->MarkAsGarbage();
			}
			CollectGarbage(RF_NoFlags);

			const FString AbsDir = FPaths::ConvertRelativePathToFull(
				FPaths::ProjectContentDir() / TEXT("Temp") / FString::Printf(TEXT("Issue444_%s"), *Suffix));
			TArray<FString> Files;
			IFileManager::Get().FindFilesRecursive(Files, *AbsDir, TEXT("*.uasset"), true, false);
			for (int32 Attempt = 0; Attempt < 50 && IFileManager::Get().DirectoryExists(*AbsDir); ++Attempt)
			{
				IFileManager::Get().DeleteDirectory(*AbsDir, false, true);
				if (IFileManager::Get().DirectoryExists(*AbsDir))
				{
					FlushAsyncLoading();
					FPlatformProcess::Sleep(0.02f);
				}
			}
			if (Files.Num() > 0)
			{
				IAssetRegistry::GetChecked().ScanModifiedAssetFiles(Files);
			}
		}
	};

	inline TSharedPtr<FJsonObject> CreateStructParams444(
		const FString& AssetPath,
		std::initializer_list<TSharedPtr<FJsonObject>> Fields,
		const bool bDryRun = false)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		if (Fields.size() > 0)
		{
			Params->SetArrayField(TEXT("fields"), FieldArray444(Fields));
		}
		if (bDryRun)
		{
			Params->SetBoolField(TEXT("dry_run"), true);
		}
		return Params;
	}

	inline TArray<TSharedPtr<FJsonObject>> GetStructFields444(FCortexCommandRouter& Router, const FString& AssetPath)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		const FCortexCommandResult Result = Router.Execute(TEXT("data.get_user_struct"), Params);
		return Objects444(Result.Data, TEXT("fields"));
	}

	inline TArray<TSharedPtr<FJsonObject>> GetEnumValues444(FCortexCommandRouter& Router, const FString& AssetPath)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		const FCortexCommandResult Result = Router.Execute(TEXT("data.get_user_enum"), Params);
		return Objects444(Result.Data, TEXT("values"));
	}

	inline FString FieldPropertyName444(const TArray<TSharedPtr<FJsonObject>>& Fields, const FString& Name)
	{
		if (const TSharedPtr<FJsonObject> Entry = FindNamed444(Fields, TEXT("name"), Name))
		{
			return Entry->GetStringField(TEXT("property_name"));
		}
		return FString();
	}

	inline int64 FieldGuid444(const TArray<TSharedPtr<FJsonObject>>& Fields, const FString& Name, FString& OutGuid)
	{
		if (const TSharedPtr<FJsonObject> Entry = FindNamed444(Fields, TEXT("name"), Name))
		{
			OutGuid = Entry->GetStringField(TEXT("guid"));
			return OutGuid.IsEmpty() ? 0 : 1;
		}
		return 0;
	}

	inline UObject* LoadAsset444(const FString& ObjectPath)
	{
		const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
		if (FindPackage(nullptr, *PackageName) == nullptr && !FPackageName::DoesPackageExist(PackageName))
		{
			return nullptr;
		}
		return LoadObject<UObject>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}

	inline bool ReadEnumRaw444(const FProperty* Property, const void* ValuePtr, int64& OutValue)
	{
		if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Property))
		{
			const FNumericProperty* Underlying = EnumProp->GetUnderlyingProperty();
			if (Underlying != nullptr)
			{
				OutValue = Underlying->GetSignedIntPropertyValue(ValuePtr);
				return true;
			}
		}
		if (const FByteProperty* ByteProp = CastField<FByteProperty>(Property))
		{
			OutValue = static_cast<int64>(ByteProp->GetUnsignedIntPropertyValue(ValuePtr));
			return true;
		}
		return false;
	}

	inline bool SetEnumRaw444(FProperty* Property, void* ValuePtr, int64 Value)
	{
		if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Property))
		{
			if (const FNumericProperty* Underlying = EnumProp->GetUnderlyingProperty())
			{
				Underlying->SetIntPropertyValue(ValuePtr, Value);
				return true;
			}
		}
		if (const FByteProperty* ByteProp = CastField<FByteProperty>(Property))
		{
			ByteProp->SetIntPropertyValue(ValuePtr, Value);
			return true;
		}
		return false;
	}

	inline bool ReadTableRowEnum444(UDataTable* Table, const FName RowName, const FString& PropertyName, int64& OutValue)
	{
		if (Table == nullptr || Table->GetRowStruct() == nullptr)
		{
			return false;
		}
		uint8* Row = Table->GetRowMap().FindRef(RowName);
		if (Row == nullptr)
		{
			return false;
		}
		const FProperty* Property = FindFProperty<FProperty>(Table->GetRowStruct(), FName(*PropertyName));
		if (Property == nullptr)
		{
			return false;
		}
		return ReadEnumRaw444(Property, Property->ContainerPtrToValuePtr<void>(Row), OutValue);
	}

	inline int64 ReadObjectByte444(UObject* Object, FName VariableName)
	{
		if (Object == nullptr)
		{
			return -1;
		}
		const FProperty* Property = FindFProperty<FProperty>(Object->GetClass(), VariableName);
		FByteProperty* ByteProp = const_cast<FByteProperty*>(CastField<FByteProperty>(Property));
		if (ByteProp == nullptr)
		{
			return -1;
		}
		return static_cast<int64>(ByteProp->GetUnsignedIntPropertyValue(ByteProp->ContainerPtrToValuePtr<void>(Object)));
	}

	inline int64 ReadBlueprintByteCdo444(UBlueprint* Blueprint, FName VariableName)
	{
		return Blueprint != nullptr && Blueprint->GeneratedClass != nullptr
			? ReadObjectByte444(Blueprint->GeneratedClass->GetDefaultObject(), VariableName)
			: -1;
	}

	inline bool SetObjectByte444(UObject* Object, FName VariableName, int64 Value)
	{
		if (Object == nullptr)
		{
			return false;
		}
		FProperty* Property = FindFProperty<FProperty>(Object->GetClass(), VariableName);
		return Property != nullptr && SetEnumRaw444(Property, Property->ContainerPtrToValuePtr<void>(Object), Value);
	}

	inline int64 ReadEnumArrayElement444(UObject* Object, FName VariableName, int32 Index)
	{
		if (Object == nullptr)
		{
			return -1;
		}
		FArrayProperty* ArrayProp = FindFProperty<FArrayProperty>(Object->GetClass(), VariableName);
		if (ArrayProp == nullptr)
		{
			return -1;
		}
		FScriptArrayHelper Helper(ArrayProp, ArrayProp->ContainerPtrToValuePtr<void>(Object));
		if (!Helper.IsValidIndex(Index))
		{
			return -1;
		}
		int64 Raw = -1;
		return ReadEnumRaw444(ArrayProp->Inner, Helper.GetRawPtr(Index), Raw) ? Raw : -1;
	}

	inline int64 ReadUdsDefaultInt444(UUserDefinedStruct* Struct, const FString& PropertyName)
	{
		if (Struct == nullptr || Struct->Status != UDSS_UpToDate)
		{
			return -1;
		}
		const FIntProperty* Property = FindFProperty<FIntProperty>(Struct, FName(*PropertyName));
		const uint8* DefaultData = Struct->GetDefaultInstance();
		if (Property == nullptr || DefaultData == nullptr)
		{
			return -1;
		}
		return static_cast<int64>(Property->GetPropertyValue_InContainer(DefaultData));
	}

	inline bool SetUdsDefaultInt444(UUserDefinedStruct* Struct, const FString& PropertyName, int32 Value)
	{
		if (Struct == nullptr || Struct->Status != UDSS_UpToDate)
		{
			return false;
		}
		FIntProperty* Property = FindFProperty<FIntProperty>(Struct, FName(*PropertyName));
		uint8* DefaultData = const_cast<uint8*>(Struct->GetDefaultInstance());
		if (Property == nullptr || DefaultData == nullptr)
		{
			return false;
		}
		Property->SetPropertyValue_InContainer(DefaultData, Value);
		if (UUserDefinedStructEditorData* EditorData = Cast<UUserDefinedStructEditorData>(Struct->EditorData))
		{
			EditorData->RefreshValuesFromDefaultInstance();
		}
		Struct->MarkPackageDirty();
		return true;
	}

	inline int64 ReadUdsDefaultEnum444(UUserDefinedStruct* Struct, const FString& PropertyName)
	{
		if (Struct == nullptr || Struct->Status != UDSS_UpToDate)
		{
			return -1;
		}
		const FProperty* Property = FindFProperty<FProperty>(Struct, FName(*PropertyName));
		const uint8* DefaultData = Struct->GetDefaultInstance();
		if (Property == nullptr || DefaultData == nullptr)
		{
			return -1;
		}
		int64 Raw = -1;
		return ReadEnumRaw444(Property, Property->ContainerPtrToValuePtr<void>(const_cast<uint8*>(DefaultData)), Raw) ? Raw : -1;
	}

	inline bool SetUdsDefaultEnum444(UUserDefinedStruct* Struct, const FString& PropertyName, int64 Value)
	{
		if (Struct == nullptr || Struct->Status != UDSS_UpToDate)
		{
			return false;
		}
		FProperty* Property = FindFProperty<FProperty>(Struct, FName(*PropertyName));
		uint8* DefaultData = const_cast<uint8*>(Struct->GetDefaultInstance());
		if (Property == nullptr || DefaultData == nullptr
			|| !SetEnumRaw444(Property, Property->ContainerPtrToValuePtr<void>(DefaultData), Value))
		{
			return false;
		}
		if (UUserDefinedStructEditorData* EditorData = Cast<UUserDefinedStructEditorData>(Struct->EditorData))
		{
			EditorData->RefreshValuesFromDefaultInstance();
		}
		Struct->MarkPackageDirty();
		return true;
	}

	inline bool SetEnumArrayElement444(UObject* Object, FName VariableName, int32 Index, int64 Value)
	{
		if (Object == nullptr)
		{
			return false;
		}
		FArrayProperty* ArrayProp = FindFProperty<FArrayProperty>(Object->GetClass(), VariableName);
		if (ArrayProp == nullptr)
		{
			return false;
		}
		FScriptArrayHelper Helper(ArrayProp, ArrayProp->ContainerPtrToValuePtr<void>(Object));
		while (Helper.Num() <= Index)
		{
			Helper.AddUninitializedValue();
		}
		return SetEnumRaw444(ArrayProp->Inner, Helper.GetRawPtr(Index), Value);
	}
}

// ---------------------------------------------------------------------------
// Create a user struct with float, FVector and a second user struct field,
// read it back, and use it as a DataTable row struct with row add/query.
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesStructCreateAndTableRowsTest,
	"Cortex.Data.UserTypes.StructCreateAndTableRows",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesStructCreateAndTableRowsTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString InnerPath = Fixture.ObjectPath(TEXT("UDS_Inner"));
	const FCortexCommandResult InnerCreate = Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(InnerPath, {
			MakeField444(TEXT("Value"), TEXT("int"), TEXT("7")),
			MakeField444(TEXT("Label"), TEXT("string"), FString(), TEXT("inner label")),
		}));
	TestTrue(TEXT("create inner user struct succeeds"), InnerCreate.bSuccess);
	if (!InnerCreate.bSuccess)
	{
		AddError(InnerCreate.ErrorMessage);
		return false;
	}

	const FString OuterPath = Fixture.ObjectPath(TEXT("UDS_Outer"));
	const FCortexCommandResult OuterCreate = Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(OuterPath, {
			MakeField444(TEXT("Speed"), TEXT("float"), TEXT("1.5")),
			MakeField444(TEXT("Offset"), TEXT("FVector")),
			MakeField444(TEXT("Inner"), InnerPath),
		}));
	TestTrue(TEXT("create outer user struct succeeds"), OuterCreate.bSuccess);
	if (!OuterCreate.bSuccess)
	{
		AddError(OuterCreate.ErrorMessage);
		return false;
	}

	const TArray<TSharedPtr<FJsonObject>> InnerFields = GetStructFields444(Router, InnerPath);
	TestEqual(TEXT("inner struct has 2 fields"), InnerFields.Num(), 2);
	const TSharedPtr<FJsonObject> InnerValue = FindNamed444(InnerFields, TEXT("name"), TEXT("Value"));
	const TSharedPtr<FJsonObject> InnerLabel = FindNamed444(InnerFields, TEXT("name"), TEXT("Label"));
	if (!TestNotNull(TEXT("inner Value field"), InnerValue.Get())
		|| !TestNotNull(TEXT("inner Label field"), InnerLabel.Get()))
	{
		return false;
	}
	TestEqual(TEXT("Value type"), InnerValue->GetStringField(TEXT("type")), TEXT("int"));
	TestEqual(TEXT("Value default"), InnerValue->GetStringField(TEXT("default")), TEXT("7"));
	TestEqual(TEXT("Label type"), InnerLabel->GetStringField(TEXT("type")), TEXT("string"));
	TestEqual(TEXT("Label tooltip"), InnerLabel->GetStringField(TEXT("tooltip")), TEXT("inner label"));
	TestTrue(TEXT("Value has a GUID"), !InnerValue->GetStringField(TEXT("guid")).IsEmpty());
	TestTrue(TEXT("Value is editable"), InnerValue->GetBoolField(TEXT("editable")));
	TestTrue(TEXT("Label has GUID-suffixed property name"), !InnerLabel->GetStringField(TEXT("property_name")).IsEmpty());

	const TArray<TSharedPtr<FJsonObject>> OuterFields = GetStructFields444(Router, OuterPath);
	TestEqual(TEXT("outer struct has 3 fields"), OuterFields.Num(), 3);
	const TSharedPtr<FJsonObject> Speed = FindNamed444(OuterFields, TEXT("name"), TEXT("Speed"));
	const TSharedPtr<FJsonObject> Offset = FindNamed444(OuterFields, TEXT("name"), TEXT("Offset"));
	const TSharedPtr<FJsonObject> Inner = FindNamed444(OuterFields, TEXT("name"), TEXT("Inner"));
	if (!TestNotNull(TEXT("Speed field"), Speed.Get())
		|| !TestNotNull(TEXT("Offset field"), Offset.Get())
		|| !TestNotNull(TEXT("Inner field"), Inner.Get()))
	{
		return false;
	}
	TestEqual(TEXT("Speed type"), Speed->GetStringField(TEXT("type")), TEXT("float"));
	TestTrue(TEXT("Speed default keeps the numeric default"), Speed->GetStringField(TEXT("default")).StartsWith(TEXT("1.5")));
	TestEqual(TEXT("Offset type is the native struct name"), Offset->GetStringField(TEXT("type")), TEXT("Vector"));
	TestEqual(TEXT("Inner type is the inner struct asset path"), Inner->GetStringField(TEXT("type")), InnerPath);

	// Use the user struct as a DataTable row struct and round-trip a row via raw property names.
	const FString TablePath = Fixture.ObjectPath(TEXT("DT_Rows"));
	TSharedPtr<FJsonObject> TableParams = MakeShared<FJsonObject>();
	TableParams->SetStringField(TEXT("table_path"), TablePath);
	TableParams->SetStringField(TEXT("row_struct"), OuterPath);
	const FCortexCommandResult TableCreate = Router.Execute(TEXT("data.create_datatable"), TableParams);
	TestTrue(TEXT("create_datatable accepts the user-defined row struct"), TableCreate.bSuccess);
	if (!TableCreate.bSuccess)
	{
		AddError(TableCreate.ErrorMessage);
		return false;
	}

	const FString SpeedProp = FieldPropertyName444(OuterFields, TEXT("Speed"));
	const FString OffsetProp = FieldPropertyName444(OuterFields, TEXT("Offset"));
	const FString InnerProp = FieldPropertyName444(OuterFields, TEXT("Inner"));
	const FString InnerValueProp = FieldPropertyName444(InnerFields, TEXT("Value"));
	const FString InnerLabelProp = FieldPropertyName444(InnerFields, TEXT("Label"));
	TestFalse(TEXT("outer property names resolved"), SpeedProp.IsEmpty() || OffsetProp.IsEmpty() || InnerProp.IsEmpty());
	TestFalse(TEXT("inner property names resolved"), InnerValueProp.IsEmpty() || InnerLabelProp.IsEmpty());

	TSharedPtr<FJsonObject> OffsetValue = MakeShared<FJsonObject>();
	OffsetValue->SetNumberField(TEXT("X"), 1.0);
	OffsetValue->SetNumberField(TEXT("Y"), 2.0);
	OffsetValue->SetNumberField(TEXT("Z"), 3.0);
	TSharedPtr<FJsonObject> InnerValueJson = MakeShared<FJsonObject>();
	InnerValueJson->SetNumberField(InnerValueProp, 42);
	InnerValueJson->SetStringField(InnerLabelProp, TEXT("nested"));

	TSharedPtr<FJsonObject> RowData = MakeShared<FJsonObject>();
	RowData->SetNumberField(SpeedProp, 3.5);
	RowData->SetObjectField(OffsetProp, OffsetValue);
	RowData->SetObjectField(InnerProp, InnerValueJson);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("table_path"), TablePath);
	AddParams->SetStringField(TEXT("row_name"), TEXT("R1"));
	AddParams->SetObjectField(TEXT("row_data"), RowData);
	const FCortexCommandResult AddResult = Router.Execute(TEXT("data.add_datatable_row"), AddParams);
	TestTrue(TEXT("add_datatable_row accepts UDS row data"), AddResult.bSuccess);
	if (!AddResult.bSuccess)
	{
		AddError(AddResult.ErrorMessage);
		return false;
	}

	TSharedPtr<FJsonObject> QueryParams = MakeShared<FJsonObject>();
	QueryParams->SetStringField(TEXT("table_path"), TablePath);
	QueryParams->SetArrayField(TEXT("row_names"), StringArray444({ TEXT("R1") }));
	const FCortexCommandResult QueryResult = Router.Execute(TEXT("data.query_datatable"), QueryParams);
	TestTrue(TEXT("query_datatable succeeds"), QueryResult.bSuccess);
	const TArray<TSharedPtr<FJsonObject>> Rows = Objects444(QueryResult.Data, TEXT("rows"));
	if (TestEqual(TEXT("one row returned"), Rows.Num(), 1))
	{
		const TSharedPtr<FJsonObject>* QueriedRowData = nullptr;
		TestTrue(TEXT("row_data present"),
			Rows[0]->TryGetObjectField(TEXT("row_data"), QueriedRowData) && QueriedRowData != nullptr);
		if (QueriedRowData != nullptr && QueriedRowData->IsValid())
		{
			double QueriedSpeed = 0.0;
			TestTrue(TEXT("Speed value round-trips"),
				(*QueriedRowData)->TryGetNumberField(SpeedProp, QueriedSpeed) && FMath::IsNearlyEqual(QueriedSpeed, 3.5));
			const TSharedPtr<FJsonObject>* QueriedOffset = nullptr;
			TestTrue(TEXT("Offset struct present"),
				(*QueriedRowData)->TryGetObjectField(OffsetProp, QueriedOffset) && QueriedOffset != nullptr);
			if (QueriedOffset != nullptr)
			{
				double X = 0.0;
				TestTrue(TEXT("Offset.X round-trips"),
					(*QueriedOffset)->TryGetNumberField(TEXT("X"), X) && FMath::IsNearlyEqual(X, 1.0));
			}
			const TSharedPtr<FJsonObject>* QueriedInner = nullptr;
			TestTrue(TEXT("Inner struct present"),
				(*QueriedRowData)->TryGetObjectField(InnerProp, QueriedInner) && QueriedInner != nullptr);
			if (QueriedInner != nullptr)
			{
				double InnerNumber = 0.0;
				FString InnerString;
				TestTrue(TEXT("Inner.Value round-trips"),
					(*QueriedInner)->TryGetNumberField(InnerValueProp, InnerNumber) && FMath::IsNearlyEqual(InnerNumber, 42.0));
				TestTrue(TEXT("Inner.Label round-trips"),
					(*QueriedInner)->TryGetStringField(InnerLabelProp, InnerString) && InnerString == TEXT("nested"));
			}
		}
	}

	return true;
}

// ---------------------------------------------------------------------------
// Add a field and rename another; existing DataTable/DataAsset instances keep
// their values (GUID preservation), and a removed field reports referencers.
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesStructEditPreservesDataTest,
	"Cortex.Data.UserTypes.StructEditPreservesData",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesStructEditPreservesDataTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_Row"));
	const FCortexCommandResult StructCreate = Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, {
			MakeField444(TEXT("Count"), TEXT("int")),
			MakeField444(TEXT("Speed"), TEXT("float")),
			MakeField444(TEXT("Label"), TEXT("string")),
		}));
	TestTrue(TEXT("struct created"), StructCreate.bSuccess);
	if (!StructCreate.bSuccess)
	{
		AddError(StructCreate.ErrorMessage);
		return false;
	}

	const TArray<TSharedPtr<FJsonObject>> FieldsBefore = GetStructFields444(Router, StructPath);
	FString SpeedGuidBefore;
	TestTrue(TEXT("Speed GUID captured"), FieldGuid444(FieldsBefore, TEXT("Speed"), SpeedGuidBefore) != 0);
	const FString CountProp = FieldPropertyName444(FieldsBefore, TEXT("Count"));
	const FString SpeedPropBefore = FieldPropertyName444(FieldsBefore, TEXT("Speed"));
	const FString LabelProp = FieldPropertyName444(FieldsBefore, TEXT("Label"));

	const FString TablePath = Fixture.ObjectPath(TEXT("DT_Row"));
	TSharedPtr<FJsonObject> TableParams = MakeShared<FJsonObject>();
	TableParams->SetStringField(TEXT("table_path"), TablePath);
	TableParams->SetStringField(TEXT("row_struct"), StructPath);
	TestTrue(TEXT("table created"), Router.Execute(TEXT("data.create_datatable"), TableParams).bSuccess);

	TSharedPtr<FJsonObject> RowData = MakeShared<FJsonObject>();
	RowData->SetNumberField(CountProp, 7);
	RowData->SetNumberField(SpeedPropBefore, 2.5);
	RowData->SetStringField(LabelProp, TEXT("alpha"));
	TSharedPtr<FJsonObject> AddRowParams = MakeShared<FJsonObject>();
	AddRowParams->SetStringField(TEXT("table_path"), TablePath);
	AddRowParams->SetStringField(TEXT("row_name"), TEXT("R1"));
	AddRowParams->SetObjectField(TEXT("row_data"), RowData);
	TestTrue(TEXT("row added"), Router.Execute(TEXT("data.add_datatable_row"), AddRowParams).bSuccess);
	UDataTable* TableAsset = [&]() -> UDataTable*
	{
		const FString PackageName = FPackageName::ObjectPathToPackageName(TablePath);
		if (!FindPackage(nullptr, *PackageName) && !FPackageName::DoesPackageExist(PackageName))
		{
			return nullptr;
		}
		return Cast<UDataTable>(LoadObject<UObject>(nullptr, *TablePath));
	}();
	if (TestNotNull(TEXT("table asset loaded"), TableAsset))
	{
		Fixture.SaveAsset444(TableAsset);
	}

	// A Blueprint DataAsset subclass holding a value of the user struct.
	UBlueprint* DataAssetClassBlueprint = Fixture.MakeDataAssetBlueprintClass(TEXT("BP_DA_Holder"), [&]() -> UScriptStruct*
	{
		const FString PackageName = FPackageName::ObjectPathToPackageName(StructPath);
		if (!FindPackage(nullptr, *PackageName) && !FPackageName::DoesPackageExist(PackageName))
		{
			return nullptr;
		}
		return LoadObject<UScriptStruct>(nullptr, *StructPath);
	}());
	if (!TestNotNull(TEXT("DataAsset class Blueprint"), DataAssetClassBlueprint)
		|| !TestNotNull(TEXT("DataAsset class generated class"), DataAssetClassBlueprint->GeneratedClass.Get()))
	{
		return false;
	}

	const FString DataAssetPath = Fixture.ObjectPath(TEXT("DA_Holder"));
	TSharedPtr<FJsonObject> Payload = MakeShared<FJsonObject>();
	Payload->SetNumberField(CountProp, 11);
	Payload->SetNumberField(SpeedPropBefore, 4.5);
	Payload->SetStringField(LabelProp, TEXT("held"));
	TSharedPtr<FJsonObject> DataAssetProperties = MakeShared<FJsonObject>();
	DataAssetProperties->SetObjectField(TEXT("Payload"), Payload);
	TSharedPtr<FJsonObject> CreateDataAssetParams = MakeShared<FJsonObject>();
	CreateDataAssetParams->SetStringField(TEXT("class_name"), DataAssetClassBlueprint->GeneratedClass->GetName());
	CreateDataAssetParams->SetStringField(TEXT("asset_path"), DataAssetPath);
	CreateDataAssetParams->SetObjectField(TEXT("properties"), DataAssetProperties);
	const FCortexCommandResult DataAssetCreate = Router.Execute(TEXT("data.create_data_asset"), CreateDataAssetParams);
	TestTrue(TEXT("DataAsset created with UDS property"), DataAssetCreate.bSuccess);
	if (!DataAssetCreate.bSuccess)
	{
		AddError(DataAssetCreate.ErrorMessage);
		return false;
	}

	// Add a field and rename another in one update.
	TSharedPtr<FJsonObject> UpdateParams = MakeShared<FJsonObject>();
	UpdateParams->SetStringField(TEXT("asset_path"), StructPath);
	UpdateParams->SetArrayField(TEXT("add"), FieldArray444({ MakeField444(TEXT("Flag"), TEXT("bool"), TEXT("true")) }));
	TSharedPtr<FJsonObject> RenameMap = MakeShared<FJsonObject>();
	RenameMap->SetStringField(TEXT("Speed"), TEXT("Velocity"));
	UpdateParams->SetObjectField(TEXT("rename"), RenameMap);
	const FCortexCommandResult UpdateResult = Router.Execute(TEXT("data.update_user_struct"), UpdateParams);
	TestTrue(TEXT("update_user_struct add+rename succeeds"), UpdateResult.bSuccess);
	if (!UpdateResult.bSuccess)
	{
		AddError(UpdateResult.ErrorMessage);
		return false;
	}

	const TArray<TSharedPtr<FJsonObject>> Operations = Objects444(UpdateResult.Data, TEXT("operations"));
	TestTrue(TEXT("add operation reported"), FindNamed444(Operations, TEXT("op"), TEXT("add")) != nullptr);
	const TSharedPtr<FJsonObject> RenameOp = [&]() -> TSharedPtr<FJsonObject>
	{
		for (const TSharedPtr<FJsonObject>& Op : Operations)
		{
			if (Op.IsValid() && Op->GetStringField(TEXT("op")) == TEXT("rename"))
			{
				return Op;
			}
		}
		return nullptr;
	}();
	TestTrue(TEXT("rename operation reported"), RenameOp.IsValid());
	if (RenameOp.IsValid())
	{
		TestEqual(TEXT("rename preserves GUID"), RenameOp->GetStringField(TEXT("guid")), SpeedGuidBefore);
	}

	const TArray<TSharedPtr<FJsonObject>> Affected = Objects444(UpdateResult.Data, TEXT("affected_assets"));
	TestTrue(TEXT("affected assets include DataTable"), ContainsPath444(Affected, TablePath));
	TestTrue(TEXT("affected assets include DataAsset"), ContainsPath444(Affected, DataAssetPath));

	const TArray<TSharedPtr<FJsonObject>> FieldsAfter = GetStructFields444(Router, StructPath);
	const TSharedPtr<FJsonObject> VelocityField = FindNamed444(FieldsAfter, TEXT("name"), TEXT("Velocity"));
	TestTrue(TEXT("renamed field present"), VelocityField.IsValid());
	if (VelocityField.IsValid())
	{
		TestEqual(TEXT("renamed field keeps GUID"), VelocityField->GetStringField(TEXT("guid")), SpeedGuidBefore);
	}
	const FString VelocityProp = FieldPropertyName444(FieldsAfter, TEXT("Velocity"));
	const FString FlagProp = FieldPropertyName444(FieldsAfter, TEXT("Flag"));
	TestFalse(TEXT("new property names resolved"), VelocityProp.IsEmpty() || FlagProp.IsEmpty());

	// Unload the saved dependent assets so the next reads load their on-disk (pre-update) form through
	// the updated struct, proving GUID-based value retention.
	if (!TestTrue(TEXT("dependent packages unload"), FFixture444::UnloadPackages444({ TablePath, DataAssetPath })))
	{
		return false;
	}

	TSharedPtr<FJsonObject> GetRowParams = MakeShared<FJsonObject>();
	GetRowParams->SetStringField(TEXT("table_path"), TablePath);
	GetRowParams->SetStringField(TEXT("row_name"), TEXT("R1"));
	const FCortexCommandResult RowResult = Router.Execute(TEXT("data.get_datatable_row"), GetRowParams);
	TestTrue(TEXT("DataTable row reloads after struct update"), RowResult.bSuccess);
	if (!RowResult.bSuccess)
	{
		AddError(FString::Printf(TEXT("get_datatable_row: %s %s"), *RowResult.ErrorCode, *RowResult.ErrorMessage));
	}
	const TSharedPtr<FJsonObject>* ReloadedRow = nullptr;
	if (RowResult.bSuccess && RowResult.Data->TryGetObjectField(TEXT("row_data"), ReloadedRow) && ReloadedRow != nullptr)
	{
		double Count = 0.0;
		double VelocityValue = 0.0;
		FString Label;
		bool bFlag = false;
		TestTrue(TEXT("Count preserved after reload"),
			(*ReloadedRow)->TryGetNumberField(CountProp, Count) && FMath::IsNearlyEqual(Count, 7.0));
		TestTrue(TEXT("Velocity value preserved after rename reload"),
			(*ReloadedRow)->TryGetNumberField(VelocityProp, VelocityValue) && FMath::IsNearlyEqual(VelocityValue, 2.5));
		TestTrue(TEXT("Label preserved after reload"),
			(*ReloadedRow)->TryGetStringField(LabelProp, Label) && Label == TEXT("alpha"));
		TestTrue(TEXT("added Flag has struct default"), (*ReloadedRow)->TryGetBoolField(FlagProp, bFlag) && bFlag);
	}

	TSharedPtr<FJsonObject> GetAssetParams = MakeShared<FJsonObject>();
	GetAssetParams->SetStringField(TEXT("asset_path"), DataAssetPath);
	const FCortexCommandResult AssetResult = Router.Execute(TEXT("data.get_data_asset"), GetAssetParams);
	TestTrue(TEXT("DataAsset reloads after struct update"), AssetResult.bSuccess);
	if (!AssetResult.bSuccess)
	{
		AddError(FString::Printf(TEXT("get_data_asset: %s %s"), *AssetResult.ErrorCode, *AssetResult.ErrorMessage));
	}
	const TSharedPtr<FJsonObject>* Properties = nullptr;
	const TSharedPtr<FJsonObject>* ReloadedPayload = nullptr;
	if (AssetResult.bSuccess
		&& AssetResult.Data->TryGetObjectField(TEXT("properties"), Properties) && Properties != nullptr
		&& (*Properties)->TryGetObjectField(TEXT("Payload"), ReloadedPayload) && ReloadedPayload != nullptr)
	{
		double Count = 0.0;
		double VelocityValue = 0.0;
		FString Label;
		TestTrue(TEXT("DataAsset Count preserved"),
			(*ReloadedPayload)->TryGetNumberField(CountProp, Count) && FMath::IsNearlyEqual(Count, 11.0));
		TestTrue(TEXT("DataAsset Velocity preserved after rename"),
			(*ReloadedPayload)->TryGetNumberField(VelocityProp, VelocityValue) && FMath::IsNearlyEqual(VelocityValue, 4.5));
		TestTrue(TEXT("DataAsset Label preserved"),
			(*ReloadedPayload)->TryGetStringField(LabelProp, Label) && Label == TEXT("held"));
	}
	else
	{
		AddError(TEXT("DataAsset properties.Payload missing"));
	}

	// Removing a field reports the dependent instances in the operation.
	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), StructPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Label") }));
	const FCortexCommandResult RemoveResult = Router.Execute(TEXT("data.update_user_struct"), RemoveParams);
	TestTrue(TEXT("remove field succeeds"), RemoveResult.bSuccess);
	if (RemoveResult.bSuccess)
	{
		const TArray<TSharedPtr<FJsonObject>> RemoveOps = Objects444(RemoveResult.Data, TEXT("operations"));
		const TSharedPtr<FJsonObject> RemoveOp = FindNamed444(RemoveOps, TEXT("op"), TEXT("remove"));
		TestTrue(TEXT("remove operation reported"), RemoveOp.IsValid());
		if (RemoveOp.IsValid())
		{
			const TArray<TSharedPtr<FJsonObject>> Referencers = Objects444(RemoveOp, TEXT("referencers"));
			TestTrue(TEXT("removed field reports DataTable referencer"), ContainsPath444(Referencers, TablePath));
			TestTrue(TEXT("removed field reports DataAsset referencer"), ContainsPath444(Referencers, DataAssetPath));
		}
		const TArray<TSharedPtr<FJsonObject>> AfterRemoveFields = GetStructFields444(Router, StructPath);
		TestNull(TEXT("removed field is gone"), FindNamed444(AfterRemoveFields, TEXT("name"), TEXT("Label")).Get());
	}

	return true;
}

// ---------------------------------------------------------------------------
// Create a user enum with 3 values, use one as a Blueprint variable default,
// rename a display name and verify the dependent Blueprint recompiles.
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumCreateBlueprintDefaultAndRenameTest,
	"Cortex.Data.UserTypes.EnumCreateBlueprintDefaultAndRename",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumCreateBlueprintDefaultAndRenameTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Mode"));
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), EnumPath);
	CreateParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Alpha"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Bravo"), TEXT("Bravo Display"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Charlie"))),
	});
	const FCortexCommandResult CreateResult = Router.Execute(TEXT("data.create_user_enum"), CreateParams);
	TestTrue(TEXT("create_user_enum succeeds"), CreateResult.bSuccess);
	if (!CreateResult.bSuccess)
	{
		AddError(CreateResult.ErrorMessage);
		return false;
	}

	TArray<TSharedPtr<FJsonObject>> Values = GetEnumValues444(Router, EnumPath);
	TestEqual(TEXT("enum has 3 values"), Values.Num(), 3);
	const TSharedPtr<FJsonObject> Bravo = FindNamed444(Values, TEXT("name"), TEXT("Bravo"));
	const TSharedPtr<FJsonObject> Charlie = FindNamed444(Values, TEXT("name"), TEXT("Charlie"));
	if (!TestNotNull(TEXT("Bravo value"), Bravo.Get()) || !TestNotNull(TEXT("Charlie value"), Charlie.Get()))
	{
		return false;
	}
	TestEqual(TEXT("Bravo display name"), Bravo->GetStringField(TEXT("display_name")), TEXT("Bravo Display"));
	double BravoNumber = 0.0;
	TestTrue(TEXT("Bravo value is 1"), Bravo->TryGetNumberField(TEXT("value"), BravoNumber) && BravoNumber == 1.0);
	double CharlieNumber = 0.0;
	TestTrue(TEXT("Charlie value is 2"), Charlie->TryGetNumberField(TEXT("value"), CharlieNumber) && CharlieNumber == 2.0);
	TestFalse(TEXT("value hidden false"), Bravo->GetBoolField(TEXT("hidden")));

	UUserDefinedEnum* EnumAsset = [&]() -> UUserDefinedEnum*
	{
		const FString PackageName = FPackageName::ObjectPathToPackageName(EnumPath);
		if (!FindPackage(nullptr, *PackageName) && !FPackageName::DoesPackageExist(PackageName))
		{
			return nullptr;
		}
		return Cast<UUserDefinedEnum>(LoadObject<UObject>(nullptr, *EnumPath));
	}();
	if (!TestNotNull(TEXT("enum asset loads"), EnumAsset))
	{
		return false;
	}

	UBlueprint* Blueprint = Fixture.MakeBlueprintWithEnumVariable(TEXT("BP_ModeHolder"), EnumAsset, TEXT("Mode"), TEXT("Bravo"));
	if (!TestNotNull(TEXT("Blueprint with enum variable"), Blueprint)
		|| !TestNotNull(TEXT("Blueprint generated class"), Blueprint->GeneratedClass.Get()))
	{
		return false;
	}
	const FByteProperty* ModeProp = FindFProperty<FByteProperty>(Blueprint->GeneratedClass, FName(TEXT("Mode")));
	if (!TestNotNull(TEXT("compiled enum byte property"), ModeProp))
	{
		return false;
	}
	const uint8 CdoValueBefore = static_cast<uint8>(ModeProp->GetUnsignedIntPropertyValue(
		ModeProp->ContainerPtrToValuePtr<void>(Blueprint->GeneratedClass->GetDefaultObject())));
	TestEqual(TEXT("BluePrint CDO enum default is Bravo (1)"), CdoValueBefore, static_cast<uint8>(1));

	// Rename the display name; token and integer value stay stable.
	TSharedPtr<FJsonObject> RenameParams = MakeShared<FJsonObject>();
	RenameParams->SetStringField(TEXT("asset_path"), EnumPath);
	TSharedPtr<FJsonObject> RenameMap = MakeShared<FJsonObject>();
	RenameMap->SetStringField(TEXT("Bravo"), TEXT("Bravo Renamed"));
	RenameParams->SetObjectField(TEXT("rename"), RenameMap);
	const FCortexCommandResult RenameResult = Router.Execute(TEXT("data.update_user_enum"), RenameParams);
	TestTrue(TEXT("update_user_enum rename succeeds"), RenameResult.bSuccess);
	if (!RenameResult.bSuccess)
	{
		AddError(RenameResult.ErrorMessage);
		return false;
	}

	const TArray<TSharedPtr<FJsonObject>> Operations = Objects444(RenameResult.Data, TEXT("operations"));
	const TSharedPtr<FJsonObject> RenameOp = FindNamed444(Operations, TEXT("op"), TEXT("rename"));
	TestTrue(TEXT("rename operation reported"), RenameOp.IsValid());
	if (RenameOp.IsValid())
	{
		TestEqual(TEXT("rename operation name"), RenameOp->GetStringField(TEXT("name")), TEXT("Bravo"));
		TestEqual(TEXT("rename old display name"), RenameOp->GetStringField(TEXT("old_display_name")), TEXT("Bravo Display"));
		TestEqual(TEXT("rename new display name"), RenameOp->GetStringField(TEXT("new_display_name")), TEXT("Bravo Renamed"));
	}

	const TArray<TSharedPtr<FJsonObject>> Affected = Objects444(RenameResult.Data, TEXT("affected_assets"));
	const FString BlueprintPath = Blueprint->GetPathName();
	TestTrue(TEXT("rename reports Blueprint referencer"), ContainsPath444(Affected, BlueprintPath));
	const TArray<TSharedPtr<FJsonObject>> Dependents = Objects444(RenameResult.Data, TEXT("dependents"));
	const TSharedPtr<FJsonObject> Dependent = FindNamed444(Dependents, TEXT("asset_path"), BlueprintPath);
	if (TestNotNull(TEXT("dependent Blueprint reported"), Dependent.Get()))
	{
		TestTrue(TEXT("dependent Blueprint compiled"), Dependent->GetBoolField(TEXT("compiled")));
		TestEqual(TEXT("dependent Blueprint status"), Dependent->GetStringField(TEXT("status")), TEXT("up_to_date"));
	}
	TestEqual(TEXT("no stale dependents"), Strings444(RenameResult.Data, TEXT("stale_dependents")).Num(), 0);

	Values = GetEnumValues444(Router, EnumPath);
	const TSharedPtr<FJsonObject> RenamedBravo = FindNamed444(Values, TEXT("name"), TEXT("Bravo"));
	if (TestNotNull(TEXT("Bravo value after rename"), RenamedBravo.Get()))
	{
		TestEqual(TEXT("renamed display name"), RenamedBravo->GetStringField(TEXT("display_name")), TEXT("Bravo Renamed"));
		double Value = 0.0;
		TestTrue(TEXT("integer value stable after rename"), RenamedBravo->TryGetNumberField(TEXT("value"), Value) && Value == 1.0);
	}
	TestEqual(TEXT("value count stable"), Values.Num(), 3);

	const FByteProperty* ModePropAfter = FindFProperty<FByteProperty>(Blueprint->GeneratedClass, FName(TEXT("Mode")));
	if (TestNotNull(TEXT("compiled enum byte property after recompile"), ModePropAfter))
	{
		const uint8 CdoValueAfter = static_cast<uint8>(ModePropAfter->GetUnsignedIntPropertyValue(
			ModePropAfter->ContainerPtrToValuePtr<void>(Blueprint->GeneratedClass->GetDefaultObject())));
		TestEqual(TEXT("Blueprint CDO enum default stays Bravo (1)"), CdoValueAfter, static_cast<uint8>(1));
	}

	return true;
}

// ---------------------------------------------------------------------------
// Remove an in-use enum value: refuse unless forced, list referencers, and
// report/apply renumbering; forced removal rewrites DataTable row values.
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumRemoveInUseTest,
	"Cortex.Data.UserTypes.EnumRemoveInUse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumRemoveInUseTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_State"));
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), EnumPath);
	CreateParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), CreateParams).bSuccess);

	UUserDefinedEnum* EnumAsset = [&]() -> UUserDefinedEnum*
	{
		const FString PackageName = FPackageName::ObjectPathToPackageName(EnumPath);
		if (!FindPackage(nullptr, *PackageName) && !FPackageName::DoesPackageExist(PackageName))
		{
			return nullptr;
		}
		return Cast<UUserDefinedEnum>(LoadObject<UObject>(nullptr, *EnumPath));
	}();
	if (!TestNotNull(TEXT("enum asset loads"), EnumAsset))
	{
		return false;
	}

	UBlueprint* Blueprint = Fixture.MakeBlueprintWithEnumVariable(TEXT("BP_StateHolder"), EnumAsset, TEXT("State"), TEXT("Active"));
	if (!TestNotNull(TEXT("Blueprint with enum variable"), Blueprint))
	{
		return false;
	}
	const FString BlueprintPath = Blueprint->GetPathName();

	// A DataTable backed by a user struct containing the enum: row R1 uses Active (value 1),
	// row R2 uses Done (value 2, which renumbers to 1 when Active is removed).
	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_StateRow"));
	const FCortexCommandResult StructCreate = Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, { MakeField444(TEXT("State"), EnumPath) }));
	TestTrue(TEXT("row struct created"), StructCreate.bSuccess);
	if (!StructCreate.bSuccess)
	{
		AddError(StructCreate.ErrorMessage);
		return false;
	}
	const TArray<TSharedPtr<FJsonObject>> StructFields = GetStructFields444(Router, StructPath);
	const FString StateProp = FieldPropertyName444(StructFields, TEXT("State"));
	TestFalse(TEXT("State property name resolved"), StateProp.IsEmpty());

	const FString TablePath = Fixture.ObjectPath(TEXT("DT_States"));
	TSharedPtr<FJsonObject> TableParams = MakeShared<FJsonObject>();
	TableParams->SetStringField(TEXT("table_path"), TablePath);
	TableParams->SetStringField(TEXT("row_struct"), StructPath);
	TestTrue(TEXT("table created"), Router.Execute(TEXT("data.create_datatable"), TableParams).bSuccess);

	auto AddRow = [&](const FString& RowName, const FString& EnumValue) -> bool
	{
		TSharedPtr<FJsonObject> RowData = MakeShared<FJsonObject>();
		RowData->SetStringField(StateProp, EnumValue);
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("table_path"), TablePath);
		Params->SetStringField(TEXT("row_name"), RowName);
		Params->SetObjectField(TEXT("row_data"), RowData);
		return Router.Execute(TEXT("data.add_datatable_row"), Params).bSuccess;
	};
	TestTrue(TEXT("row R1 added"), AddRow(TEXT("R1"), TEXT("Active")));
	TestTrue(TEXT("row R2 added"), AddRow(TEXT("R2"), TEXT("Done")));

	// Removing an in-use value without force refuses with HAS_REFERENCES and referencers.
	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), EnumPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_enum"), RemoveParams);
	TestFalse(TEXT("in-use removal refused"), Refused.bSuccess);
	TestEqual(TEXT("refusal code HAS_REFERENCES"), Refused.ErrorCode, CortexErrorCodes::HasReferences);
	if (Refused.ErrorDetails.IsValid())
	{
		const TArray<TSharedPtr<FJsonObject>> Referencers = Objects444(Refused.ErrorDetails, TEXT("referencers"));
		TestTrue(TEXT("refusal lists Blueprint referencer"), ContainsPath444(Referencers, BlueprintPath));
		TestTrue(TEXT("refusal lists DataTable referencer"), ContainsPath444(Referencers, TablePath));
	}
	else
	{
		AddError(TEXT("HAS_REFERENCES refusal has no details payload"));
	}
	TestEqual(TEXT("enum unchanged after refusal"), GetEnumValues444(Router, EnumPath).Num(), 3);

	// Forced removal of Active succeeds, reports renumbering (Done 2 -> 1), and rewrites DataTable rows.
	TSharedPtr<FJsonObject> ForceParams = MakeShared<FJsonObject>();
	ForceParams->SetStringField(TEXT("asset_path"), EnumPath);
	ForceParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	ForceParams->SetBoolField(TEXT("force"), true);
	const FCortexCommandResult RemoveActive = Router.Execute(TEXT("data.update_user_enum"), ForceParams);
	TestTrue(TEXT("forced removal of Active succeeds"), RemoveActive.bSuccess);
	if (RemoveActive.bSuccess)
	{
		const TArray<TSharedPtr<FJsonObject>> Operations = Objects444(RemoveActive.Data, TEXT("operations"));
		const TSharedPtr<FJsonObject> RemoveOp = FindNamed444(Operations, TEXT("op"), TEXT("remove"));
		TestTrue(TEXT("remove operation reported"), RemoveOp.IsValid());
		if (RemoveOp.IsValid())
		{
			const TArray<TSharedPtr<FJsonObject>> Referencers = Objects444(RemoveOp, TEXT("referencers"));
			TestTrue(TEXT("forced removal lists Blueprint referencer"), ContainsPath444(Referencers, BlueprintPath));
			TestTrue(TEXT("forced removal lists DataTable referencer"), ContainsPath444(Referencers, TablePath));
			const TArray<TSharedPtr<FJsonObject>> Renumbered = Objects444(RemoveOp, TEXT("renumbered"));
			const TSharedPtr<FJsonObject> DoneRenumber = FindNamed444(Renumbered, TEXT("name"), TEXT("Done"));
			if (TestNotNull(TEXT("Done renumbered entry"), DoneRenumber.Get()))
			{
				double OldValue = 0.0;
				double NewValue = 0.0;
				TestTrue(TEXT("Done old value 2"),
					DoneRenumber->TryGetNumberField(TEXT("old_value"), OldValue) && OldValue == 2.0);
				TestTrue(TEXT("Done new value 1"),
					DoneRenumber->TryGetNumberField(TEXT("new_value"), NewValue) && NewValue == 1.0);
			}
		}
	}

	TArray<TSharedPtr<FJsonObject>> Values = GetEnumValues444(Router, EnumPath);
	TestEqual(TEXT("Idle and Done remain"), Values.Num(), 2);
	const TSharedPtr<FJsonObject> DoneValue = FindNamed444(Values, TEXT("name"), TEXT("Done"));
	if (TestNotNull(TEXT("Done remains"), DoneValue.Get()))
	{
		double Value = 0.0;
		TestTrue(TEXT("Done value renumbered to 1"), DoneValue->TryGetNumberField(TEXT("value"), Value) && Value == 1.0);
	}

	// R2 used Done (old value 2) and must still mean Done (new value 1) after the forced removal rewrites.
	TSharedPtr<FJsonObject> QueryParams = MakeShared<FJsonObject>();
	QueryParams->SetStringField(TEXT("table_path"), TablePath);
	QueryParams->SetArrayField(TEXT("row_names"), StringArray444({ TEXT("R1"), TEXT("R2") }));
	FCortexCommandResult QueryResult = Router.Execute(TEXT("data.query_datatable"), QueryParams);
	TestTrue(TEXT("table rows load after forced enum removal"), QueryResult.bSuccess);
	const TArray<TSharedPtr<FJsonObject>> Rows = Objects444(QueryResult.Data, TEXT("rows"));
	TestEqual(TEXT("two rows returned"), Rows.Num(), 2);
	for (const TSharedPtr<FJsonObject>& Row : Rows)
	{
		const TSharedPtr<FJsonObject>* RowDataObj = nullptr;
		FString RowName;
		FString StateText;
		if (Row.IsValid() && Row->TryGetStringField(TEXT("row_name"), RowName)
			&& Row->TryGetObjectField(TEXT("row_data"), RowDataObj) && RowDataObj != nullptr
			&& (*RowDataObj)->TryGetStringField(StateProp, StateText))
		{
			if (RowName == TEXT("R2"))
			{
				TestEqual(TEXT("row using renumbered surviving Done keeps its meaning"), StateText, TEXT("Done"));
			}
			else
			{
				TestFalse(TEXT("row using removed Active no longer names Active"), StateText == TEXT("Active"));
			}
		}
		else
		{
			AddError(TEXT("row_data.State missing after forced enum removal"));
		}
	}

	// Remove the remaining value (Done) to confirm the final single-value enum stays valid.
	ForceParams = MakeShared<FJsonObject>();
	ForceParams->SetStringField(TEXT("asset_path"), EnumPath);
	ForceParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Done") }));
	ForceParams->SetBoolField(TEXT("force"), true);
	TestTrue(TEXT("forced removal of Done succeeds"), Router.Execute(TEXT("data.update_user_enum"), ForceParams).bSuccess);
	Values = GetEnumValues444(Router, EnumPath);
	TestEqual(TEXT("only Idle remains"), Values.Num(), 1);
	TestTrue(TEXT("Idle remains first"), FindNamed444(Values, TEXT("name"), TEXT("Idle")).IsValid());

	return true;
}

// ---------------------------------------------------------------------------
// Dry-run previews, validation refusals and list_user_types discovery.
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesDryRunAndValidationTest,
	"Cortex.Data.UserTypes.DryRunAndValidation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesDryRunAndValidationTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_Dry"));
	const FCortexCommandResult DryCreate = Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, { MakeField444(TEXT("Speed"), TEXT("float")) }, true));
	TestTrue(TEXT("create_user_struct dry_run succeeds"), DryCreate.bSuccess);
	if (DryCreate.bSuccess)
	{
		TestTrue(TEXT("dry_run reports dry_run"), DryCreate.Data->GetBoolField(TEXT("dry_run")));
		TestTrue(TEXT("dry_run reports would_create"), DryCreate.Data->GetBoolField(TEXT("would_create")));
		TestFalse(TEXT("dry_run reports created false"), DryCreate.Data->GetBoolField(TEXT("created")));
	}
	TestFalse(TEXT("dry_run leaves no package on disk"),
		FPackageName::DoesPackageExist(FPackageName::ObjectPathToPackageName(StructPath)));

	// Unsupported and invalid types are refused without leaving assets behind.
	int32 BadTypeIndex = 0;
	for (const TCHAR* BadType : { TEXT("TSet<float>"), TEXT("TArray<TArray<float>>"), TEXT("NoSuchStruct444"), TEXT("NoSuchClass444*") })
	{
		const FString BadPath = Fixture.ObjectPath(FString::Printf(TEXT("UDS_Bad_%d"), BadTypeIndex++));
		const FCortexCommandResult Bad = Router.Execute(
			TEXT("data.create_user_struct"),
			CreateStructParams444(BadPath, { MakeField444(TEXT("Broken"), BadType) }));
		TestFalse(FString::Printf(TEXT("type '%s' is refused"), BadType), Bad.bSuccess);
		TestEqual(FString::Printf(TEXT("type '%s' error code"), BadType), Bad.ErrorCode, CortexErrorCodes::InvalidField);
		TestFalse(TEXT("refused type leaves no package"), FPackageName::DoesPackageExist(FPackageName::ObjectPathToPackageName(BadPath)));
	}

	const FCortexCommandResult Create = Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, {
			MakeField444(TEXT("Speed"), TEXT("float")),
			MakeField444(TEXT("Label"), TEXT("string")),
		}));
	TestTrue(TEXT("struct created"), Create.bSuccess);
	if (!Create.bSuccess)
	{
		AddError(Create.ErrorMessage);
		return false;
	}

	const TArray<TSharedPtr<FJsonObject>> FieldsBefore = GetStructFields444(Router, StructPath);
	const FString SpeedGuid = FieldsBefore.Num() > 0 ? FieldsBefore[0]->GetStringField(TEXT("guid")) : FString();

	TSharedPtr<FJsonObject> DryUpdate = MakeShared<FJsonObject>();
	DryUpdate->SetStringField(TEXT("asset_path"), StructPath);
	DryUpdate->SetBoolField(TEXT("dry_run"), true);
	DryUpdate->SetArrayField(TEXT("add"), FieldArray444({ MakeField444(TEXT("Count"), TEXT("int")) }));
	TSharedPtr<FJsonObject> RenameMap = MakeShared<FJsonObject>();
	RenameMap->SetStringField(TEXT("Speed"), TEXT("Velocity"));
	DryUpdate->SetObjectField(TEXT("rename"), RenameMap);
	const FCortexCommandResult DryUpdateResult = Router.Execute(TEXT("data.update_user_struct"), DryUpdate);
	TestTrue(TEXT("update_user_struct dry_run succeeds"), DryUpdateResult.bSuccess);
	if (DryUpdateResult.bSuccess)
	{
		TestFalse(TEXT("dry_run applied false"), DryUpdateResult.Data->GetBoolField(TEXT("applied")));
		TestTrue(TEXT("dry_run would_apply true"), DryUpdateResult.Data->GetBoolField(TEXT("would_apply")));
		TestEqual(TEXT("dry_run leaves fields unchanged"), GetStructFields444(Router, StructPath).Num(), 2);
	}

	// Validation refusals on update_user_struct.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), StructPath);
		Params->SetArrayField(TEXT("remove"), StringArray444({ TEXT("NoSuchField") }));
		const FCortexCommandResult R = Router.Execute(TEXT("data.update_user_struct"), Params);
		TestFalse(TEXT("unknown field remove refused"), R.bSuccess);
		TestEqual(TEXT("unknown field code"), R.ErrorCode, CortexErrorCodes::InvalidField);
	}
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), StructPath);
		Params->SetArrayField(TEXT("add"), FieldArray444({ MakeField444(TEXT("Speed"), TEXT("int")) }));
		const FCortexCommandResult R = Router.Execute(TEXT("data.update_user_struct"), Params);
		TestFalse(TEXT("duplicate name add refused"), R.bSuccess);
		TestEqual(TEXT("duplicate name code"), R.ErrorCode, CortexErrorCodes::InvalidField);
	}
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), StructPath);
		Params->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Speed"), TEXT("Label") }));
		const FCortexCommandResult R = Router.Execute(TEXT("data.update_user_struct"), Params);
		TestFalse(TEXT("removing the last field refused"), R.bSuccess);
		TestEqual(TEXT("last field code"), R.ErrorCode, CortexErrorCodes::InvalidOperation);
	}
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), StructPath);
		Params->SetArrayField(TEXT("add"), FieldArray444({ MakeField444(TEXT("MemberVar_0"), TEXT("int")) }));
		const FCortexCommandResult R = Router.Execute(TEXT("data.update_user_struct"), Params);
		TestFalse(TEXT("reserved MemberVar_N name refused"), R.bSuccess);
		TestEqual(TEXT("reserved name code"), R.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Enum dry-run and validation.
	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Dry"));
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), EnumPath);
		Params->SetArrayField(TEXT("values"), { MakeShared<FJsonValueObject>(MakeValue444(TEXT("One"))) });
		Params->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult R = Router.Execute(TEXT("data.create_user_enum"), Params);
		TestTrue(TEXT("create_user_enum dry_run succeeds"), R.bSuccess);
		TestFalse(TEXT("enum dry_run leaves no package"),
			FPackageName::DoesPackageExist(FPackageName::ObjectPathToPackageName(EnumPath)));
	}
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), EnumPath);
		Params->SetArrayField(TEXT("values"), TArray<TSharedPtr<FJsonValue>>());
		const FCortexCommandResult R = Router.Execute(TEXT("data.create_user_enum"), Params);
		TestFalse(TEXT("empty enum values refused"), R.bSuccess);
		TestEqual(TEXT("empty enum code"), R.ErrorCode, CortexErrorCodes::InvalidField);
	}
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), EnumPath);
		Params->SetArrayField(TEXT("values"), {
			MakeShared<FJsonValueObject>(MakeValue444(TEXT("Same"))),
			MakeShared<FJsonValueObject>(MakeValue444(TEXT("Same"))),
		});
		const FCortexCommandResult R = Router.Execute(TEXT("data.create_user_enum"), Params);
		TestFalse(TEXT("duplicate enum value names refused"), R.bSuccess);
		TestEqual(TEXT("duplicate enum code"), R.ErrorCode, CortexErrorCodes::InvalidField);
	}
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), EnumPath);
		Params->SetArrayField(TEXT("values"), { MakeShared<FJsonValueObject>(MakeValue444(TEXT("One"))) });
		TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), Params).bSuccess);
	}
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), EnumPath);
		TSharedPtr<FJsonObject> MissingRenameMap = MakeShared<FJsonObject>();
		MissingRenameMap->SetStringField(TEXT("Missing"), TEXT("Other"));
		Params->SetObjectField(TEXT("rename"), MissingRenameMap);
		const FCortexCommandResult R = Router.Execute(TEXT("data.update_user_enum"), Params);
		TestFalse(TEXT("unknown enum value refused"), R.bSuccess);
		TestEqual(TEXT("unknown enum value code"), R.ErrorCode, CortexErrorCodes::InvalidField);
	}
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), EnumPath);
		const FCortexCommandResult R = Router.Execute(TEXT("data.get_user_struct"), Params);
		TestFalse(TEXT("get_user_struct on enum asset refused"), R.bSuccess);
		TestEqual(TEXT("wrong asset kind code"), R.ErrorCode, CortexErrorCodes::InvalidOperation);
	}
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Fixture.ObjectPath(TEXT("Missing_Type")));
		const FCortexCommandResult R = Router.Execute(TEXT("data.get_user_struct"), Params);
		TestFalse(TEXT("missing asset refused"), R.bSuccess);
		TestEqual(TEXT("missing asset code"), R.ErrorCode, CortexErrorCodes::AssetNotFound);
	}
	{
		const FCortexCommandResult Again = Router.Execute(TEXT("data.create_user_enum"), [&]()
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), EnumPath);
			Params->SetArrayField(TEXT("values"), { MakeShared<FJsonValueObject>(MakeValue444(TEXT("One"))) });
			return Params;
		}());
		TestFalse(TEXT("recreating an existing enum refused"), Again.bSuccess);
		TestEqual(TEXT("existing asset code"), Again.ErrorCode, CortexErrorCodes::AssetAlreadyExists);
	}

	// list_user_types discovery.
	TSharedPtr<FJsonObject> ListStructs = MakeShared<FJsonObject>();
	ListStructs->SetStringField(TEXT("kind"), TEXT("struct"));
	ListStructs->SetStringField(TEXT("path_filter"), Fixture.Dir);
	const FCortexCommandResult ListStructsResult = Router.Execute(TEXT("data.list_user_types"), ListStructs);
	TestTrue(TEXT("list_user_types struct succeeds"), ListStructsResult.bSuccess);
	if (ListStructsResult.bSuccess)
	{
		const TArray<TSharedPtr<FJsonObject>> Entries = Objects444(ListStructsResult.Data, TEXT("user_types"));
		const TSharedPtr<FJsonObject> StructEntry = FindNamed444(Entries, TEXT("asset_path"), StructPath);
		if (TestNotNull(TEXT("created struct listed"), StructEntry.Get()))
		{
			TestEqual(TEXT("listed kind struct"), StructEntry->GetStringField(TEXT("kind")), TEXT("struct"));
			double FieldCount = 0.0;
			TestTrue(TEXT("field_count 2"), StructEntry->TryGetNumberField(TEXT("field_count"), FieldCount) && FieldCount == 2.0);
			TestTrue(TEXT("is_blueprint true"), StructEntry->GetBoolField(TEXT("is_blueprint")));
		}
		TestNull(TEXT("enum not listed under kind=struct"),
			FindNamed444(Entries, TEXT("asset_path"), EnumPath).Get());
	}
	TSharedPtr<FJsonObject> ListEnums = MakeShared<FJsonObject>();
	ListEnums->SetStringField(TEXT("kind"), TEXT("enum"));
	ListEnums->SetStringField(TEXT("path_filter"), Fixture.Dir);
	const FCortexCommandResult ListEnumsResult = Router.Execute(TEXT("data.list_user_types"), ListEnums);
	TestTrue(TEXT("list_user_types enum succeeds"), ListEnumsResult.bSuccess);
	if (ListEnumsResult.bSuccess)
	{
		const TArray<TSharedPtr<FJsonObject>> Entries = Objects444(ListEnumsResult.Data, TEXT("user_types"));
		const TSharedPtr<FJsonObject> EnumEntry = FindNamed444(Entries, TEXT("asset_path"), EnumPath);
		if (TestNotNull(TEXT("created enum listed"), EnumEntry.Get()))
		{
			TestEqual(TEXT("listed kind enum"), EnumEntry->GetStringField(TEXT("kind")), TEXT("enum"));
			double FieldCount = 0.0;
			TestTrue(TEXT("field_count 1"), EnumEntry->TryGetNumberField(TEXT("field_count"), FieldCount) && FieldCount == 1.0);
		}
	}
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("kind"), TEXT("union"));
		const FCortexCommandResult R = Router.Execute(TEXT("data.list_user_types"), Params);
		TestFalse(TEXT("unknown kind refused"), R.bSuccess);
		TestEqual(TEXT("unknown kind code"), R.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Keep GUID reference used so the check above is not dead.
	TestFalse(TEXT("Speed had a GUID"), SpeedGuid.IsEmpty());

	return true;
}

// ---------------------------------------------------------------------------
// Undo/redo of a multi-operation struct update and disk save/reload.
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesUndoAndSaveTest,
	"Cortex.Data.UserTypes.UndoAndSave",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesUndoAndSaveTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	if (GEditor == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();
	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 undo setup")));

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_Undo"));
	const FCortexCommandResult Create = Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, {
			MakeField444(TEXT("Alpha"), TEXT("int")),
			MakeField444(TEXT("Beta"), TEXT("float")),
		}));
	TestTrue(TEXT("struct created"), Create.bSuccess);
	if (!Create.bSuccess)
	{
		AddError(Create.ErrorMessage);
		return false;
	}
	// Creation is on disk; start a clean undo baseline after it.
	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 undo baseline")));

	TSharedPtr<FJsonObject> UpdateParams = MakeShared<FJsonObject>();
	UpdateParams->SetStringField(TEXT("asset_path"), StructPath);
	UpdateParams->SetArrayField(TEXT("add"), FieldArray444({ MakeField444(TEXT("Gamma"), TEXT("string")) }));
	TSharedPtr<FJsonObject> RenameMap = MakeShared<FJsonObject>();
	RenameMap->SetStringField(TEXT("Alpha"), TEXT("AlphaRenamed"));
	UpdateParams->SetObjectField(TEXT("rename"), RenameMap);
	const FCortexCommandResult Update = Router.Execute(TEXT("data.update_user_struct"), UpdateParams);
	TestTrue(TEXT("update succeeds"), Update.bSuccess);
	if (!Update.bSuccess)
	{
		AddError(Update.ErrorMessage);
		return false;
	}

	TArray<TSharedPtr<FJsonObject>> Fields = GetStructFields444(Router, StructPath);
	TestTrue(TEXT("renamed field present after update"), FindNamed444(Fields, TEXT("name"), TEXT("AlphaRenamed")).IsValid());
	TestTrue(TEXT("added field present after update"), FindNamed444(Fields, TEXT("name"), TEXT("Gamma")).IsValid());

	TestTrue(TEXT("single undo succeeds"), GEditor->UndoTransaction());
	Fields = GetStructFields444(Router, StructPath);
	TestTrue(TEXT("undo restores Alpha"), FindNamed444(Fields, TEXT("name"), TEXT("Alpha")).IsValid());
	TestNull(TEXT("undo removes Gamma"), FindNamed444(Fields, TEXT("name"), TEXT("Gamma")).Get());
	TestEqual(TEXT("undo restores field count 2"), Fields.Num(), 2);

	TestTrue(TEXT("redo succeeds"), GEditor->RedoTransaction());
	Fields = GetStructFields444(Router, StructPath);
	TestTrue(TEXT("redo restores AlphaRenamed"), FindNamed444(Fields, TEXT("name"), TEXT("AlphaRenamed")).IsValid());
	TestTrue(TEXT("redo restores Gamma"), FindNamed444(Fields, TEXT("name"), TEXT("Gamma")).IsValid());

	// Saved update reloads from disk after unload.
	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 undo cleanup")));
	if (TestTrue(TEXT("struct package unloads"), FFixture444::UnloadPackages444({ StructPath })))
	{
		TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
		GetParams->SetStringField(TEXT("asset_path"), StructPath);
		const FCortexCommandResult Reloaded = Router.Execute(TEXT("data.get_user_struct"), GetParams);
		TestTrue(TEXT("saved struct reloads"), Reloaded.bSuccess);
		if (Reloaded.bSuccess)
		{
			const TArray<TSharedPtr<FJsonObject>> ReloadedFields = Objects444(Reloaded.Data, TEXT("fields"));
			TestTrue(TEXT("saved rename persisted"), FindNamed444(ReloadedFields, TEXT("name"), TEXT("AlphaRenamed")).IsValid());
			TestTrue(TEXT("saved add persisted"), FindNamed444(ReloadedFields, TEXT("name"), TEXT("Gamma")).IsValid());
		}
	}

	return true;
}

// ---------------------------------------------------------------------------
// Regression coverage for independent review findings: nested Blueprint CDO
// defaults, unsaved struct references, enum forced-removal undo/redo + append,
// probe transaction isolation, display-name ordering, enum limits, strict JSON
// types, case-only rename atomicity, and unloaded row structs.
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumNestedBlueprintDefaultInUseTest,
	"Cortex.Data.UserTypes.EnumNestedBlueprintDefaultInUse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumNestedBlueprintDefaultInUseTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Nested"));
	TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
	EnumParams->SetStringField(TEXT("asset_path"), EnumPath);
	EnumParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), EnumParams).bSuccess);

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_NestedRow"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, { MakeField444(TEXT("State"), EnumPath) })).bSuccess);
	const FString StateProp = FieldPropertyName444(GetStructFields444(Router, StructPath), TEXT("State"));
	UScriptStruct* RowStruct = Cast<UScriptStruct>(LoadAsset444(StructPath));
	if (!TestNotNull(TEXT("row struct loads"), RowStruct))
	{
		return false;
	}

	UBlueprint* Blueprint = Fixture.MakeBlueprintWithStructVariable(TEXT("BP_NestedHolder"), RowStruct, TEXT("Payload"));
	if (!TestNotNull(TEXT("Blueprint with struct variable"), Blueprint)
		|| !TestNotNull(TEXT("Blueprint generated class"), Blueprint->GeneratedClass.Get()))
	{
		return false;
	}
	FStructProperty* PayloadProp = FindFProperty<FStructProperty>(Blueprint->GeneratedClass, FName(TEXT("Payload")));
	if (!TestNotNull(TEXT("Payload struct property"), PayloadProp))
	{
		return false;
	}
	FProperty* StateChild = FindFProperty<FProperty>(PayloadProp->Struct, FName(*StateProp));
	if (!TestNotNull(TEXT("nested State property"), StateChild))
	{
		return false;
	}
	UObject* CDO = Blueprint->GeneratedClass->GetDefaultObject();
	void* PayloadPtr = PayloadProp->ContainerPtrToValuePtr<void>(CDO);
	void* StatePtr = StateChild->ContainerPtrToValuePtr<void>(PayloadPtr);
	TestTrue(TEXT("nested enum default set"), SetEnumRaw444(StateChild, StatePtr, 1));
	Blueprint->MarkPackageDirty();
	Fixture.SaveBlueprint444(Blueprint);
	const FString BlueprintPath = Blueprint->GetPathName();

	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), EnumPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_enum"), RemoveParams);
	TestFalse(TEXT("nested Blueprint CDO default blocks removal"), Refused.bSuccess);
	TestEqual(TEXT("nested Blueprint refusal code"), Refused.ErrorCode, CortexErrorCodes::HasReferences);
	if (Refused.ErrorDetails.IsValid())
	{
		TestTrue(TEXT("nested Blueprint listed as referencer"),
			ContainsPath444(Objects444(Refused.ErrorDetails, TEXT("referencers")), BlueprintPath));
	}
	TestEqual(TEXT("enum unchanged after nested refusal"), GetEnumValues444(Router, EnumPath).Num(), 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumUnsavedStructReferenceInUseTest,
	"Cortex.Data.UserTypes.EnumUnsavedStructReferenceInUse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumUnsavedStructReferenceInUseTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Unsaved"));
	TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
	EnumParams->SetStringField(TEXT("asset_path"), EnumPath);
	EnumParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("One"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Two"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), EnumParams).bSuccess);

	const FString StructAPath = Fixture.ObjectPath(TEXT("UDS_UnsavedA"));
	TestTrue(TEXT("struct A created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructAPath, { MakeField444(TEXT("Flag"), TEXT("bool")) })).bSuccess);
	const FString StructBPath = Fixture.ObjectPath(TEXT("UDS_UnsavedB"));
	TestTrue(TEXT("struct B created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructBPath, { MakeField444(TEXT("Marker"), TEXT("bool")) })).bSuccess);
	const FString TablePath = Fixture.ObjectPath(TEXT("DT_UnsavedRows"));
	TSharedPtr<FJsonObject> TableParams = MakeShared<FJsonObject>();
	TableParams->SetStringField(TEXT("table_path"), TablePath);
	TableParams->SetStringField(TEXT("row_struct"), StructBPath);
	TestTrue(TEXT("table created"), Router.Execute(TEXT("data.create_datatable"), TableParams).bSuccess);

	TSharedPtr<FJsonObject> UpdateAParams = MakeShared<FJsonObject>();
	UpdateAParams->SetStringField(TEXT("asset_path"), StructAPath);
	UpdateAParams->SetBoolField(TEXT("save"), false);
	UpdateAParams->SetArrayField(TEXT("add"), FieldArray444({ MakeField444(TEXT("State"), EnumPath) }));
	TestTrue(TEXT("struct A updated without saving"), Router.Execute(TEXT("data.update_user_struct"), UpdateAParams).bSuccess);

	TSharedPtr<FJsonObject> UpdateBParams = MakeShared<FJsonObject>();
	UpdateBParams->SetStringField(TEXT("asset_path"), StructBPath);
	UpdateBParams->SetBoolField(TEXT("save"), false);
	UpdateBParams->SetArrayField(TEXT("add"), FieldArray444({ MakeField444(TEXT("Holder"), StructAPath) }));
	TestTrue(TEXT("struct B updated without saving"), Router.Execute(TEXT("data.update_user_struct"), UpdateBParams).bSuccess);

	const TArray<TSharedPtr<FJsonObject>> FieldsA = GetStructFields444(Router, StructAPath);
	const TArray<TSharedPtr<FJsonObject>> FieldsB = GetStructFields444(Router, StructBPath);
	const FString FlagProp = FieldPropertyName444(FieldsA, TEXT("Flag"));
	const FString StateProp = FieldPropertyName444(FieldsA, TEXT("State"));
	const FString HolderProp = FieldPropertyName444(FieldsB, TEXT("Holder"));
	if (FlagProp.IsEmpty() || StateProp.IsEmpty() || HolderProp.IsEmpty())
	{
		AddError(TEXT("new in-memory struct fields are missing"));
		return false;
	}

	TSharedPtr<FJsonObject> HolderValue = MakeShared<FJsonObject>();
	HolderValue->SetBoolField(FlagProp, true);
	HolderValue->SetStringField(StateProp, TEXT("One"));
	TSharedPtr<FJsonObject> RowData = MakeShared<FJsonObject>();
	RowData->SetObjectField(HolderProp, HolderValue);
	TSharedPtr<FJsonObject> AddRowParams = MakeShared<FJsonObject>();
	AddRowParams->SetStringField(TEXT("table_path"), TablePath);
	AddRowParams->SetStringField(TEXT("row_name"), TEXT("R1"));
	AddRowParams->SetObjectField(TEXT("row_data"), RowData);
	TestTrue(TEXT("row uses the unsaved enum field"), Router.Execute(TEXT("data.add_datatable_row"), AddRowParams).bSuccess);

	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), EnumPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("One") }));
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_enum"), RemoveParams);
	TestFalse(TEXT("unsaved struct table usage blocks removal"), Refused.bSuccess);
	TestEqual(TEXT("unsaved usage refusal code"), Refused.ErrorCode, CortexErrorCodes::HasReferences);
	if (Refused.ErrorDetails.IsValid())
	{
		TestTrue(TEXT("unsaved table listed as referencer"),
			ContainsPath444(Objects444(Refused.ErrorDetails, TEXT("referencers")), TablePath));
	}
	TestEqual(TEXT("enum unchanged after unsaved refusal"), GetEnumValues444(Router, EnumPath).Num(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumForcedRemovalUndoAndAppendTest,
	"Cortex.Data.UserTypes.EnumForcedRemovalUndoAndAppend",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumForcedRemovalUndoAndAppendTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	if (GEditor == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_UndoEnum"));
	TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
	EnumParams->SetStringField(TEXT("asset_path"), EnumPath);
	EnumParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), EnumParams).bSuccess);
	UUserDefinedEnum* EnumAsset = Cast<UUserDefinedEnum>(LoadAsset444(EnumPath));

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_UndoRow"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, { MakeField444(TEXT("State"), EnumPath) })).bSuccess);
	const FString StateProp = FieldPropertyName444(GetStructFields444(Router, StructPath), TEXT("State"));
	const FString TablePath = Fixture.ObjectPath(TEXT("DT_UndoRows"));
	TSharedPtr<FJsonObject> TableParams = MakeShared<FJsonObject>();
	TableParams->SetStringField(TEXT("table_path"), TablePath);
	TableParams->SetStringField(TEXT("row_struct"), StructPath);
	TestTrue(TEXT("table created"), Router.Execute(TEXT("data.create_datatable"), TableParams).bSuccess);

	auto AddRow = [&](const FString& RowName, const FString& State) -> bool
	{
		TSharedPtr<FJsonObject> RowData = MakeShared<FJsonObject>();
		RowData->SetStringField(StateProp, State);
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("table_path"), TablePath);
		Params->SetStringField(TEXT("row_name"), RowName);
		Params->SetObjectField(TEXT("row_data"), RowData);
		return Router.Execute(TEXT("data.add_datatable_row"), Params).bSuccess;
	};
	TestTrue(TEXT("row R1 added"), AddRow(TEXT("R1"), TEXT("Active")));
	TestTrue(TEXT("row R2 added"), AddRow(TEXT("R2"), TEXT("Done")));

	UBlueprint* Blueprint = EnumAsset != nullptr
		? Fixture.MakeBlueprintWithEnumVariable(TEXT("BP_UndoEnumHolder"), EnumAsset, TEXT("Mode"), TEXT("Active"))
		: nullptr;
	if (!TestNotNull(TEXT("Blueprint with enum default"), Blueprint))
	{
		return false;
	}
	TestEqual(TEXT("Blueprint default starts Active"), ReadBlueprintByteCdo444(Blueprint, FName(TEXT("Mode"))), static_cast<int64>(1));

	UBlueprint* DataAssetClass = EnumAsset != nullptr
		? Fixture.MakeDataAssetBlueprintClassWithEnumVariable(TEXT("BP_UndoEnumDataAsset"), EnumAsset, TEXT("Mode"), TEXT("Active"))
		: nullptr;
	if (!TestNotNull(TEXT("DataAsset class with enum default"), DataAssetClass)
		|| !TestNotNull(TEXT("DataAsset class generated class"), DataAssetClass->GeneratedClass.Get()))
	{
		return false;
	}
	const FString DataAssetPath = Fixture.ObjectPath(TEXT("DA_UndoEnumHolder"));
	TSharedPtr<FJsonObject> CreateDataAssetParams = MakeShared<FJsonObject>();
	CreateDataAssetParams->SetStringField(TEXT("class_name"), DataAssetClass->GeneratedClass->GetName());
	CreateDataAssetParams->SetStringField(TEXT("asset_path"), DataAssetPath);
	TestTrue(TEXT("DataAsset with enum default created"), Router.Execute(TEXT("data.create_data_asset"), CreateDataAssetParams).bSuccess);
	UDataAsset* DataAssetInstance = Cast<UDataAsset>(LoadAsset444(DataAssetPath));
	if (!TestNotNull(TEXT("DataAsset instance loads"), DataAssetInstance))
	{
		return false;
	}
	TestEqual(TEXT("DataAsset default starts Active"), ReadObjectByte444(DataAssetInstance, FName(TEXT("Mode"))), static_cast<int64>(1));
	auto ReloadDataAsset = [&]() -> UDataAsset*
	{
		DataAssetInstance = Cast<UDataAsset>(LoadAsset444(DataAssetPath));
		return DataAssetInstance;
	};

	auto AssertEnumValues = [&](const int32 ExpectedCount, const bool bExpectActive, const int64 ActiveValue) -> void
	{
		const TArray<TSharedPtr<FJsonObject>> Values = GetEnumValues444(Router, EnumPath);
		TestEqual(TEXT("enum value count"), Values.Num(), ExpectedCount);
		const TSharedPtr<FJsonObject> Active = FindNamed444(Values, TEXT("name"), TEXT("Active"));
		if (bExpectActive)
		{
			if (TestNotNull(TEXT("Active value present"), Active.Get()))
			{
				double Value = -1.0;
				TestTrue(TEXT("Active value number"), Active->TryGetNumberField(TEXT("value"), Value) && Value == static_cast<double>(ActiveValue));
			}
		}
		else
		{
			TestNull(TEXT("Active value removed"), Active.Get());
		}
	};

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 enum undo baseline")));

	TSharedPtr<FJsonObject> ForceParams = MakeShared<FJsonObject>();
	ForceParams->SetStringField(TEXT("asset_path"), EnumPath);
	ForceParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	ForceParams->SetBoolField(TEXT("force"), true);
	const FCortexCommandResult Removed = Router.Execute(TEXT("data.update_user_enum"), ForceParams);
	TestTrue(TEXT("forced removal succeeds"), Removed.bSuccess);
	AssertEnumValues(2, false, -1);
	UDataTable* Table = Cast<UDataTable>(LoadAsset444(TablePath));
	int64 RawValue = -1;
	TestTrue(TEXT("R1 raw value readable"), ReadTableRowEnum444(Table, FName(TEXT("R1")), StateProp, RawValue));
	TestEqual(TEXT("R1 active remapped to _MAX (2)"), RawValue, static_cast<int64>(2));
	TestTrue(TEXT("R2 raw value readable"), ReadTableRowEnum444(Table, FName(TEXT("R2")), StateProp, RawValue));
	TestEqual(TEXT("R2 Done renumbered to 1"), RawValue, static_cast<int64>(1));
	TestEqual(TEXT("Blueprint CDO remapped to _MAX (2)"), ReadBlueprintByteCdo444(Blueprint, FName(TEXT("Mode"))), static_cast<int64>(2));
	TestNotNull(TEXT("DataAsset reloads after removal"), ReloadDataAsset());
	TestEqual(TEXT("DataAsset value remapped to _MAX (2)"), ReadObjectByte444(DataAssetInstance, FName(TEXT("Mode"))), static_cast<int64>(2));

	TestTrue(TEXT("undo returns true"), GEditor->UndoTransaction());
	AssertEnumValues(3, true, 1);
	TestEqual(TEXT("undo restores Blueprint CDO Active (1)"), ReadBlueprintByteCdo444(Blueprint, FName(TEXT("Mode"))), static_cast<int64>(1));
	TestNotNull(TEXT("DataAsset reloads after undo"), ReloadDataAsset());
	TestEqual(TEXT("undo restores DataAsset Active (1)"), ReadObjectByte444(DataAssetInstance, FName(TEXT("Mode"))), static_cast<int64>(1));
	Table = Cast<UDataTable>(LoadAsset444(TablePath));
	TestTrue(TEXT("R1 raw value readable after undo"), ReadTableRowEnum444(Table, FName(TEXT("R1")), StateProp, RawValue));
	TestEqual(TEXT("undo restores R1 Active (1)"), RawValue, static_cast<int64>(1));
	TestTrue(TEXT("R2 raw value readable after undo"), ReadTableRowEnum444(Table, FName(TEXT("R2")), StateProp, RawValue));
	TestEqual(TEXT("undo restores R2 Done (2)"), RawValue, static_cast<int64>(2));

	TestTrue(TEXT("redo returns true"), GEditor->RedoTransaction());
	AssertEnumValues(2, false, -1);
	Table = Cast<UDataTable>(LoadAsset444(TablePath));
	TestTrue(TEXT("R1 raw value readable after redo"), ReadTableRowEnum444(Table, FName(TEXT("R1")), StateProp, RawValue));
	TestEqual(TEXT("redo remaps R1 to _MAX (2)"), RawValue, static_cast<int64>(2));
	TestTrue(TEXT("R2 raw value readable after redo"), ReadTableRowEnum444(Table, FName(TEXT("R2")), StateProp, RawValue));
	TestEqual(TEXT("redo keeps R2 Done (1)"), RawValue, static_cast<int64>(1));
	TestEqual(TEXT("redo remaps Blueprint CDO to _MAX (2)"), ReadBlueprintByteCdo444(Blueprint, FName(TEXT("Mode"))), static_cast<int64>(2));
	TestNotNull(TEXT("DataAsset reloads after redo"), ReloadDataAsset());
	TestEqual(TEXT("redo remaps DataAsset value to _MAX (2)"), ReadObjectByte444(DataAssetInstance, FName(TEXT("Mode"))), static_cast<int64>(2));

	// Appending a new enumerator must move old _MAX sentinels in rows and reflected CDOs to the new
	// _MAX (3), never silently turning them into the new token (value 2).
	TSharedPtr<FJsonObject> AppendParams = MakeShared<FJsonObject>();
	AppendParams->SetStringField(TEXT("asset_path"), EnumPath);
	AppendParams->SetArrayField(TEXT("add"), { MakeShared<FJsonValueObject>(MakeValue444(TEXT("NewValue"))) });
	const FCortexCommandResult Appended = Router.Execute(TEXT("data.update_user_enum"), AppendParams);
	TestTrue(TEXT("append succeeds"), Appended.bSuccess);
	const TArray<TSharedPtr<FJsonObject>> Values = GetEnumValues444(Router, EnumPath);
	TestEqual(TEXT("enum has three values after append"), Values.Num(), 3);
	if (const TSharedPtr<FJsonObject> NewValue = FindNamed444(Values, TEXT("name"), TEXT("NewValue")))
	{
		double Value = -1.0;
		TestTrue(TEXT("NewValue has value 2"), NewValue->TryGetNumberField(TEXT("value"), Value) && Value == 2.0);
	}
	else
	{
		AddError(TEXT("NewValue missing after append"));
	}
	Table = Cast<UDataTable>(LoadAsset444(TablePath));
	TestTrue(TEXT("R1 raw value readable after append"), ReadTableRowEnum444(Table, FName(TEXT("R1")), StateProp, RawValue));
	TestEqual(TEXT("old _MAX row remapped to new _MAX (3)"), RawValue, static_cast<int64>(3));
	TestTrue(TEXT("R2 raw value readable after append"), ReadTableRowEnum444(Table, FName(TEXT("R2")), StateProp, RawValue));
	TestEqual(TEXT("Done stays value 1 after append"), RawValue, static_cast<int64>(1));
	TestEqual(TEXT("old _MAX Blueprint CDO remapped to new _MAX (3)"),
		ReadBlueprintByteCdo444(Blueprint, FName(TEXT("Mode"))), static_cast<int64>(3));
	TestNotNull(TEXT("DataAsset reloads after append"), ReloadDataAsset());
	TestEqual(TEXT("old _MAX DataAsset value remapped to new _MAX (3)"),
		ReadObjectByte444(DataAssetInstance, FName(TEXT("Mode"))), static_cast<int64>(3));
	TestTrue(TEXT("updated enum keeps RF_Transactional"), EnumAsset != nullptr && EnumAsset->HasAnyFlags(RF_Transactional));

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 enum undo cleanup")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesProbePreservesRedoTest,
	"Cortex.Data.UserTypes.ProbePreservesRedo",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesProbePreservesRedoTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	if (GEditor == nullptr || !GEditor->CanTransact() || GEditor->Trans == nullptr)
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();
	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_Redo"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, { MakeField444(TEXT("Alpha"), TEXT("int")) })).bSuccess);

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 redo baseline")));
	TSharedPtr<FJsonObject> UpdateParams = MakeShared<FJsonObject>();
	UpdateParams->SetStringField(TEXT("asset_path"), StructPath);
	UpdateParams->SetArrayField(TEXT("add"), FieldArray444({ MakeField444(TEXT("Beta"), TEXT("int")) }));
	TestTrue(TEXT("baseline update succeeds"), Router.Execute(TEXT("data.update_user_struct"), UpdateParams).bSuccess);
	TestTrue(TEXT("baseline undo succeeds"), GEditor->UndoTransaction());
	TestTrue(TEXT("redo available after undo"), GEditor->Trans->CanRedo());
	const FString RedoTitle = GEditor->Trans->GetRedoContext().Title.ToString();
	const int32 QueueLength = GEditor->Trans->GetQueueLength();
	auto AssertRedoIntact = [&](const TCHAR* Context)
	{
		TestTrue(*FString::Printf(TEXT("%s: redo still available"), Context), GEditor->Trans->CanRedo());
		TestEqual(*FString::Printf(TEXT("%s: redo title unchanged"), Context), GEditor->Trans->GetRedoContext().Title.ToString(), RedoTitle);
		TestEqual(*FString::Printf(TEXT("%s: undo queue unchanged"), Context), GEditor->Trans->GetQueueLength(), QueueLength);
	};

	{
		const FCortexCommandResult Preview = Router.Execute(
			TEXT("data.create_user_struct"),
			CreateStructParams444(Fixture.ObjectPath(TEXT("UDS_Preview")), { MakeField444(TEXT("Gamma"), TEXT("float")) }, true));
		TestTrue(TEXT("struct dry-run preview succeeds"), Preview.bSuccess);
		AssertRedoIntact(TEXT("successful struct dry-run"));
	}
	{
		TSharedPtr<FJsonObject> BadParams = MakeShared<FJsonObject>();
		BadParams->SetStringField(TEXT("asset_path"), StructPath);
		BadParams->SetBoolField(TEXT("dry_run"), true);
		BadParams->SetArrayField(TEXT("add"), FieldArray444({ MakeField444(TEXT("Broken"), TEXT("int"), TEXT("not_an_int")) }));
		const FCortexCommandResult Rejected = Router.Execute(TEXT("data.update_user_struct"), BadParams);
		TestFalse(TEXT("invalid default refused"), Rejected.bSuccess);
		TestEqual(TEXT("invalid default code"), Rejected.ErrorCode, CortexErrorCodes::InvalidField);
		AssertRedoIntact(TEXT("rejected struct dry-run"));
	}
	{
		TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
		EnumParams->SetStringField(TEXT("asset_path"), Fixture.ObjectPath(TEXT("UDE_Preview")));
		EnumParams->SetArrayField(TEXT("values"), { MakeShared<FJsonValueObject>(MakeValue444(TEXT("One"), TEXT("First"))) });
		EnumParams->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult Preview = Router.Execute(TEXT("data.create_user_enum"), EnumParams);
		TestTrue(TEXT("enum dry-run preview succeeds"), Preview.bSuccess);
		AssertRedoIntact(TEXT("successful enum dry-run"));
	}
	{
		const FString CreatedEnumPath = Fixture.ObjectPath(TEXT("UDE_Created"));
		TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
		EnumParams->SetStringField(TEXT("asset_path"), CreatedEnumPath);
		EnumParams->SetArrayField(TEXT("values"), { MakeShared<FJsonValueObject>(MakeValue444(TEXT("One"), TEXT("First"))) });
		const FCortexCommandResult Created = Router.Execute(TEXT("data.create_user_enum"), EnumParams);
		TestTrue(TEXT("enum with custom display created"), Created.bSuccess);
		AssertRedoIntact(TEXT("actual enum creation"));
		if (UUserDefinedEnum* CreatedEnum = Cast<UUserDefinedEnum>(LoadAsset444(CreatedEnumPath)))
		{
			TestTrue(TEXT("created enum keeps RF_Transactional"), CreatedEnum->HasAnyFlags(RF_Transactional));
		}
		else
		{
			AddError(TEXT("created enum does not load"));
		}
	}

	TestTrue(TEXT("redo succeeds after previews"), GEditor->RedoTransaction());
	const TArray<TSharedPtr<FJsonObject>> Fields = GetStructFields444(Router, StructPath);
	TestTrue(TEXT("redo restores Beta"), FindNamed444(Fields, TEXT("name"), TEXT("Beta")).IsValid());
	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 redo cleanup")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumDisplayLimitsAndStrictParamsTest,
	"Cortex.Data.UserTypes.EnumDisplayLimitsAndStrictParams",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumDisplayLimitsAndStrictParamsTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	// Create with display names that collide with appended tokens' default displays.
	{
		const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Displays"));
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), EnumPath);
		Params->SetArrayField(TEXT("values"), {
			MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"), TEXT("Done"))),
			MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"), TEXT("Finished"))),
		});
		const FCortexCommandResult Created = Router.Execute(TEXT("data.create_user_enum"), Params);
		TestTrue(TEXT("create with swapped default display names succeeds"), Created.bSuccess);
		if (!Created.bSuccess)
		{
			AddError(Created.ErrorMessage);
		}
		const TArray<TSharedPtr<FJsonObject>> Values = GetEnumValues444(Router, EnumPath);
		const TSharedPtr<FJsonObject> Active = FindNamed444(Values, TEXT("name"), TEXT("Active"));
		const TSharedPtr<FJsonObject> Done = FindNamed444(Values, TEXT("name"), TEXT("Done"));
		if (TestNotNull(TEXT("Active present"), Active.Get()) && TestNotNull(TEXT("Done present"), Done.Get()))
		{
			TestEqual(TEXT("Active display Done"), Active->GetStringField(TEXT("display_name")), TEXT("Done"));
			TestEqual(TEXT("Done display Finished"), Done->GetStringField(TEXT("display_name")), TEXT("Finished"));
		}
	}

	// Update add with display names colliding with another appended token's default display.
	{
		const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_DisplayUpdate"));
		TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
		CreateParams->SetStringField(TEXT("asset_path"), EnumPath);
		CreateParams->SetArrayField(TEXT("values"), { MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))) });
		TestTrue(TEXT("update-test enum created"), Router.Execute(TEXT("data.create_user_enum"), CreateParams).bSuccess);
		TSharedPtr<FJsonObject> UpdateParams = MakeShared<FJsonObject>();
		UpdateParams->SetStringField(TEXT("asset_path"), EnumPath);
		UpdateParams->SetArrayField(TEXT("add"), {
			MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"), TEXT("Done"))),
			MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"), TEXT("Finished"))),
		});
		const FCortexCommandResult Updated = Router.Execute(TEXT("data.update_user_enum"), UpdateParams);
		TestTrue(TEXT("update with swapped default display names succeeds"), Updated.bSuccess);
		if (!Updated.bSuccess)
		{
			AddError(Updated.ErrorMessage);
		}
		const TArray<TSharedPtr<FJsonObject>> Values = GetEnumValues444(Router, EnumPath);
		TestEqual(TEXT("enum values after display update"), Values.Num(), 3);
		if (const TSharedPtr<FJsonObject> Active = FindNamed444(Values, TEXT("name"), TEXT("Active")))
		{
			TestEqual(TEXT("updated Active display Done"), Active->GetStringField(TEXT("display_name")), TEXT("Done"));
		}
		if (const TSharedPtr<FJsonObject> Done = FindNamed444(Values, TEXT("name"), TEXT("Done")))
		{
			TestEqual(TEXT("updated Done display Finished"), Done->GetStringField(TEXT("display_name")), TEXT("Finished"));
		}
		if (UUserDefinedEnum* UpdatedEnum = Cast<UUserDefinedEnum>(LoadAsset444(EnumPath)))
		{
			TestTrue(TEXT("updated enum keeps RF_Transactional"), UpdatedEnum->HasAnyFlags(RF_Transactional));
		}
	}

	// Display names equal to the generated _MAX sentinel are rejected before any rename runs.
	{
		const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Sentinel"));
		TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
		CreateParams->SetStringField(TEXT("asset_path"), EnumPath);
		CreateParams->SetArrayField(TEXT("values"), {
			MakeShared<FJsonValueObject>(MakeValue444(TEXT("One"))),
			MakeShared<FJsonValueObject>(MakeValue444(TEXT("Two"))),
		});
		TestTrue(TEXT("sentinel-test enum created"), Router.Execute(TEXT("data.create_user_enum"), CreateParams).bSuccess);
		UUserDefinedEnum* EnumAsset = Cast<UUserDefinedEnum>(LoadAsset444(EnumPath));
		if (!TestNotNull(TEXT("sentinel enum loads"), EnumAsset)
			|| !TestTrue(TEXT("created enum is transactional"), EnumAsset->HasAnyFlags(RF_Transactional)))
		{
			return false;
		}
		const FString MaxDisplay = EnumAsset->GetDisplayNameTextByIndex(EnumAsset->NumEnums() - 1).ToString();
		TestFalse(TEXT("generated _MAX display name resolved"), MaxDisplay.IsEmpty());
		TSharedPtr<FJsonObject> UpdateParams = MakeShared<FJsonObject>();
		UpdateParams->SetStringField(TEXT("asset_path"), EnumPath);
		TSharedPtr<FJsonObject> RenameMap = MakeShared<FJsonObject>();
		RenameMap->SetStringField(TEXT("One"), TEXT("Renamed"));
		RenameMap->SetStringField(TEXT("Two"), MaxDisplay);
		UpdateParams->SetObjectField(TEXT("rename"), RenameMap);
		const FCortexCommandResult Rejected = Router.Execute(TEXT("data.update_user_enum"), UpdateParams);
		TestFalse(TEXT("sentinel display rename refused"), Rejected.bSuccess);
		TestEqual(TEXT("sentinel display refusal code"), Rejected.ErrorCode, CortexErrorCodes::InvalidField);
		const TArray<TSharedPtr<FJsonObject>> Values = GetEnumValues444(Router, EnumPath);
		if (const TSharedPtr<FJsonObject> One = FindNamed444(Values, TEXT("name"), TEXT("One")))
		{
			TestEqual(TEXT("first rename did not partially apply"), One->GetStringField(TEXT("display_name")), TEXT("One"));
		}
		if (const TSharedPtr<FJsonObject> Two = FindNamed444(Values, TEXT("name"), TEXT("Two")))
		{
			TestEqual(TEXT("second display unchanged"), Two->GetStringField(TEXT("display_name")), TEXT("Two"));
		}
		TestTrue(TEXT("enum keeps RF_Transactional after sentinel refusal"), EnumAsset->HasAnyFlags(RF_Transactional));
	}

	// Enum capacity: adding before removals would momentarily exceed the 254-value limit.
	{
		const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Max254"));
		TArray<TSharedPtr<FJsonValue>> Values;
		for (int32 Index = 0; Index < 254; ++Index)
		{
			Values.Add(MakeShared<FJsonValueObject>(MakeValue444(FString::Printf(TEXT("V%d"), Index))));
		}
		TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
		CreateParams->SetStringField(TEXT("asset_path"), EnumPath);
		CreateParams->SetArrayField(TEXT("values"), Values);
		const FCortexCommandResult Created = Router.Execute(TEXT("data.create_user_enum"), CreateParams);
		TestTrue(TEXT("254-value enum created"), Created.bSuccess);
		if (Created.bSuccess)
		{
			TSharedPtr<FJsonObject> UpdateParams = MakeShared<FJsonObject>();
			UpdateParams->SetStringField(TEXT("asset_path"), EnumPath);
			UpdateParams->SetArrayField(TEXT("add"), { MakeShared<FJsonValueObject>(MakeValue444(TEXT("Extra"))) });
			UpdateParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("V0") }));
			const FCortexCommandResult Rejected = Router.Execute(TEXT("data.update_user_enum"), UpdateParams);
			TestFalse(TEXT("intermediate 255-value update refused"), Rejected.bSuccess);
			TestEqual(TEXT("intermediate limit error code"), Rejected.ErrorCode, CortexErrorCodes::InvalidField);
			TestEqual(TEXT("254 values remain after refusal"), GetEnumValues444(Router, EnumPath).Num(), 254);
		}
	}

	// Strict JSON types for declared booleans/strings and nested descriptors.
	{
		const FString StructPath = Fixture.ObjectPath(TEXT("UDS_Strict"));
		TestTrue(TEXT("strict struct created"), Router.Execute(
			TEXT("data.create_user_struct"),
			CreateStructParams444(StructPath, { MakeField444(TEXT("Alpha"), TEXT("int")) })).bSuccess);

		TSharedPtr<FJsonObject> NumericDryRun = MakeShared<FJsonObject>();
		NumericDryRun->SetStringField(TEXT("asset_path"), StructPath);
		NumericDryRun->SetNumberField(TEXT("dry_run"), 1);
		NumericDryRun->SetArrayField(TEXT("add"), FieldArray444({ MakeField444(TEXT("Beta"), TEXT("int")) }));
		const FCortexCommandResult RejectedBool = Router.Execute(TEXT("data.update_user_struct"), NumericDryRun);
		TestFalse(TEXT("numeric dry_run refused"), RejectedBool.bSuccess);
		TestEqual(TEXT("numeric dry_run error code"), RejectedBool.ErrorCode, CortexErrorCodes::InvalidField);
		TestEqual(TEXT("struct unchanged after numeric dry_run"), GetStructFields444(Router, StructPath).Num(), 1);

		TSharedPtr<FJsonObject> NumericPath = CreateStructParams444(Fixture.ObjectPath(TEXT("UDS_BadPath")), {});
		NumericPath->SetNumberField(TEXT("asset_path"), 123);
		TestEqual(TEXT("numeric asset_path refused"), Router.Execute(TEXT("data.create_user_struct"), NumericPath).ErrorCode, CortexErrorCodes::InvalidField);

		TSharedPtr<FJsonObject> BadDefaultField = MakeShared<FJsonObject>();
		BadDefaultField->SetStringField(TEXT("name"), TEXT("Value"));
		BadDefaultField->SetStringField(TEXT("type"), TEXT("int"));
		BadDefaultField->SetNumberField(TEXT("default"), 5);
		TSharedPtr<FJsonObject> BadDefaultParams = CreateStructParams444(Fixture.ObjectPath(TEXT("UDS_BadDefault")), {});
		BadDefaultParams->SetArrayField(TEXT("fields"), FieldArray444({ BadDefaultField }));
		TestEqual(TEXT("numeric nested default refused"), Router.Execute(TEXT("data.create_user_struct"), BadDefaultParams).ErrorCode, CortexErrorCodes::InvalidField);

		TSharedPtr<FJsonObject> BadDisplayValue = MakeShared<FJsonObject>();
		BadDisplayValue->SetStringField(TEXT("name"), TEXT("One"));
		BadDisplayValue->SetNumberField(TEXT("display_name"), 7);
		TSharedPtr<FJsonObject> BadEnumParams = MakeShared<FJsonObject>();
		BadEnumParams->SetStringField(TEXT("asset_path"), Fixture.ObjectPath(TEXT("UDE_BadValue")));
		BadEnumParams->SetArrayField(TEXT("values"), { MakeShared<FJsonValueObject>(BadDisplayValue) });
		TestEqual(TEXT("numeric nested display_name refused"), Router.Execute(TEXT("data.create_user_enum"), BadEnumParams).ErrorCode, CortexErrorCodes::InvalidField);

		const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Strict"));
		TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
		EnumParams->SetStringField(TEXT("asset_path"), EnumPath);
		EnumParams->SetArrayField(TEXT("values"), {
			MakeShared<FJsonValueObject>(MakeValue444(TEXT("One"))),
			MakeShared<FJsonValueObject>(MakeValue444(TEXT("Two"))),
		});
		TestTrue(TEXT("strict enum created"), Router.Execute(TEXT("data.create_user_enum"), EnumParams).bSuccess);
		TSharedPtr<FJsonObject> NumericForce = MakeShared<FJsonObject>();
		NumericForce->SetStringField(TEXT("asset_path"), EnumPath);
		NumericForce->SetArrayField(TEXT("remove"), StringArray444({ TEXT("One") }));
		NumericForce->SetNumberField(TEXT("force"), 1);
		const FCortexCommandResult RejectedForce = Router.Execute(TEXT("data.update_user_enum"), NumericForce);
		TestFalse(TEXT("numeric force refused"), RejectedForce.bSuccess);
		TestEqual(TEXT("numeric force error code"), RejectedForce.ErrorCode, CortexErrorCodes::InvalidField);
		TestEqual(TEXT("enum unchanged after numeric force"), GetEnumValues444(Router, EnumPath).Num(), 2);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesStructCaseOnlyRenameAtomicTest,
	"Cortex.Data.UserTypes.StructCaseOnlyRenameAtomic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesStructCaseOnlyRenameAtomicTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();
	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_Case"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, {
			MakeField444(TEXT("Alpha"), TEXT("int")),
			MakeField444(TEXT("Beta"), TEXT("string")),
		})).bSuccess);

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), StructPath);
	Params->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Beta") }));
	TSharedPtr<FJsonObject> RenameMap = MakeShared<FJsonObject>();
	RenameMap->SetStringField(TEXT("Alpha"), TEXT("alpha"));
	Params->SetObjectField(TEXT("rename"), RenameMap);
	const FCortexCommandResult Rejected = Router.Execute(TEXT("data.update_user_struct"), Params);
	TestFalse(TEXT("case-only rename refused"), Rejected.bSuccess);
	TestEqual(TEXT("case-only rename code"), Rejected.ErrorCode, CortexErrorCodes::InvalidField);
	const TArray<TSharedPtr<FJsonObject>> Fields = GetStructFields444(Router, StructPath);
	TestEqual(TEXT("both fields remain after refusal"), Fields.Num(), 2);
	TestTrue(TEXT("Alpha remains"), FindNamed444(Fields, TEXT("name"), TEXT("Alpha")).IsValid());
	TestTrue(TEXT("Beta was not removed"), FindNamed444(Fields, TEXT("name"), TEXT("Beta")).IsValid());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesCreateTableFromUnloadedStructTest,
	"Cortex.Data.UserTypes.CreateTableFromUnloadedStruct",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesCreateTableFromUnloadedStructTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();
	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_Unloaded"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, { MakeField444(TEXT("Speed"), TEXT("float")) })).bSuccess);
	if (!TestTrue(TEXT("struct package unloads"), FFixture444::UnloadPackages444({ StructPath })))
	{
		return false;
	}
	const FString PackageName = FPackageName::ObjectPathToPackageName(StructPath);
	TestNull(TEXT("struct package gone from memory"), FindPackage(nullptr, *PackageName));

	TSharedPtr<FJsonObject> TableParams = MakeShared<FJsonObject>();
	TableParams->SetStringField(TEXT("table_path"), Fixture.ObjectPath(TEXT("DT_UnloadedStruct")));
	TableParams->SetStringField(TEXT("row_struct"), StructPath);
	const FCortexCommandResult Created = Router.Execute(TEXT("data.create_datatable"), TableParams);
	TestTrue(TEXT("create_datatable resolves unloaded mounted struct"), Created.bSuccess);
	if (!Created.bSuccess)
	{
		AddError(Created.ErrorMessage);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumHashedContainerKeyRefusalTest,
	"Cortex.Data.UserTypes.EnumHashedContainerKeyRefusal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumHashedContainerKeyRefusalTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Map"));
	TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
	EnumParams->SetStringField(TEXT("asset_path"), EnumPath);
	EnumParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), EnumParams).bSuccess);
	UUserDefinedEnum* EnumAsset = Cast<UUserDefinedEnum>(LoadAsset444(EnumPath));

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_MapRow"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, { MakeField444(TEXT("Marker"), TEXT("bool")) })).bSuccess);
	UUserDefinedStruct* RowStruct = Cast<UUserDefinedStruct>(LoadAsset444(StructPath));
	if (!TestNotNull(TEXT("row struct loads"), RowStruct) || !TestNotNull(TEXT("target enum loads"), EnumAsset))
	{
		return false;
	}

	FEdGraphPinType MapType;
	MapType.PinCategory = UEdGraphSchema_K2::PC_Byte;
	MapType.PinSubCategoryObject = EnumAsset;
	MapType.ContainerType = EPinContainerType::Map;
	MapType.PinValueType.TerminalCategory = UEdGraphSchema_K2::PC_Int;
	if (!TestTrue(TEXT("map member added"), FStructureEditorUtils::AddVariable(RowStruct, MapType)))
	{
		return false;
	}
	const FGuid MapGuid = FStructureEditorUtils::GetVarDesc(RowStruct).Last().VarGuid;
	TestTrue(TEXT("map member renamed"), FStructureEditorUtils::RenameVariable(RowStruct, MapGuid, TEXT("StateMap")));
	TestFalse(TEXT("map struct compiled"), RowStruct->Status == UDSS_Error);
	Fixture.SaveAsset444(RowStruct);

	const FString MapProp = FieldPropertyName444(GetStructFields444(Router, StructPath), TEXT("StateMap"));
	if (!TestFalse(TEXT("map property name resolved"), MapProp.IsEmpty()))
	{
		return false;
	}

	const FString TablePath = Fixture.ObjectPath(TEXT("DT_MapRows"));
	TSharedPtr<FJsonObject> TableParams = MakeShared<FJsonObject>();
	TableParams->SetStringField(TEXT("table_path"), TablePath);
	TableParams->SetStringField(TEXT("row_struct"), StructPath);
	TestTrue(TEXT("table created"), Router.Execute(TEXT("data.create_datatable"), TableParams).bSuccess);
	UDataTable* Table = Cast<UDataTable>(LoadAsset444(TablePath));
	if (!TestNotNull(TEXT("table loads"), Table) || Table->GetRowStruct() == nullptr)
	{
		return false;
	}

	// Add a row in memory (default-initialized, then populate the map with two enum keys).
	TArray<uint8> RowBuffer;
	RowBuffer.SetNumZeroed(Table->GetRowStruct()->GetStructureSize());
	Table->GetRowStruct()->InitializeStruct(RowBuffer.GetData());
	Table->AddRow(FName(TEXT("R1")), RowBuffer.GetData(), Table->GetRowStruct());
	Table->GetRowStruct()->DestroyStruct(RowBuffer.GetData());
	uint8* RowPtr = Table->GetRowMap().FindRef(FName(TEXT("R1")));
	FMapProperty* MapProperty = FindFProperty<FMapProperty>(Table->GetRowStruct(), FName(*MapProp));
	if (!TestNotNull(TEXT("row memory present"), RowPtr) || !TestNotNull(TEXT("map property found"), MapProperty))
	{
		return false;
	}
	FScriptMapHelper Helper(MapProperty, MapProperty->ContainerPtrToValuePtr<void>(RowPtr));
	uint8 KeyActive[16] = { 1 };
	uint8 KeyDone[16] = { 2 };
	int32 MapValue = 7;
	Helper.AddPair(KeyActive, &MapValue);
	Helper.AddPair(KeyDone, &MapValue);
	TestEqual(TEXT("map has two enum key entries"), Helper.Num(), 2);

	// Removing both values maps both keys to the same _MAX; the command must refuse instead of
	// corrupting hashed keys in place, and leave the enum and table untouched. dry_run reports the
	// same refusal.
	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), EnumPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active"), TEXT("Done") }));
	RemoveParams->SetBoolField(TEXT("force"), true);
	TSharedPtr<FJsonObject> DryParams = MakeShared<FJsonObject>();
	DryParams->SetStringField(TEXT("asset_path"), EnumPath);
	DryParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active"), TEXT("Done") }));
	DryParams->SetBoolField(TEXT("force"), true);
	DryParams->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult DryRefused = Router.Execute(TEXT("data.update_user_enum"), DryParams);
	TestFalse(TEXT("hashed map key remap refused in dry_run"), DryRefused.bSuccess);
	TestEqual(TEXT("dry_run hashed map key refusal code"), DryRefused.ErrorCode, CortexErrorCodes::InvalidOperation);
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_enum"), RemoveParams);
	TestFalse(TEXT("hashed map key remap refused"), Refused.bSuccess);
	TestEqual(TEXT("hashed map key refusal code"), Refused.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("enum unchanged after hashed key refusal"), GetEnumValues444(Router, EnumPath).Num(), 3);
	TestEqual(TEXT("map entries unchanged after refusal"), Helper.Num(), 2);
	TestTrue(TEXT("enum keeps RF_Transactional after refusal"), EnumAsset != nullptr && EnumAsset->HasAnyFlags(RF_Transactional));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumSentinelDisplayPreviewTest,
	"Cortex.Data.UserTypes.EnumSentinelDisplayPreview",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumSentinelDisplayPreviewTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Mode"));
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), EnumPath);
	CreateParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Mode_Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Mode_Active"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), CreateParams).bSuccess);

	// Adding a value whose name breaks the shared Mode_ prefix moves the sentinel to UDE_MAX;
	// its default display must be rejected during validation, not after native append.
	const FString PlannedSentinelDisplay = FName::NameToDisplayString(TEXT("UDE_MAX"), false);
	auto MakeAddParams = [&](const bool bDryRun) -> TSharedPtr<FJsonObject>
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), EnumPath);
		Params->SetArrayField(TEXT("add"), {
			MakeShared<FJsonValueObject>(MakeValue444(TEXT("Other"), PlannedSentinelDisplay)),
		});
		Params->SetBoolField(TEXT("dry_run"), bDryRun);
		return Params;
	};

	const FCortexCommandResult DryRefused = Router.Execute(TEXT("data.update_user_enum"), MakeAddParams(true));
	TestFalse(TEXT("sentinel display collision refused in dry_run"), DryRefused.bSuccess);
	TestEqual(TEXT("dry_run sentinel display refusal code"), DryRefused.ErrorCode, CortexErrorCodes::InvalidField);
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_enum"), MakeAddParams(false));
	TestFalse(TEXT("sentinel display collision refused"), Refused.bSuccess);
	TestEqual(TEXT("apply sentinel display refusal code"), Refused.ErrorCode, CortexErrorCodes::InvalidField);
	TestEqual(TEXT("enum unchanged after sentinel display refusal"), GetEnumValues444(Router, EnumPath).Num(), 2);

	// Adding the token that would be the first sentinel candidate makes the engine choose the
	// suffixed candidate; the display of that actual sentinel must also be rejected in preview.
	const FString SuffixedSentinelDisplay = FName::NameToDisplayString(TEXT("UDE_0_MAX"), false);
	auto MakeCollidingTokenParams = [&](const bool bDryRun) -> TSharedPtr<FJsonObject>
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), EnumPath);
		Params->SetArrayField(TEXT("add"), {
			MakeShared<FJsonValueObject>(MakeValue444(TEXT("UDE_MAX"), SuffixedSentinelDisplay)),
		});
		Params->SetBoolField(TEXT("dry_run"), bDryRun);
		return Params;
	};
	const FCortexCommandResult SuffixDryRefused = Router.Execute(TEXT("data.update_user_enum"), MakeCollidingTokenParams(true));
	TestFalse(TEXT("suffixed sentinel display collision refused in dry_run"), SuffixDryRefused.bSuccess);
	TestEqual(TEXT("dry_run suffixed sentinel refusal code"), SuffixDryRefused.ErrorCode, CortexErrorCodes::InvalidField);
	const FCortexCommandResult SuffixRefused = Router.Execute(TEXT("data.update_user_enum"), MakeCollidingTokenParams(false));
	TestFalse(TEXT("suffixed sentinel display collision refused"), SuffixRefused.bSuccess);
	TestEqual(TEXT("apply suffixed sentinel refusal code"), SuffixRefused.ErrorCode, CortexErrorCodes::InvalidField);
	TestEqual(TEXT("enum unchanged after suffixed sentinel refusal"), GetEnumValues444(Router, EnumPath).Num(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumReflectedMapKeyRefusalTest,
	"Cortex.Data.UserTypes.EnumReflectedMapKeyRefusal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumReflectedMapKeyRefusalTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_ReflectedMap"));
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), EnumPath);
	CreateParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), CreateParams).bSuccess);
	UUserDefinedEnum* EnumAsset = Cast<UUserDefinedEnum>(LoadAsset444(EnumPath));
	if (!TestNotNull(TEXT("enum loads"), EnumAsset))
	{
		return false;
	}

	UBlueprint* Blueprint = Fixture.MakeDataAssetBlueprintClassWithEnumMapVariable(
		TEXT("BP_ReflectedMapDA"), EnumAsset, TEXT("StateMap"));
	if (!TestNotNull(TEXT("map Blueprint") , Blueprint)
		|| !TestNotNull(TEXT("map Blueprint generated class"), Blueprint->GeneratedClass.Get()))
	{
		return false;
	}
	FMapProperty* MapProp = FindFProperty<FMapProperty>(Blueprint->GeneratedClass, FName(TEXT("StateMap")));
	UObject* CDO = Blueprint->GeneratedClass->GetDefaultObject();
	if (!TestNotNull(TEXT("reflected map property"), MapProp) || !TestNotNull(TEXT("CDO"), CDO))
	{
		return false;
	}
	FScriptMapHelper MapHelper(MapProp, MapProp->ContainerPtrToValuePtr<void>(CDO));
	auto AddMapKey = [&](const int64 EnumValue, const int32 IntValue) -> bool
	{
		FProperty* KeyProp = MapProp->KeyProp;
		if (KeyProp == nullptr)
		{
			return false;
		}
		TArray<uint8> KeyStorage;
		KeyStorage.SetNumZeroed(KeyProp->GetSize());
		if (!SetEnumRaw444(KeyProp, KeyStorage.GetData(), EnumValue))
		{
			return false;
		}
		int32 Value = IntValue;
		MapHelper.AddPair(KeyStorage.GetData(), &Value);
		return true;
	};
	TestTrue(TEXT("CDO map Active key added"), AddMapKey(1, 10));
	TestTrue(TEXT("CDO map Done key added"), AddMapKey(2, 20));
	Blueprint->MarkPackageDirty();
	TestEqual(TEXT("CDO map has two enum keys"), MapHelper.Num(), 2);

	auto MakeRemoveParams = [&](const bool bDryRun) -> TSharedPtr<FJsonObject>
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), EnumPath);
		Params->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active"), TEXT("Done") }));
		Params->SetBoolField(TEXT("force"), true);
		Params->SetBoolField(TEXT("dry_run"), bDryRun);
		return Params;
	};
	const FCortexCommandResult DryRefused = Router.Execute(TEXT("data.update_user_enum"), MakeRemoveParams(true));
	TestFalse(TEXT("reflected map key remap refused in dry_run"), DryRefused.bSuccess);
	TestEqual(TEXT("dry_run reflected map key refusal code"), DryRefused.ErrorCode, CortexErrorCodes::InvalidOperation);
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_enum"), MakeRemoveParams(false));
	TestFalse(TEXT("reflected map key remap refused"), Refused.bSuccess);
	TestEqual(TEXT("reflected map key refusal code"), Refused.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("enum unchanged after reflected map key refusal"), GetEnumValues444(Router, EnumPath).Num(), 3);
	TestEqual(TEXT("reflected CDO map unchanged after refusal"), MapHelper.Num(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumArrayDataAssetRemapTest,
	"Cortex.Data.UserTypes.EnumArrayDataAssetRemap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumArrayDataAssetRemapTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	if (GEditor == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Array"));
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), EnumPath);
	CreateParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), CreateParams).bSuccess);
	UUserDefinedEnum* EnumAsset = Cast<UUserDefinedEnum>(LoadAsset444(EnumPath));
	if (!TestNotNull(TEXT("enum loads"), EnumAsset))
	{
		return false;
	}

	UBlueprint* DataAssetClass = Fixture.MakeDataAssetBlueprintClassWithEnumArrayVariable(
		TEXT("BP_ArrayDA"), EnumAsset, TEXT("States"));
	if (!TestNotNull(TEXT("array DataAsset class"), DataAssetClass)
		|| !TestNotNull(TEXT("array DataAsset class generated"), DataAssetClass->GeneratedClass.Get()))
	{
		return false;
	}
	const FString DataAssetPath = Fixture.ObjectPath(TEXT("DA_Array"));
	TSharedPtr<FJsonObject> CreateDataAssetParams = MakeShared<FJsonObject>();
	CreateDataAssetParams->SetStringField(TEXT("class_name"), DataAssetClass->GeneratedClass->GetName());
	CreateDataAssetParams->SetStringField(TEXT("asset_path"), DataAssetPath);
	const FCortexCommandResult DataAssetCreated = Router.Execute(TEXT("data.create_data_asset"), CreateDataAssetParams);
	TestTrue(TEXT("array DataAsset created"), DataAssetCreated.bSuccess);
	UDataAsset* DataAssetInstance = Cast<UDataAsset>(LoadAsset444(DataAssetPath));
	if (!TestNotNull(TEXT("array DataAsset instance loads"), DataAssetInstance))
	{
		return false;
	}
	TestTrue(TEXT("array element 0 Active set"), SetEnumArrayElement444(DataAssetInstance, FName(TEXT("States")), 0, 1));
	TestTrue(TEXT("array element 1 Done set"), SetEnumArrayElement444(DataAssetInstance, FName(TEXT("States")), 1, 2));
	Fixture.SaveAsset444(DataAssetInstance);

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 array remap baseline")));
	TSharedPtr<FJsonObject> RefuseParams = MakeShared<FJsonObject>();
	RefuseParams->SetStringField(TEXT("asset_path"), EnumPath);
	RefuseParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_enum"), RefuseParams);
	TestFalse(TEXT("array DataAsset usage blocks unforced removal"), Refused.bSuccess);
	TestEqual(TEXT("array usage refusal code"), Refused.ErrorCode, CortexErrorCodes::HasReferences);
	TestTrue(TEXT("array DataAsset listed as referencer"),
		ContainsPath444(Objects444(Refused.ErrorDetails, TEXT("referencers")), DataAssetPath));
	TestEqual(TEXT("array DataAsset unchanged after refusal"),
		ReadEnumArrayElement444(DataAssetInstance, FName(TEXT("States")), 0), static_cast<int64>(1));

	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), EnumPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	RemoveParams->SetBoolField(TEXT("force"), true);
	auto ReloadDataAsset = [&]() -> UDataAsset*
	{
		DataAssetInstance = Cast<UDataAsset>(LoadAsset444(DataAssetPath));
		TestNotNull(TEXT("array DataAsset reloads"), DataAssetInstance);
		return DataAssetInstance;
	};

	const FCortexCommandResult Removed = Router.Execute(TEXT("data.update_user_enum"), RemoveParams);
	TestTrue(TEXT("forced removal succeeds"), Removed.bSuccess);
	ReloadDataAsset();
	TestEqual(TEXT("array Active remapped to _MAX (2)"), ReadEnumArrayElement444(DataAssetInstance, FName(TEXT("States")), 0), static_cast<int64>(2));
	TestEqual(TEXT("array Done renumbered to 1"), ReadEnumArrayElement444(DataAssetInstance, FName(TEXT("States")), 1), static_cast<int64>(1));

	TestTrue(TEXT("undo returns true"), GEditor->UndoTransaction());
	ReloadDataAsset();
	TestEqual(TEXT("undo restores array Active (1)"), ReadEnumArrayElement444(DataAssetInstance, FName(TEXT("States")), 0), static_cast<int64>(1));
	TestEqual(TEXT("undo restores array Done (2)"), ReadEnumArrayElement444(DataAssetInstance, FName(TEXT("States")), 1), static_cast<int64>(2));
	TestEqual(TEXT("undo restores enum value count"), GetEnumValues444(Router, EnumPath).Num(), 3);

	TestTrue(TEXT("redo returns true"), GEditor->RedoTransaction());
	ReloadDataAsset();
	TestEqual(TEXT("redo remaps array Active to _MAX (2)"), ReadEnumArrayElement444(DataAssetInstance, FName(TEXT("States")), 0), static_cast<int64>(2));
	TestEqual(TEXT("redo keeps array Done at 1"), ReadEnumArrayElement444(DataAssetInstance, FName(TEXT("States")), 1), static_cast<int64>(1));
	TestEqual(TEXT("redo enum value count"), GetEnumValues444(Router, EnumPath).Num(), 2);

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 array remap cleanup")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumUnsavedDataAssetInstanceInUseTest,
	"Cortex.Data.UserTypes.EnumUnsavedDataAssetInstanceInUse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumUnsavedDataAssetInstanceInUseTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_UnsavedInstance"));
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), EnumPath);
	CreateParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), CreateParams).bSuccess);
	UUserDefinedEnum* EnumAsset = Cast<UUserDefinedEnum>(LoadAsset444(EnumPath));
	if (!TestNotNull(TEXT("enum loads"), EnumAsset))
	{
		return false;
	}

	const FString BlueprintName = TEXT("BP_UnsavedInstanceClass");
	UPackage* BlueprintPackage = CreatePackage(*Fixture.PackagePath(BlueprintName));
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		UDataAsset::StaticClass(),
		BlueprintPackage,
		FName(*BlueprintName),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass(),
		NAME_None);
	if (!TestNotNull(TEXT("unsaved DataAsset class Blueprint"), Blueprint)
		|| !TestNotNull(TEXT("unsaved DataAsset class generated"), Blueprint->GeneratedClass.Get()))
	{
		return false;
	}
	FEdGraphPinType Type;
	Type.PinCategory = UEdGraphSchema_K2::PC_Byte;
	Type.PinSubCategoryObject = EnumAsset;
	FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Mode"), Type, TEXT("Idle"));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	BlueprintPackage->MarkPackageDirty();

	const FString InstanceName = TEXT("DA_UnsavedEnumInstance");
	UPackage* InstancePackage = CreatePackage(*Fixture.PackagePath(InstanceName));
	UDataAsset* Instance = NewObject<UDataAsset>(
		InstancePackage,
		Blueprint->GeneratedClass,
		FName(*InstanceName),
		RF_Public | RF_Standalone | RF_Transactional);
	if (!TestNotNull(TEXT("unsaved DataAsset instance"), Instance))
	{
		return false;
	}
	InstancePackage->MarkPackageDirty();
	TestTrue(TEXT("unsaved instance defaults to Active"), SetObjectByte444(Instance, FName(TEXT("Mode")), 1));

	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), EnumPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_enum"), RemoveParams);
	TestFalse(TEXT("unsaved instance usage blocks removal"), Refused.bSuccess);
	TestEqual(TEXT("unsaved instance refusal code"), Refused.ErrorCode, CortexErrorCodes::HasReferences);
	TestTrue(TEXT("unsaved instance listed as referencer"),
		ContainsPath444(Objects444(Refused.ErrorDetails, TEXT("referencers")), Instance->GetPathName()));
	TestEqual(TEXT("enum unchanged after unsaved instance refusal"), GetEnumValues444(Router, EnumPath).Num(), 3);
	TestEqual(TEXT("unsaved instance value unchanged"), ReadObjectByte444(Instance, FName(TEXT("Mode"))), static_cast<int64>(1));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumTokenPrecedenceTest,
	"Cortex.Data.UserTypes.EnumTokenPrecedence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumTokenPrecedenceTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Swap"));
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), EnumPath);
	CreateParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("A"), TEXT("B"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("B"), TEXT("A"))),
	});
	TestTrue(TEXT("swapped-display enum created"), Router.Execute(TEXT("data.create_user_enum"), CreateParams).bSuccess);

	TSharedPtr<FJsonObject> RenameParams = MakeShared<FJsonObject>();
	RenameParams->SetStringField(TEXT("asset_path"), EnumPath);
	TSharedPtr<FJsonObject> RenameMap = MakeShared<FJsonObject>();
	RenameMap->SetStringField(TEXT("A"), TEXT("Alpha"));
	RenameParams->SetObjectField(TEXT("rename"), RenameMap);
	const FCortexCommandResult Renamed = Router.Execute(TEXT("data.update_user_enum"), RenameParams);
	TestTrue(TEXT("token A resolves even when token B displays A"), Renamed.bSuccess);
	if (!Renamed.bSuccess)
	{
		AddError(Renamed.ErrorMessage);
	}
	TArray<TSharedPtr<FJsonObject>> Values = GetEnumValues444(Router, EnumPath);
	if (const TSharedPtr<FJsonObject> A = FindNamed444(Values, TEXT("name"), TEXT("A")))
	{
		TestEqual(TEXT("token A renamed display"), A->GetStringField(TEXT("display_name")), TEXT("Alpha"));
	}
	if (const TSharedPtr<FJsonObject> B = FindNamed444(Values, TEXT("name"), TEXT("B")))
	{
		TestEqual(TEXT("token B display unchanged"), B->GetStringField(TEXT("display_name")), TEXT("A"));
	}

	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), EnumPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("B") }));
	const FCortexCommandResult Removed = Router.Execute(TEXT("data.update_user_enum"), RemoveParams);
	TestTrue(TEXT("token B resolves when another value's display is B"), Removed.bSuccess);
	if (!Removed.bSuccess)
	{
		AddError(Removed.ErrorMessage);
	}
	Values = GetEnumValues444(Router, EnumPath);
	TestEqual(TEXT("one enum value remains"), Values.Num(), 1);
	TestTrue(TEXT("remaining value is token A"), FindNamed444(Values, TEXT("name"), TEXT("A")).IsValid());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesCreatePathAndNameLengthLimitsTest,
	"Cortex.Data.UserTypes.CreatePathAndNameLengthLimits",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesCreatePathAndNameLengthLimitsTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString MismatchedStructPath = FString::Printf(TEXT("%s.Other"), *Fixture.PackagePath(TEXT("UDS_Mismatch")));
	const FCortexCommandResult BadStructPath = Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(MismatchedStructPath, { MakeField444(TEXT("Value"), TEXT("int")) }, true));
	TestFalse(TEXT("struct object name mismatch refused"), BadStructPath.bSuccess);
	TestEqual(TEXT("struct object name mismatch code"), BadStructPath.ErrorCode, CortexErrorCodes::InvalidField);
	TestFalse(TEXT("mismatched struct asset not created"),
		FPackageName::DoesPackageExist(Fixture.PackagePath(TEXT("UDS_Mismatch"))));

	const FString MismatchedEnumPath = FString::Printf(TEXT("%s.Other"), *Fixture.PackagePath(TEXT("UDE_Mismatch")));
	TSharedPtr<FJsonObject> BadEnumPathParams = MakeShared<FJsonObject>();
	BadEnumPathParams->SetStringField(TEXT("asset_path"), MismatchedEnumPath);
	BadEnumPathParams->SetArrayField(TEXT("values"), { MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))) });
	const FCortexCommandResult BadEnumPath = Router.Execute(TEXT("data.create_user_enum"), BadEnumPathParams);
	TestFalse(TEXT("enum object name mismatch refused"), BadEnumPath.bSuccess);
	TestEqual(TEXT("enum object name mismatch code"), BadEnumPath.ErrorCode, CortexErrorCodes::InvalidField);
	TestFalse(TEXT("mismatched enum asset not created"),
		FPackageName::DoesPackageExist(Fixture.PackagePath(TEXT("UDE_Mismatch"))));

	const FString LongFieldName = FString::ChrN(1000, TEXT('A'));
	const FCortexCommandResult LongField = Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(Fixture.ObjectPath(TEXT("UDS_LongField")), { MakeField444(LongFieldName, TEXT("int")) }, true));
	TestFalse(TEXT("overlong struct field name refused"), LongField.bSuccess);
	TestEqual(TEXT("overlong struct field code"), LongField.ErrorCode, CortexErrorCodes::InvalidField);

	const FString LongToken = FString::ChrN(1010, TEXT('E'));
	auto MakeLongEnumParams = [&](const bool bDryRun) -> TSharedPtr<FJsonObject>
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Fixture.ObjectPath(TEXT("UDE_LongToken")));
		Params->SetArrayField(TEXT("values"), { MakeShared<FJsonValueObject>(MakeValue444(LongToken)) });
		Params->SetBoolField(TEXT("dry_run"), bDryRun);
		return Params;
	};
	const FCortexCommandResult LongEnumDry = Router.Execute(TEXT("data.create_user_enum"), MakeLongEnumParams(true));
	TestFalse(TEXT("overlong enum token refused in dry_run"), LongEnumDry.bSuccess);
	TestEqual(TEXT("overlong enum token dry_run code"), LongEnumDry.ErrorCode, CortexErrorCodes::InvalidField);
	const FCortexCommandResult LongEnum = Router.Execute(TEXT("data.create_user_enum"), MakeLongEnumParams(false));
	TestFalse(TEXT("overlong enum token refused"), LongEnum.bSuccess);
	TestEqual(TEXT("overlong enum token code"), LongEnum.ErrorCode, CortexErrorCodes::InvalidField);
	TestFalse(TEXT("overlong enum asset not created"),
		FPackageName::DoesPackageExist(Fixture.PackagePath(TEXT("UDE_LongToken"))));

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_LongUpdate"));
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), EnumPath);
	CreateParams->SetArrayField(TEXT("values"), { MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))) });
	TestTrue(TEXT("enum created for long add"), Router.Execute(TEXT("data.create_user_enum"), CreateParams).bSuccess);
	TSharedPtr<FJsonObject> AddLongParams = MakeShared<FJsonObject>();
	AddLongParams->SetStringField(TEXT("asset_path"), EnumPath);
	AddLongParams->SetArrayField(TEXT("add"), { MakeShared<FJsonValueObject>(MakeValue444(LongToken)) });
	const FCortexCommandResult AddedLong = Router.Execute(TEXT("data.update_user_enum"), AddLongParams);
	TestFalse(TEXT("overlong enum token add refused"), AddedLong.bSuccess);
	TestEqual(TEXT("overlong enum token add code"), AddedLong.ErrorCode, CortexErrorCodes::InvalidField);
	TestEqual(TEXT("enum unchanged after overlong add refusal"), GetEnumValues444(Router, EnumPath).Num(), 1);

	// A token that fits by itself can still make the engine-generated sentinel (`_MAX`
	// replaces a trailing `_X`, or falls back to EnumName::EnumName_MAX) exceed the FName limit.
	const FString SentinelEnumName = TEXT("UDE_SentinelLen");
	const int32 MaxFullTokenLength = NAME_SIZE - 1 - SentinelEnumName.Len() - 2;
	const FString SentinelGrowingToken = FString::ChrN(MaxFullTokenLength - 2, TEXT('S')) + TEXT("_A");
	auto MakeSentinelLengthParams = [&](const bool bDryRun) -> TSharedPtr<FJsonObject>
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Fixture.ObjectPath(SentinelEnumName));
		Params->SetArrayField(TEXT("values"), { MakeShared<FJsonValueObject>(MakeValue444(SentinelGrowingToken)) });
		Params->SetBoolField(TEXT("dry_run"), bDryRun);
		return Params;
	};
	const FCortexCommandResult SentinelDry = Router.Execute(TEXT("data.create_user_enum"), MakeSentinelLengthParams(true));
	TestFalse(TEXT("overlong generated sentinel refused in dry_run"), SentinelDry.bSuccess);
	TestEqual(TEXT("overlong generated sentinel dry_run code"), SentinelDry.ErrorCode, CortexErrorCodes::InvalidField);
	const FCortexCommandResult SentinelLive = Router.Execute(TEXT("data.create_user_enum"), MakeSentinelLengthParams(false));
	TestFalse(TEXT("overlong generated sentinel refused"), SentinelLive.bSuccess);
	TestEqual(TEXT("overlong generated sentinel code"), SentinelLive.ErrorCode, CortexErrorCodes::InvalidField);
	TestFalse(TEXT("overlong sentinel enum asset not created"),
		FPackageName::DoesPackageExist(Fixture.PackagePath(SentinelEnumName)));

	// The initial engine-created sentinel (`AssetName::AssetName_MAX`) must be length-checked
	// before FEnumEditorUtils::CreateUserDefinedEnum constructs its FName.
	const FString LongEnumAssetName = FString::ChrN(509, TEXT('E'));
	auto MakeLongAssetNameParams = [&](const bool bDryRun) -> TSharedPtr<FJsonObject>
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Fixture.ObjectPath(LongEnumAssetName));
		Params->SetArrayField(TEXT("values"), { MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))) });
		Params->SetBoolField(TEXT("dry_run"), bDryRun);
		return Params;
	};
	const FCortexCommandResult LongAssetDry = Router.Execute(TEXT("data.create_user_enum"), MakeLongAssetNameParams(true));
	TestFalse(TEXT("overlong enum asset name refused in dry_run"), LongAssetDry.bSuccess);
	TestEqual(TEXT("overlong enum asset name dry_run code"), LongAssetDry.ErrorCode, CortexErrorCodes::InvalidField);
	const FCortexCommandResult LongAssetLive = Router.Execute(TEXT("data.create_user_enum"), MakeLongAssetNameParams(false));
	TestFalse(TEXT("overlong enum asset name refused"), LongAssetLive.bSuccess);
	TestEqual(TEXT("overlong enum asset name code"), LongAssetLive.ErrorCode, CortexErrorCodes::InvalidField);
	TestFalse(TEXT("overlong enum asset was not created"),
		FPackageName::DoesPackageExist(Fixture.PackagePath(LongEnumAssetName)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumStructDefaultUsageTest,
	"Cortex.Data.UserTypes.EnumStructDefaultUsage",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumStructDefaultUsageTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	if (GEditor == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_StructDefault"));
	TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
	EnumParams->SetStringField(TEXT("asset_path"), EnumPath);
	EnumParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), EnumParams).bSuccess);

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_DefaultHolder"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, { MakeField444(TEXT("State"), EnumPath) })).bSuccess);
	const FString StateProp = FieldPropertyName444(GetStructFields444(Router, StructPath), TEXT("State"));
	UUserDefinedStruct* StructAsset = Cast<UUserDefinedStruct>(LoadAsset444(StructPath));
	if (!TestNotNull(TEXT("struct loads"), StructAsset) || StateProp.IsEmpty())
	{
		return false;
	}
	TestTrue(TEXT("struct default set to Active"), SetUdsDefaultEnum444(StructAsset, StateProp, 1));
	TestEqual(TEXT("struct default reads Active"), ReadUdsDefaultEnum444(StructAsset, StateProp), static_cast<int64>(1));

	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), EnumPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_enum"), RemoveParams);
	TestFalse(TEXT("struct default usage blocks unforced removal"), Refused.bSuccess);
	TestEqual(TEXT("struct default refusal code"), Refused.ErrorCode, CortexErrorCodes::HasReferences);
	const TArray<TSharedPtr<FJsonObject>> Referencers = Objects444(Refused.ErrorDetails, TEXT("referencers"));
	TestTrue(TEXT("struct listed as referencer"), ContainsPath444(Referencers, StructPath));
	if (const TSharedPtr<FJsonObject> Ref = FindNamed444(
		Objects444(Refused.ErrorDetails, TEXT("referencers")), TEXT("asset_path"), StructPath))
	{
		TestEqual(TEXT("struct default usage category"), Ref->GetStringField(TEXT("category")), TEXT("struct_default"));
	}
	TestEqual(TEXT("struct default unchanged after refusal"), ReadUdsDefaultEnum444(StructAsset, StateProp), static_cast<int64>(1));

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 struct default baseline")));
	TSharedPtr<FJsonObject> ForceParams = MakeShared<FJsonObject>();
	ForceParams->SetStringField(TEXT("asset_path"), EnumPath);
	ForceParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	ForceParams->SetBoolField(TEXT("force"), true);
	const FCortexCommandResult SentinelRefused = Router.Execute(TEXT("data.update_user_enum"), ForceParams);
	TestFalse(TEXT("forced removal refusing unpersistable UDS _MAX default"), SentinelRefused.bSuccess);
	TestEqual(TEXT("UDS sentinel remap refusal code"), SentinelRefused.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("enum unchanged after sentinel refusal"), GetEnumValues444(Router, EnumPath).Num(), 3);
	TestEqual(TEXT("struct default unchanged after sentinel refusal"), ReadUdsDefaultEnum444(StructAsset, StateProp), static_cast<int64>(1));

	// A surviving renumbered value has a persistable token: Done (2) -> Done (1).
	TestTrue(TEXT("struct default changed to Done"), SetUdsDefaultEnum444(StructAsset, StateProp, 2));
	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 struct default baseline")));
	const FCortexCommandResult Removed = Router.Execute(TEXT("data.update_user_enum"), ForceParams);
	TestTrue(TEXT("forced removal succeeds"), Removed.bSuccess);
	auto ReloadStruct = [&]() -> UUserDefinedStruct*
	{
		StructAsset = Cast<UUserDefinedStruct>(LoadAsset444(StructPath));
		TestNotNull(TEXT("struct reloads"), StructAsset);
		return StructAsset;
	};
	ReloadStruct();
	TestEqual(TEXT("struct default Done renumbered to 1"), ReadUdsDefaultEnum444(StructAsset, StateProp), static_cast<int64>(1));

	TestTrue(TEXT("undo returns true"), GEditor->UndoTransaction());
	ReloadStruct();
	TestEqual(TEXT("undo restores struct default Done (2)"), ReadUdsDefaultEnum444(StructAsset, StateProp), static_cast<int64>(2));
	TestTrue(TEXT("redo returns true"), GEditor->RedoTransaction());
	ReloadStruct();
	TestEqual(TEXT("redo renumbers struct default Done to 1"), ReadUdsDefaultEnum444(StructAsset, StateProp), static_cast<int64>(1));

	Fixture.SaveAsset444(StructAsset);
	TestTrue(TEXT("struct package unloads"), FFixture444::UnloadPackages444({ StructPath }));
	StructAsset = Cast<UUserDefinedStruct>(LoadAsset444(StructPath));
	if (TestNotNull(TEXT("struct reloads from disk"), StructAsset))
	{
		TestEqual(TEXT("renumbered default survives save/reload"), ReadUdsDefaultEnum444(StructAsset, StateProp), static_cast<int64>(1));
	}

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 struct default cleanup")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumInheritedDataAssetUsageTest,
	"Cortex.Data.UserTypes.EnumInheritedDataAssetUsage",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumInheritedDataAssetUsageTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	if (GEditor == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_Inherited"));
	TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
	EnumParams->SetStringField(TEXT("asset_path"), EnumPath);
	EnumParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), EnumParams).bSuccess);
	UUserDefinedEnum* EnumAsset = Cast<UUserDefinedEnum>(LoadAsset444(EnumPath));
	if (!TestNotNull(TEXT("enum loads"), EnumAsset))
	{
		return false;
	}

	UBlueprint* ParentClass = Fixture.MakeDataAssetBlueprintClassWithEnumVariable(
		TEXT("BP_EnumParentDA"), EnumAsset, TEXT("State"), TEXT("Idle"));
	if (!TestNotNull(TEXT("parent DataAsset Blueprint"), ParentClass)
		|| !TestNotNull(TEXT("parent generated class"), ParentClass->GeneratedClass.Get()))
	{
		return false;
	}
	UPackage* ChildPackage = CreatePackage(*Fixture.PackagePath(TEXT("BP_EnumChildDA")));
	UBlueprint* ChildClass = FKismetEditorUtilities::CreateBlueprint(
		ParentClass->GeneratedClass.Get(),
		ChildPackage,
		FName(TEXT("BP_EnumChildDA")),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass(),
		NAME_None);
	if (!TestNotNull(TEXT("child DataAsset Blueprint"), ChildClass)
		|| !TestNotNull(TEXT("child generated class"), ChildClass->GeneratedClass.Get()))
	{
		return false;
	}
	FKismetEditorUtilities::CompileBlueprint(ChildClass);
	Fixture.SaveBlueprint444(ChildClass);

	const FString DataAssetPath = Fixture.ObjectPath(TEXT("DA_EnumChild"));
	TSharedPtr<FJsonObject> CreateDataAssetParams = MakeShared<FJsonObject>();
	CreateDataAssetParams->SetStringField(TEXT("class_name"), ChildClass->GeneratedClass->GetName());
	CreateDataAssetParams->SetStringField(TEXT("asset_path"), DataAssetPath);
	const FCortexCommandResult Created = Router.Execute(TEXT("data.create_data_asset"), CreateDataAssetParams);
	TestTrue(TEXT("child DataAsset created"), Created.bSuccess);
	UDataAsset* Instance = Cast<UDataAsset>(LoadAsset444(DataAssetPath));
	if (!TestNotNull(TEXT("child DataAsset loads"), Instance))
	{
		return false;
	}
	TestTrue(TEXT("inherited State set to Active"), SetObjectByte444(Instance, FName(TEXT("State")), 1));
	Fixture.SaveAsset444(Instance);

	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), EnumPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_enum"), RemoveParams);
	TestFalse(TEXT("inherited DataAsset usage blocks removal"), Refused.bSuccess);
	TestEqual(TEXT("inherited DataAsset refusal code"), Refused.ErrorCode, CortexErrorCodes::HasReferences);
	TestTrue(TEXT("child DataAsset listed as referencer"),
		ContainsPath444(Objects444(Refused.ErrorDetails, TEXT("referencers")), DataAssetPath));

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 inherited enum baseline")));
	TSharedPtr<FJsonObject> ForceParams = MakeShared<FJsonObject>();
	ForceParams->SetStringField(TEXT("asset_path"), EnumPath);
	ForceParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	ForceParams->SetBoolField(TEXT("force"), true);
	const FCortexCommandResult Removed = Router.Execute(TEXT("data.update_user_enum"), ForceParams);
	TestTrue(TEXT("forced removal succeeds"), Removed.bSuccess);
	auto ReloadInstance = [&]() -> UDataAsset*
	{
		Instance = Cast<UDataAsset>(LoadAsset444(DataAssetPath));
		TestNotNull(TEXT("child DataAsset reloads"), Instance);
		return Instance;
	};
	ReloadInstance();
	TestEqual(TEXT("inherited State remapped to _MAX (2)"), ReadObjectByte444(Instance, FName(TEXT("State"))), static_cast<int64>(2));
	TestTrue(TEXT("undo returns true"), GEditor->UndoTransaction());
	ReloadInstance();
	TestEqual(TEXT("undo restores inherited State Active (1)"), ReadObjectByte444(Instance, FName(TEXT("State"))), static_cast<int64>(1));
	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 inherited enum cleanup")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumUnsavedDataTableTest,
	"Cortex.Data.UserTypes.EnumUnsavedDataTable",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumUnsavedDataTableTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	if (GEditor == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_UnsavedTable"));
	TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
	EnumParams->SetStringField(TEXT("asset_path"), EnumPath);
	EnumParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), EnumParams).bSuccess);

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_UnsavedTableRow"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, { MakeField444(TEXT("State"), EnumPath) })).bSuccess);
	const FString StateProp = FieldPropertyName444(GetStructFields444(Router, StructPath), TEXT("State"));
	UScriptStruct* RowStruct = Cast<UScriptStruct>(LoadAsset444(StructPath));
	if (!TestNotNull(TEXT("row struct loads"), RowStruct) || StateProp.IsEmpty())
	{
		return false;
	}

	UPackage* TablePackage = CreatePackage(*Fixture.PackagePath(TEXT("DT_UnsavedTable")));
	UDataTable* Table = NewObject<UDataTable>(
		TablePackage,
		FName(TEXT("DT_UnsavedTable")),
		RF_Public | RF_Standalone | RF_Transactional);
	if (!TestNotNull(TEXT("unsaved table created"), Table))
	{
		return false;
	}
	Table->RowStruct = RowStruct;
	FProperty* StateProperty = FindFProperty<FProperty>(RowStruct, FName(*StateProp));
	if (!TestNotNull(TEXT("state property found"), StateProperty))
	{
		return false;
	}
	TArray<uint8> RowBuffer;
	RowBuffer.SetNumZeroed(RowStruct->GetStructureSize());
	RowStruct->InitializeStruct(RowBuffer.GetData());
	TestTrue(TEXT("row state set Active"), SetEnumRaw444(StateProperty, StateProperty->ContainerPtrToValuePtr<void>(RowBuffer.GetData()), 1));
	Table->AddRow(FName(TEXT("R1")), RowBuffer.GetData(), RowStruct);
	RowStruct->DestroyStruct(RowBuffer.GetData());
	TablePackage->MarkPackageDirty();
	TestEqual(TEXT("unsaved table row starts Active"), [&]() -> int64
	{
		int64 Raw = -1;
		return ReadTableRowEnum444(Table, FName(TEXT("R1")), StateProp, Raw) ? Raw : -1;
	}(), static_cast<int64>(1));

	int32 NotifyCount = 0;
	const FDelegateHandle NotifyHandle = Table->OnDataTableChanged().AddLambda([&NotifyCount]() { ++NotifyCount; });

	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), EnumPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_enum"), RemoveParams);
	TestFalse(TEXT("unsaved table usage blocks unforced removal"), Refused.bSuccess);
	TestEqual(TEXT("unsaved table refusal code"), Refused.ErrorCode, CortexErrorCodes::HasReferences);
	TestTrue(TEXT("unsaved table listed as referencer"),
		ContainsPath444(Objects444(Refused.ErrorDetails, TEXT("referencers")), Table->GetPathName()));
	TestEqual(TEXT("no table notification on refusal"), NotifyCount, 0);

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 unsaved table baseline")));
	TSharedPtr<FJsonObject> ForceParams = MakeShared<FJsonObject>();
	ForceParams->SetStringField(TEXT("asset_path"), EnumPath);
	ForceParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	ForceParams->SetBoolField(TEXT("force"), true);
	const FCortexCommandResult Removed = Router.Execute(TEXT("data.update_user_enum"), ForceParams);
	TestTrue(TEXT("forced removal succeeds"), Removed.bSuccess);
	int64 Raw = -1;
	TestTrue(TEXT("row readable after removal"), ReadTableRowEnum444(Table, FName(TEXT("R1")), StateProp, Raw));
	TestEqual(TEXT("unsaved row remapped to _MAX (2)"), Raw, static_cast<int64>(2));
	TestTrue(TEXT("table change notification emitted after remap"), NotifyCount > 0);
	const int32 AfterRemovalNotifications = NotifyCount;

	TestTrue(TEXT("undo returns true"), GEditor->UndoTransaction());
	Raw = -1;
	TestTrue(TEXT("row readable after undo"), ReadTableRowEnum444(Table, FName(TEXT("R1")), StateProp, Raw));
	TestEqual(TEXT("undo restores unsaved row Active (1)"), Raw, static_cast<int64>(1));
	TestTrue(TEXT("table change notification emitted after undo"), NotifyCount > AfterRemovalNotifications);

	Table->OnDataTableChanged().Remove(NotifyHandle);
	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 unsaved table cleanup")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesStructFailedUpdateKeepsFieldsTest,
	"Cortex.Data.UserTypes.StructFailedUpdateKeepsFields",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesStructFailedUpdateKeepsFieldsTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_BrokenMember"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, {
			MakeField444(TEXT("Good"), TEXT("int")),
			MakeField444(TEXT("Bad"), TEXT("int")),
		})).bSuccess);
	UUserDefinedStruct* StructAsset = Cast<UUserDefinedStruct>(LoadAsset444(StructPath));
	if (!TestNotNull(TEXT("struct loads"), StructAsset))
	{
		return false;
	}
	StructAsset->Status = UDSS_Error;
	StructAsset->ErrorMessage = TEXT("fixture broken member");

	TSharedPtr<FJsonObject> UpdateParams = MakeShared<FJsonObject>();
	UpdateParams->SetStringField(TEXT("asset_path"), StructPath);
	UpdateParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Good") }));
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_struct"), UpdateParams);
	TestFalse(TEXT("update of broken struct refused"), Refused.bSuccess);
	TestEqual(TEXT("broken struct update code"), Refused.ErrorCode, CortexErrorCodes::CompileFailed);
	const TArray<TSharedPtr<FJsonObject>> Fields = GetStructFields444(Router, StructPath);
	TestEqual(TEXT("fields kept after failed update"), Fields.Num(), 2);
	TestTrue(TEXT("Good field still present"), FindNamed444(Fields, TEXT("name"), TEXT("Good")).IsValid());
	TestTrue(TEXT("Bad field still present"), FindNamed444(Fields, TEXT("name"), TEXT("Bad")).IsValid());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumLargeReferencerReportTest,
	"Cortex.Data.UserTypes.EnumLargeReferencerReport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumLargeReferencerReportTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_LargeReport"));
	TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
	EnumParams->SetStringField(TEXT("asset_path"), EnumPath);
	EnumParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), EnumParams).bSuccess);

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_LargeReportRow"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, { MakeField444(TEXT("State"), EnumPath) })).bSuccess);
	const FString StateProp = FieldPropertyName444(GetStructFields444(Router, StructPath), TEXT("State"));
	const FString TablePath = Fixture.ObjectPath(TEXT("DT_LargeReport"));
	TSharedPtr<FJsonObject> TableParams = MakeShared<FJsonObject>();
	TableParams->SetStringField(TEXT("table_path"), TablePath);
	TableParams->SetStringField(TEXT("row_struct"), StructPath);
	TestTrue(TEXT("table created"), Router.Execute(TEXT("data.create_datatable"), TableParams).bSuccess);
	UDataTable* Table = Cast<UDataTable>(LoadAsset444(TablePath));
	UScriptStruct* RowStruct = Table != nullptr ? const_cast<UScriptStruct*>(Table->GetRowStruct()) : nullptr;
	if (!TestNotNull(TEXT("table loads"), Table) || !TestNotNull(TEXT("row struct loads"), RowStruct) || StateProp.IsEmpty())
	{
		return false;
	}
	FProperty* StateProperty = FindFProperty<FProperty>(RowStruct, FName(*StateProp));
	if (!TestNotNull(TEXT("state property found"), StateProperty))
	{
		return false;
	}
	const int32 RowCount = 120;
	TArray<uint8> RowBuffer;
	RowBuffer.SetNumZeroed(RowStruct->GetStructureSize());
	for (int32 Index = 0; Index < RowCount; ++Index)
	{
		RowStruct->InitializeStruct(RowBuffer.GetData());
		if (!SetEnumRaw444(StateProperty, StateProperty->ContainerPtrToValuePtr<void>(RowBuffer.GetData()), 1))
		{
			RowStruct->DestroyStruct(RowBuffer.GetData());
			return false;
		}
		Table->AddRow(FName(*FString::Printf(TEXT("R%03d"), Index)), RowBuffer.GetData(), RowStruct);
		RowStruct->DestroyStruct(RowBuffer.GetData());
	}
	TestEqual(TEXT("120 rows present"), Table->GetRowMap().Num(), RowCount);

	const FString OutPath = FPaths::ConvertRelativePathToFull(
		FPaths::ProjectSavedDir() / TEXT("TestReports") / FString::Printf(TEXT("Issue444_%s.json"), *Fixture.Suffix));
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(OutPath), true);

	const FString BadContentOutPath = FPaths::ConvertRelativePathToFull(
		FPaths::ProjectContentDir() / TEXT("Temp") / FString::Printf(TEXT("Issue444_BadOut_%s.json"), *Fixture.Suffix));
	TSharedPtr<FJsonObject> BadOutParams = MakeShared<FJsonObject>();
	BadOutParams->SetStringField(TEXT("asset_path"), EnumPath);
	BadOutParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	BadOutParams->SetBoolField(TEXT("force"), true);
	BadOutParams->SetStringField(TEXT("out_path"), BadContentOutPath);
	const FCortexCommandResult BadOut = Router.Execute(TEXT("data.update_user_enum"), BadOutParams);
	TestFalse(TEXT("out_path under Content refused"), BadOut.bSuccess);
	TestEqual(TEXT("Content out_path refusal code"), BadOut.ErrorCode, CortexErrorCodes::InvalidField);
	TestEqual(TEXT("enum unchanged after refused Content out_path"), GetEnumValues444(Router, EnumPath).Num(), 3);
	TestFalse(TEXT("Content out_path not written"), FPaths::FileExists(BadContentOutPath));

	const FString BadExtensionOutPath = FPaths::ConvertRelativePathToFull(
		FPaths::ProjectSavedDir() / TEXT("TestReports") / FString::Printf(TEXT("Issue444_%s.ini"), *Fixture.Suffix));
	TSharedPtr<FJsonObject> BadExtParams = MakeShared<FJsonObject>();
	BadExtParams->SetStringField(TEXT("asset_path"), EnumPath);
	BadExtParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	BadExtParams->SetBoolField(TEXT("force"), true);
	BadExtParams->SetStringField(TEXT("out_path"), BadExtensionOutPath);
	const FCortexCommandResult BadExt = Router.Execute(TEXT("data.update_user_enum"), BadExtParams);
	TestFalse(TEXT("non-JSON out_path refused"), BadExt.bSuccess);
	TestEqual(TEXT("non-JSON out_path refusal code"), BadExt.ErrorCode, CortexErrorCodes::InvalidField);
	TestEqual(TEXT("enum unchanged after refused non-JSON out_path"), GetEnumValues444(Router, EnumPath).Num(), 3);
	TestFalse(TEXT("non-JSON out_path not written"), FPaths::FileExists(BadExtensionOutPath));

	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), EnumPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	RemoveParams->SetBoolField(TEXT("force"), true);
	RemoveParams->SetStringField(TEXT("out_path"), OutPath);
	const FCortexCommandResult Removed = Router.Execute(TEXT("data.update_user_enum"), RemoveParams);
	TestTrue(TEXT("forced removal succeeds"), Removed.bSuccess);
	if (Removed.bSuccess)
	{
		TestTrue(TEXT("report_path returned"), Removed.Data->GetStringField(TEXT("report_path")) == OutPath);
		TestTrue(TEXT("top-level truncation flag set"), Removed.Data->GetBoolField(TEXT("referencers_truncated")));
		const TArray<TSharedPtr<FJsonObject>> Operations = Objects444(Removed.Data, TEXT("operations"));
		const TSharedPtr<FJsonObject> RemoveOp = FindNamed444(Operations, TEXT("op"), TEXT("remove"));
		if (TestNotNull(TEXT("remove operation present"), RemoveOp.Get()))
		{
			double Count = 0.0;
			TestTrue(TEXT("referencer_count >= 120"), RemoveOp->TryGetNumberField(TEXT("referencer_count"), Count) && Count >= RowCount);
			const TArray<TSharedPtr<FJsonObject>> Referencers = Objects444(RemoveOp, TEXT("referencers"));
			TestTrue(TEXT("inline referencers bounded"), Referencers.Num() <= 100);
			TestTrue(TEXT("operation truncation flag set"), RemoveOp->GetBoolField(TEXT("referencers_truncated")));
		}
		FString ResponseText;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&ResponseText);
		TestTrue(TEXT("response serializes"), FJsonSerializer::Serialize(Removed.Data.ToSharedRef(), Writer));
		TestTrue(TEXT("bounded native response under 40k"), ResponseText.Len() < 40000);

		FString ReportText;
		TestTrue(TEXT("report file written"), FFileHelper::LoadFileToString(ReportText, *OutPath));
		TSharedPtr<FJsonObject> ReportJson;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(ReportText);
		TestTrue(TEXT("report JSON parses"), FJsonSerializer::Deserialize(Reader, ReportJson) && ReportJson.IsValid());
		if (ReportJson.IsValid())
		{
			const TArray<TSharedPtr<FJsonObject>> ReportOps = Objects444(ReportJson, TEXT("operations"));
			const TSharedPtr<FJsonObject> ReportRemove = FindNamed444(ReportOps, TEXT("op"), TEXT("remove"));
			if (TestNotNull(TEXT("report remove operation present"), ReportRemove.Get()))
			{
				TestEqual(TEXT("report contains full referencers"),
					Objects444(ReportRemove, TEXT("referencers")).Num(), RowCount);
			}
		}
	}
	IFileManager::Get().Delete(*OutPath, false, true, true);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumNestedDefaultPreservationTest,
	"Cortex.Data.UserTypes.EnumNestedDefaultPreservation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumNestedDefaultPreservationTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	if (GEditor == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_NestedDefaults"));
	TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
	EnumParams->SetStringField(TEXT("asset_path"), EnumPath);
	EnumParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), EnumParams).bSuccess);

	const FString InnerPath = Fixture.ObjectPath(TEXT("UDS_NestedInner"));
	TestTrue(TEXT("inner struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(InnerPath, {
			MakeField444(TEXT("State"), EnumPath),
			MakeField444(TEXT("Count"), TEXT("int")),
		})).bSuccess);
	const TArray<TSharedPtr<FJsonObject>> InnerFields = GetStructFields444(Router, InnerPath);
	const FString StateProp = FieldPropertyName444(InnerFields, TEXT("State"));
	const FString CountProp = FieldPropertyName444(InnerFields, TEXT("Count"));
	UUserDefinedStruct* InnerStruct = Cast<UUserDefinedStruct>(LoadAsset444(InnerPath));
	if (!TestNotNull(TEXT("inner struct loads"), InnerStruct) || StateProp.IsEmpty() || CountProp.IsEmpty())
	{
		return false;
	}
	TestTrue(TEXT("inner default State Done"), SetUdsDefaultEnum444(InnerStruct, StateProp, 2));
	TestTrue(TEXT("inner default Count 7"), SetUdsDefaultInt444(InnerStruct, CountProp, 7));
	Fixture.SaveAsset444(InnerStruct);

	const FString OuterPath = Fixture.ObjectPath(TEXT("UDS_NestedOuter"));
	const FString ArrayType = FString::Printf(TEXT("TArray<%s>"), *EnumPath);
	TestTrue(TEXT("outer struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(OuterPath, {
			MakeField444(TEXT("Inner"), InnerPath),
			MakeField444(TEXT("States"), ArrayType),
		})).bSuccess);
	const TArray<TSharedPtr<FJsonObject>> OuterFields = GetStructFields444(Router, OuterPath);
	const FString InnerFieldProp = FieldPropertyName444(OuterFields, TEXT("Inner"));
	const FString StatesFieldProp = FieldPropertyName444(OuterFields, TEXT("States"));
	UUserDefinedStruct* OuterStruct = Cast<UUserDefinedStruct>(LoadAsset444(OuterPath));
	if (!TestNotNull(TEXT("outer struct loads"), OuterStruct)
		|| InnerFieldProp.IsEmpty() || StatesFieldProp.IsEmpty())
	{
		return false;
	}

	uint8* OuterDefault = const_cast<uint8*>(OuterStruct->GetDefaultInstance());
	FStructProperty* InnerField = FindFProperty<FStructProperty>(OuterStruct, FName(*InnerFieldProp));
	FArrayProperty* StatesField = FindFProperty<FArrayProperty>(OuterStruct, FName(*StatesFieldProp));
	if (!TestNotNull(TEXT("outer Inner property"), InnerField)
		|| !TestNotNull(TEXT("outer States property"), StatesField)
		|| OuterDefault == nullptr)
	{
		return false;
	}
	uint8* InnerDefault = InnerField->ContainerPtrToValuePtr<uint8>(OuterDefault);
	FProperty* NestedState = FindFProperty<FProperty>(InnerField->Struct, FName(*StateProp));
	FIntProperty* NestedCount = FindFProperty<FIntProperty>(InnerField->Struct, FName(*CountProp));
	if (!TestNotNull(TEXT("nested State property"), NestedState)
		|| !TestNotNull(TEXT("nested Count property"), NestedCount))
	{
		return false;
	}
	TestTrue(TEXT("outer nested State set Done"), SetEnumRaw444(NestedState, NestedState->ContainerPtrToValuePtr<void>(InnerDefault), 2));
	NestedCount->SetPropertyValue_InContainer(InnerDefault, 7);
	FScriptArrayHelper StatesHelper(StatesField, StatesField->ContainerPtrToValuePtr<void>(OuterDefault));
	StatesHelper.AddUninitializedValue();
	TestTrue(TEXT("outer array element set Done"), SetEnumRaw444(StatesField->Inner, StatesHelper.GetRawPtr(0), 2));
	if (UUserDefinedStructEditorData* OuterEditorData = Cast<UUserDefinedStructEditorData>(OuterStruct->EditorData))
	{
		OuterEditorData->RefreshValuesFromDefaultInstance();
	}
	OuterStruct->MarkPackageDirty();

	auto ReadOuterDefaults = [&](int64& OutState, int64& OutCount, int32& OutArrayNum, int64& OutArrayValue) -> bool
	{
		OuterStruct = Cast<UUserDefinedStruct>(LoadAsset444(OuterPath));
		if (OuterStruct == nullptr || OuterStruct->Status != UDSS_UpToDate)
		{
			return false;
		}
		uint8* DefaultData = const_cast<uint8*>(OuterStruct->GetDefaultInstance());
		InnerField = FindFProperty<FStructProperty>(OuterStruct, FName(*InnerFieldProp));
		StatesField = FindFProperty<FArrayProperty>(OuterStruct, FName(*StatesFieldProp));
		if (DefaultData == nullptr || InnerField == nullptr || StatesField == nullptr)
		{
			return false;
		}
		uint8* NestedData = InnerField->ContainerPtrToValuePtr<uint8>(DefaultData);
		NestedState = FindFProperty<FProperty>(InnerField->Struct, FName(*StateProp));
		NestedCount = FindFProperty<FIntProperty>(InnerField->Struct, FName(*CountProp));
		if (NestedState == nullptr || NestedCount == nullptr)
		{
			return false;
		}
		if (!ReadEnumRaw444(NestedState, NestedState->ContainerPtrToValuePtr<void>(NestedData), OutState))
		{
			return false;
		}
		OutCount = static_cast<int64>(NestedCount->GetPropertyValue_InContainer(NestedData));
		FScriptArrayHelper Helper(StatesField, StatesField->ContainerPtrToValuePtr<void>(DefaultData));
		OutArrayNum = Helper.Num();
		OutArrayValue = -1;
		if (OutArrayNum > 0)
		{
			if (!ReadEnumRaw444(StatesField->Inner, Helper.GetRawPtr(0), OutArrayValue))
			{
				return false;
			}
		}
		return true;
	};

	auto AssertDefaultsPreserved = [&](const TCHAR* Label, int64 ExpectedState) -> void
	{
		int64 State = -1;
		int64 Count = -1;
		int32 ArrayNum = -1;
		int64 ArrayValue = -1;
		TestTrue(*FString::Printf(TEXT("%s outer defaults readable"), Label), ReadOuterDefaults(State, Count, ArrayNum, ArrayValue));
		TestEqual(*FString::Printf(TEXT("%s nested enum preserved"), Label), State, ExpectedState);
		TestEqual(*FString::Printf(TEXT("%s unrelated nested int preserved"), Label), Count, static_cast<int64>(7));
		TestEqual(*FString::Printf(TEXT("%s array default preserved"), Label), ArrayNum, 1);
		TestEqual(*FString::Printf(TEXT("%s array enum preserved"), Label), ArrayValue, static_cast<int64>(2));
	};

	AssertDefaultsPreserved(TEXT("baseline"), 2);
	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 nested default baseline")));
	TSharedPtr<FJsonObject> AppendParams = MakeShared<FJsonObject>();
	AppendParams->SetStringField(TEXT("asset_path"), EnumPath);
	AppendParams->SetArrayField(TEXT("add"), { MakeShared<FJsonValueObject>(MakeValue444(TEXT("Other"))) });
	const FCortexCommandResult Appended = Router.Execute(TEXT("data.update_user_enum"), AppendParams);
	TestTrue(TEXT("enum append succeeds"), Appended.bSuccess);
	if (!Appended.bSuccess)
	{
		AddError(Appended.ErrorMessage);
	}
	AssertDefaultsPreserved(TEXT("after append"), 2);
	TestEqual(TEXT("enum value count after append"), GetEnumValues444(Router, EnumPath).Num(), 4);

	TestTrue(TEXT("undo returns true"), GEditor->UndoTransaction());
	AssertDefaultsPreserved(TEXT("after undo append"), 2);
	TestEqual(TEXT("enum value count after undo append"), GetEnumValues444(Router, EnumPath).Num(), 3);

	TestTrue(TEXT("redo returns true"), GEditor->RedoTransaction());
	AssertDefaultsPreserved(TEXT("after redo append"), 2);
	TestEqual(TEXT("enum value count after redo append"), GetEnumValues444(Router, EnumPath).Num(), 4);

	GEditor->ResetTransaction(FText::FromString(TEXT("Cortex issue 444 nested default cleanup")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesStructRollbackPreservesMaxEnumTest,
	"Cortex.Data.UserTypes.StructRollbackPreservesMaxEnum",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesStructRollbackPreservesMaxEnumTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	if (GEditor == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_MaxRollback"));
	TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
	EnumParams->SetStringField(TEXT("asset_path"), EnumPath);
	EnumParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), EnumParams).bSuccess);
	UEnum* EnumAsset = Cast<UEnum>(LoadAsset444(EnumPath));

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_MaxRollback"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, {
			MakeField444(TEXT("Good"), TEXT("int")),
			MakeField444(TEXT("State"), EnumPath),
		})).bSuccess);
	const TArray<TSharedPtr<FJsonObject>> Fields = GetStructFields444(Router, StructPath);
	const FString GoodProp = FieldPropertyName444(Fields, TEXT("Good"));
	const FString StateProp = FieldPropertyName444(Fields, TEXT("State"));
	UUserDefinedStruct* StructAsset = Cast<UUserDefinedStruct>(LoadAsset444(StructPath));
	if (!TestNotNull(TEXT("struct loads"), StructAsset) || GoodProp.IsEmpty() || StateProp.IsEmpty())
	{
		return false;
	}

	const FString TablePath = Fixture.ObjectPath(TEXT("DT_MaxRollback"));
	TSharedPtr<FJsonObject> TableParams = MakeShared<FJsonObject>();
	TableParams->SetStringField(TEXT("table_path"), TablePath);
	TableParams->SetStringField(TEXT("row_struct"), StructPath);
	TestTrue(TEXT("table created"), Router.Execute(TEXT("data.create_datatable"), TableParams).bSuccess);
	TSharedPtr<FJsonObject> RowData = MakeShared<FJsonObject>();
	RowData->SetNumberField(GoodProp, 9);
	RowData->SetStringField(StateProp, TEXT("Active"));
	TSharedPtr<FJsonObject> AddRowParams = MakeShared<FJsonObject>();
	AddRowParams->SetStringField(TEXT("table_path"), TablePath);
	AddRowParams->SetStringField(TEXT("row_name"), TEXT("R1"));
	AddRowParams->SetObjectField(TEXT("row_data"), RowData);
	const FCortexCommandResult RowAdded = Router.Execute(TEXT("data.add_datatable_row"), AddRowParams);
	TestTrue(TEXT("row R1 added"), RowAdded.bSuccess);
	if (!RowAdded.bSuccess)
	{
		AddError(RowAdded.ErrorMessage);
		return false;
	}

	UBlueprint* DataAssetClassBlueprint = Fixture.MakeDataAssetBlueprintClass(TEXT("BP_DA_MaxRollback"), StructAsset);
	if (!TestNotNull(TEXT("DataAsset class Blueprint"), DataAssetClassBlueprint)
		|| !TestNotNull(TEXT("DataAsset class generated class"), DataAssetClassBlueprint->GeneratedClass.Get()))
	{
		return false;
	}
	const FString DataAssetPath = Fixture.ObjectPath(TEXT("DA_MaxRollback"));
	TSharedPtr<FJsonObject> Payload = MakeShared<FJsonObject>();
	Payload->SetNumberField(GoodProp, 8);
	Payload->SetStringField(StateProp, TEXT("Active"));
	TSharedPtr<FJsonObject> DataAssetProperties = MakeShared<FJsonObject>();
	DataAssetProperties->SetObjectField(TEXT("Payload"), Payload);
	TSharedPtr<FJsonObject> CreateDataAssetParams = MakeShared<FJsonObject>();
	CreateDataAssetParams->SetStringField(TEXT("class_name"), DataAssetClassBlueprint->GeneratedClass->GetName());
	CreateDataAssetParams->SetStringField(TEXT("asset_path"), DataAssetPath);
	CreateDataAssetParams->SetObjectField(TEXT("properties"), DataAssetProperties);
	const FCortexCommandResult DataAssetCreate = Router.Execute(TEXT("data.create_data_asset"), CreateDataAssetParams);
	TestTrue(TEXT("DataAsset created with struct property"), DataAssetCreate.bSuccess);
	if (!DataAssetCreate.bSuccess)
	{
		AddError(DataAssetCreate.ErrorMessage);
		return false;
	}

	TSharedPtr<FJsonObject> ForceParams = MakeShared<FJsonObject>();
	ForceParams->SetStringField(TEXT("asset_path"), EnumPath);
	ForceParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	ForceParams->SetBoolField(TEXT("force"), true);
	TestTrue(TEXT("forced enum removal succeeds"), Router.Execute(TEXT("data.update_user_enum"), ForceParams).bSuccess);
	int64 TableState = -1;
	TestTrue(TEXT("table enum value readable after forced removal"),
		ReadTableRowEnum444(Cast<UDataTable>(LoadAsset444(TablePath)), FName(TEXT("R1")), StateProp, TableState));
	TestEqual(TEXT("table row remapped to _MAX"), TableState, static_cast<int64>(1));
	const int32 MaxValue = EnumAsset != nullptr ? EnumAsset->GetMaxEnumValue() : -1;
	TestEqual(TEXT("enum max value is the generated sentinel"), MaxValue, 1);

	auto ReadDataAssetState = [&]() -> int64
	{
		UDataAsset* DataAssetInstance = Cast<UDataAsset>(LoadAsset444(DataAssetPath));
		if (DataAssetInstance == nullptr)
		{
			return -1;
		}
		const FStructProperty* PayloadProp = FindFProperty<FStructProperty>(DataAssetInstance->GetClass(), FName(TEXT("Payload")));
		if (PayloadProp == nullptr)
		{
			return -1;
		}
		const FProperty* StateChild = FindFProperty<FProperty>(PayloadProp->Struct, FName(*StateProp));
		if (StateChild == nullptr)
		{
			return -1;
		}
		const void* PayloadPtr = PayloadProp->ContainerPtrToValuePtr<void>(DataAssetInstance);
		const void* StatePtr = StateChild->ContainerPtrToValuePtr<void>(PayloadPtr);
		int64 Raw = -1;
		return ReadEnumRaw444(StateChild, StatePtr, Raw) ? Raw : -1;
	};
	TestEqual(TEXT("DataAsset payload remapped to _MAX"), ReadDataAssetState(), static_cast<int64>(1));

	TSharedPtr<FJsonObject> UpdateParams = MakeShared<FJsonObject>();
	UpdateParams->SetStringField(TEXT("asset_path"), StructPath);
	UpdateParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Good") }));
	FCortexDataUserTypeOps::SetFailUpdateStructAfterMutationForTest(true);
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_struct"), UpdateParams);
	FCortexDataUserTypeOps::SetFailUpdateStructAfterMutationForTest(false);
	TestFalse(TEXT("late struct failure refused"), Refused.bSuccess);
	TestEqual(TEXT("late failure code"), Refused.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestFalse(TEXT("rollback restored dependent values completely"),
		Refused.ErrorMessage.Contains(TEXT("rollback was incomplete")));

	TestEqual(TEXT("fields restored"), GetStructFields444(Router, StructPath).Num(), 2);
	UDataTable* Table = Cast<UDataTable>(LoadAsset444(TablePath));
	TestTrue(TEXT("table enum value readable after rollback"),
		ReadTableRowEnum444(Table, FName(TEXT("R1")), StateProp, TableState));
	TestEqual(TEXT("table _MAX enum cell preserved after rollback"), TableState, static_cast<int64>(1));
	if (Table != nullptr && Table->GetRowStruct() != nullptr)
	{
		const uint8* Row = Table->GetRowMap().FindRef(FName(TEXT("R1")));
		const FIntProperty* GoodInt = FindFProperty<FIntProperty>(Table->GetRowStruct(), FName(*GoodProp));
		if (TestNotNull(TEXT("row R1 present"), Row) && TestNotNull(TEXT("Good int property"), GoodInt))
		{
			TestEqual(TEXT("table Good preserved after rollback"), GoodInt->GetPropertyValue_InContainer(Row), 9);
		}
	}
	TestEqual(TEXT("DataAsset _MAX enum cell preserved after rollback"), ReadDataAssetState(), static_cast<int64>(1));
	if (UDataAsset* DataAssetInstance = Cast<UDataAsset>(LoadAsset444(DataAssetPath)))
	{
		const FStructProperty* PayloadProp = FindFProperty<FStructProperty>(DataAssetInstance->GetClass(), FName(TEXT("Payload")));
		const FIntProperty* GoodInt = PayloadProp != nullptr
			? FindFProperty<FIntProperty>(PayloadProp->Struct, FName(*GoodProp))
			: nullptr;
		if (TestNotNull(TEXT("DataAsset Payload property"), PayloadProp)
			&& TestNotNull(TEXT("DataAsset Good property"), GoodInt))
		{
			const void* PayloadPtr = PayloadProp->ContainerPtrToValuePtr<void>(DataAssetInstance);
			TestEqual(TEXT("DataAsset Good preserved after rollback"),
				GoodInt->GetPropertyValue_InContainer(PayloadPtr), 8);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesStructLateFailureRollbackTest,
	"Cortex.Data.UserTypes.StructLateFailureRollback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesStructLateFailureRollbackTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	if (GEditor == nullptr || !GEditor->CanTransact())
	{
		AddInfo(TEXT("Editor undo system not available - skipping"));
		return true;
	}

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_LateRollback"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, {
			MakeField444(TEXT("Good"), TEXT("int")),
			MakeField444(TEXT("Bad"), TEXT("int")),
			MakeField444(TEXT("TransientInner"), TEXT("CortexIssue444TransientInner")),
		})).bSuccess);
	const TArray<TSharedPtr<FJsonObject>> Fields = GetStructFields444(Router, StructPath);
	const FString GoodProp = FieldPropertyName444(Fields, TEXT("Good"));
	const FString BadProp = FieldPropertyName444(Fields, TEXT("Bad"));
	const FString TransientInnerProp = FieldPropertyName444(Fields, TEXT("TransientInner"));
	UUserDefinedStruct* StructAsset = Cast<UUserDefinedStruct>(LoadAsset444(StructPath));
	if (!TestNotNull(TEXT("struct loads"), StructAsset) || GoodProp.IsEmpty() || BadProp.IsEmpty() || TransientInnerProp.IsEmpty())
	{
		return false;
	}

	const FString TablePath = Fixture.ObjectPath(TEXT("DT_LateRollback"));
	TSharedPtr<FJsonObject> TableParams = MakeShared<FJsonObject>();
	TableParams->SetStringField(TEXT("table_path"), TablePath);
	TableParams->SetStringField(TEXT("row_struct"), StructPath);
	TestTrue(TEXT("table created"), Router.Execute(TEXT("data.create_datatable"), TableParams).bSuccess);
	TSharedPtr<FJsonObject> RowData = MakeShared<FJsonObject>();
	RowData->SetNumberField(GoodProp, 5);
	RowData->SetNumberField(BadProp, 3);
	TSharedPtr<FJsonObject> InitialInner = MakeShared<FJsonObject>();
	InitialInner->SetNumberField(TEXT("Keep"), 7);
	RowData->SetObjectField(TransientInnerProp, InitialInner);
	TSharedPtr<FJsonObject> AddRowParams = MakeShared<FJsonObject>();
	AddRowParams->SetStringField(TEXT("table_path"), TablePath);
	AddRowParams->SetStringField(TEXT("row_name"), TEXT("R1"));
	AddRowParams->SetObjectField(TEXT("row_data"), RowData);
	const FCortexCommandResult RowAdded = Router.Execute(TEXT("data.add_datatable_row"), AddRowParams);
	TestTrue(TEXT("row R1 added"), RowAdded.bSuccess);
	if (!RowAdded.bSuccess)
	{
		AddError(RowAdded.ErrorMessage);
		return false;
	}

	UBlueprint* DataAssetClassBlueprint = Fixture.MakeDataAssetBlueprintClass(TEXT("BP_DA_LateRollback"), StructAsset);
	if (!TestNotNull(TEXT("DataAsset class Blueprint"), DataAssetClassBlueprint)
		|| !TestNotNull(TEXT("DataAsset class generated class"), DataAssetClassBlueprint->GeneratedClass.Get()))
	{
		return false;
	}
	const FString DataAssetPath = Fixture.ObjectPath(TEXT("DA_LateRollback"));
	TSharedPtr<FJsonObject> Payload = MakeShared<FJsonObject>();
	Payload->SetNumberField(GoodProp, 8);
	Payload->SetNumberField(BadProp, 2);
	TSharedPtr<FJsonObject> InitialDataAssetInner = MakeShared<FJsonObject>();
	InitialDataAssetInner->SetNumberField(TEXT("Keep"), 7);
	Payload->SetObjectField(TransientInnerProp, InitialDataAssetInner);
	TSharedPtr<FJsonObject> DataAssetProperties = MakeShared<FJsonObject>();
	DataAssetProperties->SetObjectField(TEXT("Payload"), Payload);
	TSharedPtr<FJsonObject> CreateDataAssetParams = MakeShared<FJsonObject>();
	CreateDataAssetParams->SetStringField(TEXT("class_name"), DataAssetClassBlueprint->GeneratedClass->GetName());
	CreateDataAssetParams->SetStringField(TEXT("asset_path"), DataAssetPath);
	CreateDataAssetParams->SetObjectField(TEXT("properties"), DataAssetProperties);
	const FCortexCommandResult DataAssetCreate = Router.Execute(TEXT("data.create_data_asset"), CreateDataAssetParams);
	TestTrue(TEXT("DataAsset created with struct property"), DataAssetCreate.bSuccess);
	if (!DataAssetCreate.bSuccess)
	{
		AddError(DataAssetCreate.ErrorMessage);
		return false;
	}

	auto SetTransientFields = [&](const UStruct* RootStruct, void* RootPtr) -> bool
	{
		const FProperty* InnerProperty = FindFProperty<FProperty>(RootStruct, FName(*TransientInnerProp));
		const FStructProperty* InnerStructProperty = CastField<FStructProperty>(InnerProperty);
		if (InnerStructProperty == nullptr)
		{
			return false;
		}
		void* InnerPtr = InnerProperty->ContainerPtrToValuePtr<void>(RootPtr);
		FIntProperty* KeepProp = FindFProperty<FIntProperty>(InnerStructProperty->Struct, FName(TEXT("Keep")));
		FIntProperty* DuplicateProp = FindFProperty<FIntProperty>(InnerStructProperty->Struct, FName(TEXT("TransientValueA")));
		FIntProperty* TextProp = FindFProperty<FIntProperty>(InnerStructProperty->Struct, FName(TEXT("TransientValueB")));
		if (KeepProp == nullptr || DuplicateProp == nullptr || TextProp == nullptr)
		{
			return false;
		}
		KeepProp->SetPropertyValue_InContainer(InnerPtr, 7);
		DuplicateProp->SetPropertyValue_InContainer(InnerPtr, 11);
		TextProp->SetPropertyValue_InContainer(InnerPtr, 13);
		return true;
	};
	auto ReadTransientFields = [&](const UStruct* RootStruct, const void* RootPtr, int32& OutKeep, int32& OutDuplicate, int32& OutText) -> bool
	{
		const FProperty* InnerProperty = FindFProperty<FProperty>(RootStruct, FName(*TransientInnerProp));
		const FStructProperty* InnerStructProperty = CastField<FStructProperty>(InnerProperty);
		if (InnerStructProperty == nullptr)
		{
			return false;
		}
		const void* InnerPtr = InnerProperty->ContainerPtrToValuePtr<void>(RootPtr);
		const FIntProperty* KeepProp = FindFProperty<FIntProperty>(InnerStructProperty->Struct, FName(TEXT("Keep")));
		const FIntProperty* DuplicateProp = FindFProperty<FIntProperty>(InnerStructProperty->Struct, FName(TEXT("TransientValueA")));
		const FIntProperty* TextProp = FindFProperty<FIntProperty>(InnerStructProperty->Struct, FName(TEXT("TransientValueB")));
		if (KeepProp == nullptr || DuplicateProp == nullptr || TextProp == nullptr)
		{
			return false;
		}
		OutKeep = KeepProp->GetPropertyValue_InContainer(InnerPtr);
		OutDuplicate = DuplicateProp->GetPropertyValue_InContainer(InnerPtr);
		OutText = TextProp->GetPropertyValue_InContainer(InnerPtr);
		return true;
	};
	if (UDataTable* PreTable = Cast<UDataTable>(LoadAsset444(TablePath)))
	{
		uint8* PreRow = PreTable->GetRowMap().FindRef(FName(TEXT("R1")));
		TestTrue(TEXT("table nested transient fields set"),
			PreRow != nullptr && SetTransientFields(PreTable->GetRowStruct(), PreRow));
	}
	if (UDataAsset* PreDataAsset = Cast<UDataAsset>(LoadAsset444(DataAssetPath)))
	{
		const FStructProperty* PrePayloadProp = FindFProperty<FStructProperty>(PreDataAsset->GetClass(), FName(TEXT("Payload")));
		void* PrePayloadPtr = PrePayloadProp != nullptr ? PrePayloadProp->ContainerPtrToValuePtr<void>(PreDataAsset) : nullptr;
		TestTrue(TEXT("DataAsset nested transient fields set"),
			PrePayloadProp != nullptr && PrePayloadPtr != nullptr && SetTransientFields(PrePayloadProp->Struct, PrePayloadPtr));
	}

	TSharedPtr<FJsonObject> UpdateParams = MakeShared<FJsonObject>();
	UpdateParams->SetStringField(TEXT("asset_path"), StructPath);
	UpdateParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Good") }));
	FCortexDataUserTypeOps::SetFailUpdateStructAfterMutationForTest(true);
	const FCortexCommandResult Refused = Router.Execute(TEXT("data.update_user_struct"), UpdateParams);
	FCortexDataUserTypeOps::SetFailUpdateStructAfterMutationForTest(false);
	TestFalse(TEXT("late failure refused"), Refused.bSuccess);
	TestEqual(TEXT("late failure code"), Refused.ErrorCode, CortexErrorCodes::InvalidOperation);

	StructAsset = Cast<UUserDefinedStruct>(LoadAsset444(StructPath));
	TestNotNull(TEXT("struct reloads after rollback"), StructAsset);
	const TArray<TSharedPtr<FJsonObject>> FieldsAfter = GetStructFields444(Router, StructPath);
	TestEqual(TEXT("fields restored after late rollback"), FieldsAfter.Num(), 3);
	TestTrue(TEXT("Good field restored"), FindNamed444(FieldsAfter, TEXT("name"), TEXT("Good")).IsValid());
	TestTrue(TEXT("Bad field still present"), FindNamed444(FieldsAfter, TEXT("name"), TEXT("Bad")).IsValid());

	UDataTable* Table = Cast<UDataTable>(LoadAsset444(TablePath));
	if (TestNotNull(TEXT("table reloads after rollback"), Table) && Table->GetRowStruct() != nullptr)
	{
		const uint8* Row = Table->GetRowMap().FindRef(FName(TEXT("R1")));
		FIntProperty* GoodInt = FindFProperty<FIntProperty>(Table->GetRowStruct(), FName(*GoodProp));
		FIntProperty* BadInt = FindFProperty<FIntProperty>(Table->GetRowStruct(), FName(*BadProp));
		if (TestNotNull(TEXT("row R1 present"), Row) && TestNotNull(TEXT("Good int property"), GoodInt) && TestNotNull(TEXT("Bad int property"), BadInt))
		{
			TestEqual(TEXT("table Good preserved after rollback"), GoodInt->GetPropertyValue_InContainer(Row), 5);
			TestEqual(TEXT("table Bad preserved after rollback"), BadInt->GetPropertyValue_InContainer(Row), 3);
		}
		if (Row != nullptr)
		{
			int32 Keep = -1;
			int32 Duplicate = -1;
			int32 TextTransient = -1;
			TestTrue(TEXT("table nested transient fields readable after rollback"),
				ReadTransientFields(Table->GetRowStruct(), Row, Keep, Duplicate, TextTransient));
			TestEqual(TEXT("table nested Keep preserved"), Keep, 7);
			TestEqual(TEXT("table nested transient field A preserved"), Duplicate, 11);
			TestEqual(TEXT("table nested transient field B preserved"), TextTransient, 13);
		}
	}

	TSharedPtr<FJsonObject> GetAssetParams = MakeShared<FJsonObject>();
	GetAssetParams->SetStringField(TEXT("asset_path"), DataAssetPath);
	const FCortexCommandResult AssetResult = Router.Execute(TEXT("data.get_data_asset"), GetAssetParams);
	TestTrue(TEXT("DataAsset reloads after rollback"), AssetResult.bSuccess);
	const TSharedPtr<FJsonObject>* Properties = nullptr;
	const TSharedPtr<FJsonObject>* ReloadedPayload = nullptr;
	if (AssetResult.bSuccess
		&& AssetResult.Data->TryGetObjectField(TEXT("properties"), Properties) && Properties != nullptr
		&& (*Properties)->TryGetObjectField(TEXT("Payload"), ReloadedPayload) && ReloadedPayload != nullptr)
	{
		double Good = 0.0;
		double Bad = 0.0;
		TestTrue(TEXT("DataAsset Good preserved after rollback"),
			(*ReloadedPayload)->TryGetNumberField(GoodProp, Good) && FMath::IsNearlyEqual(Good, 8.0));
		TestTrue(TEXT("DataAsset Bad preserved after rollback"),
			(*ReloadedPayload)->TryGetNumberField(BadProp, Bad) && FMath::IsNearlyEqual(Bad, 2.0));
	}
	else
	{
		AddError(TEXT("DataAsset properties.Payload missing after rollback"));
	}
	if (UDataAsset* DataAssetInstance = Cast<UDataAsset>(LoadAsset444(DataAssetPath)))
	{
		const FStructProperty* PayloadProp = FindFProperty<FStructProperty>(DataAssetInstance->GetClass(), FName(TEXT("Payload")));
		const void* PayloadPtr = PayloadProp != nullptr ? PayloadProp->ContainerPtrToValuePtr<void>(DataAssetInstance) : nullptr;
		int32 Keep = -1;
		int32 Duplicate = -1;
		int32 TextTransient = -1;
		if (TestNotNull(TEXT("DataAsset Payload property after rollback"), PayloadProp) && PayloadPtr != nullptr)
		{
			TestTrue(TEXT("DataAsset nested transient fields readable after rollback"),
				ReadTransientFields(PayloadProp->Struct, PayloadPtr, Keep, Duplicate, TextTransient));
			TestEqual(TEXT("DataAsset nested Keep preserved"), Keep, 7);
			TestEqual(TEXT("DataAsset nested transient field A preserved"), Duplicate, 11);
			TestEqual(TEXT("DataAsset nested transient field B preserved"), TextTransient, 13);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataUserTypesEnumOversizedAutoReportTest,
	"Cortex.Data.UserTypes.EnumOversizedAutoReport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataUserTypesEnumOversizedAutoReportTest::RunTest(const FString& Parameters)
{
	using namespace CortexIssue444DataTest;

	FFixture444 Fixture;
	FCortexCommandRouter Router = FFixture444::MakeRouter();

	const FString EnumPath = Fixture.ObjectPath(TEXT("UDE_AutoReport"));
	TSharedPtr<FJsonObject> EnumParams = MakeShared<FJsonObject>();
	EnumParams->SetStringField(TEXT("asset_path"), EnumPath);
	EnumParams->SetArrayField(TEXT("values"), {
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Idle"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Active"))),
		MakeShared<FJsonValueObject>(MakeValue444(TEXT("Done"))),
	});
	TestTrue(TEXT("enum created"), Router.Execute(TEXT("data.create_user_enum"), EnumParams).bSuccess);

	const FString StructPath = Fixture.ObjectPath(TEXT("UDS_AutoReportRow"));
	TestTrue(TEXT("struct created"), Router.Execute(
		TEXT("data.create_user_struct"),
		CreateStructParams444(StructPath, { MakeField444(TEXT("State"), EnumPath) })).bSuccess);
	const FString StateProp = FieldPropertyName444(GetStructFields444(Router, StructPath), TEXT("State"));
	const FString TablePath = Fixture.ObjectPath(TEXT("DT_AutoReport"));
	TSharedPtr<FJsonObject> TableParams = MakeShared<FJsonObject>();
	TableParams->SetStringField(TEXT("table_path"), TablePath);
	TableParams->SetStringField(TEXT("row_struct"), StructPath);
	TestTrue(TEXT("table created"), Router.Execute(TEXT("data.create_datatable"), TableParams).bSuccess);
	UDataTable* Table = Cast<UDataTable>(LoadAsset444(TablePath));
	UScriptStruct* RowStruct = Table != nullptr ? const_cast<UScriptStruct*>(Table->GetRowStruct()) : nullptr;
	if (!TestNotNull(TEXT("table loads"), Table) || !TestNotNull(TEXT("row struct loads"), RowStruct) || StateProp.IsEmpty())
	{
		return false;
	}
	FProperty* StateProperty = FindFProperty<FProperty>(RowStruct, FName(*StateProp));
	if (!TestNotNull(TEXT("state property found"), StateProperty))
	{
		return false;
	}
	const FString LongRowSuffix = FString::ChrN(400, TEXT('X'));
	TArray<uint8> RowBuffer;
	RowBuffer.SetNumZeroed(RowStruct->GetStructureSize());
	for (int32 Index = 0; Index < 100; ++Index)
	{
		RowStruct->InitializeStruct(RowBuffer.GetData());
		if (!SetEnumRaw444(StateProperty, StateProperty->ContainerPtrToValuePtr<void>(RowBuffer.GetData()), 1))
		{
			RowStruct->DestroyStruct(RowBuffer.GetData());
			return false;
		}
		const FString RowName = FString::Printf(TEXT("R%03d_%s"), Index, *LongRowSuffix);
		Table->AddRow(FName(*RowName), RowBuffer.GetData(), RowStruct);
		RowStruct->DestroyStruct(RowBuffer.GetData());
	}

	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), EnumPath);
	RemoveParams->SetArrayField(TEXT("remove"), StringArray444({ TEXT("Active") }));
	RemoveParams->SetBoolField(TEXT("force"), true);
	const FCortexCommandResult Removed = Router.Execute(TEXT("data.update_user_enum"), RemoveParams);
	TestTrue(TEXT("forced removal succeeds"), Removed.bSuccess);
	if (Removed.bSuccess)
	{
		FString ReportPath;
		TestTrue(TEXT("oversized response returned report_path"), Removed.Data->TryGetStringField(TEXT("report_path"), ReportPath) && !ReportPath.IsEmpty());
		if (!ReportPath.IsEmpty())
		{
			const FString ReportFile = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), ReportPath));
			TestTrue(TEXT("automatic report file exists"), FPaths::FileExists(ReportFile));
			FString ReportText;
			TestTrue(TEXT("automatic report readable"), FFileHelper::LoadFileToString(ReportText, *ReportFile));
			TSharedPtr<FJsonObject> ReportJson;
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(ReportText);
			TestTrue(TEXT("automatic report parses"), FJsonSerializer::Deserialize(Reader, ReportJson) && ReportJson.IsValid());
			if (ReportJson.IsValid())
			{
				const TArray<TSharedPtr<FJsonObject>> Ops = Objects444(ReportJson, TEXT("operations"));
				const TSharedPtr<FJsonObject> RemoveOp = FindNamed444(Ops, TEXT("op"), TEXT("remove"));
				if (TestNotNull(TEXT("automatic report remove op"), RemoveOp.Get()))
				{
					TestEqual(TEXT("automatic report has all referencers"),
						Objects444(RemoveOp, TEXT("referencers")).Num(), 100);
				}
			}
			IFileManager::Get().Delete(*ReportFile, false, true, true);
		}
	}
	return true;
}
