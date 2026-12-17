// Issue 444: data user-defined struct (UDS) and enum (UDE) creation and editing commands.

#include "Misc/AutomationTest.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexCommandRouter.h"
#include "CortexDataCommandHandler.h"
#include "CortexTypes.h"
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
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "PackageTools.h"
#include "StructUtils/UserDefinedStruct.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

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
