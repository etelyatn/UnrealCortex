// Issue 373: set_class_defaults imports localization export text instead of storing it as a literal,
// and accepts the canonical String Table descriptor (without a redundant value) that
// get_class_defaults itself returns.

#include "Misc/AutomationTest.h"

#include "CortexBPCommandHandler.h"
#include "CortexBPEchoContractFixture.h"
#include "CortexCommandRouter.h"
#include "CortexEngineCompat.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Internationalization/StringTable.h"
#include "Internationalization/StringTableCore.h"
#include "Internationalization/Text.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/TextProperty.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectHash.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexBPIssue373Test
{
	const TCHAR* const TextPropertyName = TEXT("EchoText");
	const TCHAR* const TableKey = TEXT("PayKey");
	const TCHAR* const TableSource = TEXT("Pay");

	// Generated Blueprint subclass of the native echo fixture; EchoText is the FText property under
	// test. The package lives under /Game/Temp so the class-default setter accepts it as writable.
	struct FScopedFixture
	{
		UBlueprint* Blueprint = nullptr;
		FString AssetPath;

		FScopedFixture() = default;
		FScopedFixture(const FScopedFixture&) = delete;
		FScopedFixture& operator=(const FScopedFixture&) = delete;

		~FScopedFixture()
		{
			Retire();
		}

		bool Create()
		{
			const FString Path = FString::Printf(
				TEXT("/Game/Temp/CortexBPIssue373_%s"),
				*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8));
			UPackage* Package = CreatePackage(*Path);
			if (!Package)
			{
				return false;
			}

			Blueprint = FKismetEditorUtilities::CreateBlueprint(
				ACortexBPEchoContractActor::StaticClass(),
				Package,
				FName(*FPackageName::GetShortName(Path)),
				BPTYPE_Normal,
				UBlueprint::StaticClass(),
				UBlueprintGeneratedClass::StaticClass());
			if (!Blueprint)
			{
				Package->MarkAsGarbage();
				return false;
			}

			FKismetEditorUtilities::CompileBlueprint(Blueprint);
			AssetPath = Blueprint->GetPathName();
			return Blueprint->GeneratedClass != nullptr;
		}

		void Retire()
		{
			if (GEditor && GEditor->Trans)
			{
				GEditor->Trans->Reset(FText::FromString(TEXT("CortexBPIssue373Cleanup")));
			}
			if (!Blueprint)
			{
				return;
			}
			UPackage* Package = Blueprint->GetOutermost();
			if (!Package)
			{
				return;
			}
			ForEachObjectWithOuter(Package, [](UObject* Object)
			{
				Object->ClearFlags(RF_Public | RF_Standalone);
				if (!Object->IsA<UField>() || Object->IsA<UClass>())
				{
					Object->MarkAsGarbage();
				}
			});
			Package->MarkAsGarbage();
			Blueprint = nullptr;
		}
	};

	UStringTable* CreateTable()
	{
		UStringTable* Table = NewObject<UStringTable>(
			GetTransientPackage(),
			FName(FString::Printf(
				TEXT("Issue373StringTable_%s"),
				*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8))));
		Table->GetMutableStringTable()->SetNamespace(TEXT("Issue373NS"));
		CortexEngineCompat::SetStringTableSourceString(
			*Table->GetMutableStringTable(), TableKey, TableSource);
		return Table;
	}

	bool ReadNativeText(UBlueprint* Blueprint, FText& OutText)
	{
		if (!Blueprint || !Blueprint->GeneratedClass)
		{
			return false;
		}
		const FTextProperty* TextProperty =
			FindFProperty<FTextProperty>(Blueprint->GeneratedClass, FName(TextPropertyName));
		UObject* CDO = Blueprint->GeneratedClass->GetDefaultObject();
		if (!TextProperty || !CDO)
		{
			return false;
		}
		OutText = TextProperty->GetPropertyValue(TextProperty->ContainerPtrToValuePtr<void>(CDO));
		return true;
	}

	TSharedPtr<FJsonObject> MakeSetParams(
		const FString& AssetPath,
		const TSharedPtr<FJsonValue>& Value)
	{
		TSharedPtr<FJsonObject> Properties = MakeShared<FJsonObject>();
		Properties->SetField(TextPropertyName, Value);

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetObjectField(TEXT("properties"), Properties);
		Params->SetBoolField(TEXT("compile"), false);
		Params->SetBoolField(TEXT("save"), false);
		Params->SetStringField(TEXT("echo"), TEXT("full"));
		return Params;
	}

	TSharedPtr<FJsonObject> MakeReadParams(const FString& AssetPath)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetArrayField(TEXT("properties"), {
			MakeShared<FJsonValueString>(TextPropertyName)});
		return Params;
	}

	TSharedPtr<FJsonObject> ObjectField(
		const TSharedPtr<FJsonObject>& Owner,
		const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Object = nullptr;
		if (!Owner.IsValid() || !Owner->TryGetObjectField(Field, Object) || Object == nullptr)
		{
			return nullptr;
		}
		return *Object;
	}

	// The table_id/key identity every accepted form must produce.
	TSharedPtr<FJsonObject> ExpectedStringTable(const UStringTable* Table)
	{
		TSharedPtr<FJsonObject> StringTable = MakeShared<FJsonObject>();
		StringTable->SetStringField(TEXT("table_id"), Table->GetStringTableId().ToString());
		StringTable->SetStringField(TEXT("key"), TableKey);
		return StringTable;
	}

	void AssertTableBacked(
		FAutomationTestBase& Test,
		const TCHAR* Form,
		UBlueprint* Blueprint,
		const UStringTable* Table,
		const FCortexCommandResult& SetResult,
		const FCortexCommandResult& ReadResult)
	{
		Test.TestTrue(FString::Printf(TEXT("%s: set succeeds"), Form), SetResult.bSuccess);
		if (!SetResult.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("%s: set failed with %s: %s"),
				Form, *SetResult.ErrorCode, *SetResult.ErrorMessage));
			return;
		}

		// Native oracle: the stored FText is the reference, not literal display text.
		FText AppliedText;
		Test.TestTrue(FString::Printf(TEXT("%s: native FText is readable"), Form),
			ReadNativeText(Blueprint, AppliedText));
		FName TableId;
		FString Key;
		Test.TestTrue(FString::Printf(TEXT("%s: native FText is table-backed"), Form),
			FTextInspector::GetTableIdAndKey(AppliedText, TableId, Key));
		Test.TestEqual(FString::Printf(TEXT("%s: native table id matches"), Form),
			TableId, Table->GetStringTableId());
		Test.TestEqual(FString::Printf(TEXT("%s: native key matches"), Form), Key, FString(TableKey));
		Test.TestEqual(FString::Printf(TEXT("%s: native text resolves"), Form),
			AppliedText.ToString(), FString(TableSource));

		// Mutation echo: the canonical descriptor, not a literal.
		const TSharedPtr<FJsonObject> EchoRecord = ObjectField(
			ObjectField(SetResult.Data, TEXT("results")), TextPropertyName);
		const TSharedPtr<FJsonObject> NewValue = ObjectField(EchoRecord, TEXT("new_value"));
		if (Test.TestNotNull(FString::Printf(TEXT("%s: echo reports the new value"), Form), NewValue.Get()))
		{
			Test.TestEqual(FString::Printf(TEXT("%s: echo source kind is string_table"), Form),
				NewValue->GetStringField(TEXT("source_kind")), FString(TEXT("string_table")));
			Test.TestEqual(FString::Printf(TEXT("%s: echo value resolves"), Form),
				NewValue->GetStringField(TEXT("value")), FString(TableSource));
			const TSharedPtr<FJsonObject> EchoTable = ObjectField(NewValue, TEXT("string_table"));
			if (Test.TestNotNull(FString::Printf(TEXT("%s: echo exposes string_table"), Form), EchoTable.Get()))
			{
				Test.TestEqual(FString::Printf(TEXT("%s: echo table id matches"), Form),
					EchoTable->GetStringField(TEXT("table_id")),
					Table->GetStringTableId().ToString());
				Test.TestEqual(FString::Printf(TEXT("%s: echo key matches"), Form),
					EchoTable->GetStringField(TEXT("key")), FString(TableKey));
			}
		}

		// The readback the caller round-trips: property entry value descriptor plus its String Table
		// identity, exactly as get_class_defaults returns them.
		Test.TestTrue(FString::Printf(TEXT("%s: get_class_defaults succeeds"), Form), ReadResult.bSuccess);
		const TSharedPtr<FJsonObject> Entry = ObjectField(
			ObjectField(ReadResult.Data, TEXT("properties")), TextPropertyName);
		if (Test.TestNotNull(FString::Printf(TEXT("%s: readback entry exists"), Form), Entry.Get()))
		{
			const TSharedPtr<FJsonObject> ReadValue = ObjectField(Entry, TEXT("value"));
			if (Test.TestNotNull(FString::Printf(TEXT("%s: readback value descriptor exists"), Form), ReadValue.Get()))
			{
				Test.TestEqual(FString::Printf(TEXT("%s: readback source kind is string_table"), Form),
					ReadValue->GetStringField(TEXT("source_kind")), FString(TEXT("string_table")));
				Test.TestEqual(FString::Printf(TEXT("%s: readback value resolves"), Form),
					ReadValue->GetStringField(TEXT("value")), FString(TableSource));
			}
			const TSharedPtr<FJsonObject> ReadTable = ObjectField(Entry, TEXT("string_table"));
			if (Test.TestNotNull(FString::Printf(TEXT("%s: readback exposes the String Table identity"), Form), ReadTable.Get()))
			{
				Test.TestEqual(FString::Printf(TEXT("%s: readback table id matches"), Form),
					ReadTable->GetStringField(TEXT("table_id")),
					Table->GetStringTableId().ToString());
				Test.TestEqual(FString::Printf(TEXT("%s: readback key matches"), Form),
					ReadTable->GetStringField(TEXT("key")), FString(TableKey));
			}
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPIssue373SetClassDefaultsTextTest,
	"Cortex.Blueprint.Issue373.SetClassDefaultsText",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPIssue373SetClassDefaultsTextTest::RunTest(const FString& Parameters)
{
	using namespace CortexBPIssue373Test;

	FScopedFixture Fixture;
	if (!TestTrue(TEXT("fixture Blueprint is created"), Fixture.Create()))
	{
		return true;
	}
	UStringTable* Table = CreateTable();
	FCortexBPCommandHandler Handler;

	// Form 1: the Editor's own export text, as the issue reports it.
	const FString ExportText = FString::Printf(
		TEXT("LOCTABLE(\"%s\", \"%s\")"),
		*Table->GetStringTableId().ToString(), TableKey);
	const FCortexCommandResult ExportSet = Handler.Execute(
		TEXT("set_class_defaults"),
		MakeSetParams(Fixture.AssetPath, MakeShared<FJsonValueString>(ExportText)));
	const FCortexCommandResult ExportRead = Handler.Execute(
		TEXT("get_class_defaults"), MakeReadParams(Fixture.AssetPath));
	AssertTableBacked(
		*this, TEXT("export text"), Fixture.Blueprint, Table, ExportSet, ExportRead);

	// Form 2: the canonical String Table descriptor without the redundant display value.
	TSharedPtr<FJsonObject> Descriptor = MakeShared<FJsonObject>();
	Descriptor->SetStringField(TEXT("type"), TEXT("FText"));
	Descriptor->SetStringField(TEXT("source_kind"), TEXT("string_table"));
	Descriptor->SetObjectField(TEXT("string_table"), ExpectedStringTable(Table));
	const FCortexCommandResult DescriptorSet = Handler.Execute(
		TEXT("set_class_defaults"),
		MakeSetParams(Fixture.AssetPath, MakeShared<FJsonValueObject>(Descriptor)));
	const FCortexCommandResult DescriptorRead = Handler.Execute(
		TEXT("get_class_defaults"), MakeReadParams(Fixture.AssetPath));
	AssertTableBacked(
		*this, TEXT("value-less descriptor"), Fixture.Blueprint, Table, DescriptorSet, DescriptorRead);

	Table->MarkAsGarbage();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPIssue373MalformedExportTextTest,
	"Cortex.Blueprint.Issue373.MalformedExportText",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPIssue373MalformedExportTextTest::RunTest(const FString& Parameters)
{
	using namespace CortexBPIssue373Test;

	FScopedFixture Fixture;
	if (!TestTrue(TEXT("fixture Blueprint is created"), Fixture.Create()))
	{
		return true;
	}
	FCortexBPCommandHandler Handler;

	// Marker-prefixed but incomplete export text must refuse, not silently store display text.
	const FCortexCommandResult Result = Handler.Execute(
		TEXT("set_class_defaults"),
		MakeSetParams(
			Fixture.AssetPath,
			MakeShared<FJsonValueString>(TEXT("LOCTABLE(\"/Game/Test/ST_Test.ST_Test\")"))));

	TestFalse(TEXT("malformed export text refuses the write"), Result.bSuccess);
	TestEqual(TEXT("refusal is a type mismatch"), Result.ErrorCode, CortexErrorCodes::TypeMismatch);
	if (Result.ErrorDetails.IsValid())
	{
		FString Reason;
		TestTrue(TEXT("refusal carries the serializer reason"),
			Result.ErrorDetails->TryGetStringField(TEXT("reason"), Reason));
		TestTrue(TEXT("refusal reason names export text"), Reason.Contains(TEXT("export text")));
	}
	else
	{
		AddError(TEXT("refusal carries no details"));
	}

	// A refused write leaves the default untouched.
	FText NativeText;
	if (TestTrue(TEXT("native FText is readable"), ReadNativeText(Fixture.Blueprint, NativeText)))
	{
		FName TableId;
		FString Key;
		TestFalse(TEXT("refused write does not create a String Table reference"),
			FTextInspector::GetTableIdAndKey(NativeText, TableId, Key));
		TestEqual(TEXT("refused write leaves the seeded default"), NativeText.ToString(), FString(TEXT("abc")));
	}

	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
