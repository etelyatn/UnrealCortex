#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"
#include "CortexEngineCompat.h"
#include "CortexSerializer.h"
#include "CortexSerializerTextTestTypes.h"
#include "Dom/JsonValue.h"
#include "Internationalization/StringTable.h"
#include "Internationalization/StringTableCore.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerTextToJsonLiteralTest,
	"Cortex.Core.Serializer.TextToJson.Literal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSerializerTextToJsonLiteralTest::RunTest(const FString& Parameters)
{
	const FText LiteralText = FText::FromString(TEXT("Hello World"));
	const TSharedPtr<FJsonObject> Result = FCortexSerializer::TextToJson(LiteralText);

	TestTrue(TEXT("Result should be valid"), Result.IsValid());
	if (!Result.IsValid())
	{
		return false;
	}

	TestEqual(TEXT("value should be 'Hello World'"),
		Result->GetStringField(TEXT("value")), TEXT("Hello World"));
	TestFalse(TEXT("Literal text should not include string_table"),
		Result->HasField(TEXT("string_table")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerTextToJsonStringTableTest,
	"Cortex.Core.Serializer.TextToJson.StringTable",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSerializerTextToJsonStringTableTest::RunTest(const FString& Parameters)
{
	UStringTable* TestTable = NewObject<UStringTable>(
		GetTransientPackage(),
		FName(TEXT("TestStringTable_TextToJson")));
	TestTable->GetMutableStringTable()->SetNamespace(TEXT("TestNS"));
	CortexEngineCompat::SetStringTableSourceString(
		*TestTable->GetMutableStringTable(), TEXT("TestKey"), TEXT("Test Value"));

	const FText TableText = FText::FromStringTable(TestTable->GetStringTableId(), TEXT("TestKey"));
	const TSharedPtr<FJsonObject> Result = FCortexSerializer::TextToJson(TableText);

	TestTrue(TEXT("Result should be valid"), Result.IsValid());
	if (!Result.IsValid())
	{
		TestTable->MarkAsGarbage();
		return false;
	}

	TestEqual(TEXT("value should be resolved string"),
		Result->GetStringField(TEXT("value")), TEXT("Test Value"));
	TestTrue(TEXT("Table-backed text should include string_table"),
		Result->HasField(TEXT("string_table")));

	const TSharedPtr<FJsonObject>* StringTableObject = nullptr;
	if (Result->TryGetObjectField(TEXT("string_table"), StringTableObject) && StringTableObject)
	{
		TestTrue(TEXT("table_id should include table name"),
			(*StringTableObject)->GetStringField(TEXT("table_id")).Contains(
				TEXT("TestStringTable"), ESearchCase::CaseSensitive));
		TestEqual(TEXT("key should be TestKey"),
			(*StringTableObject)->GetStringField(TEXT("key")), TEXT("TestKey"));
	}

	TestTable->MarkAsGarbage();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerTextToJsonEmptyTest,
	"Cortex.Core.Serializer.TextToJson.Empty",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSerializerTextToJsonEmptyTest::RunTest(const FString& Parameters)
{
	const TSharedPtr<FJsonObject> Result = FCortexSerializer::TextToJson(FText::GetEmpty());

	TestTrue(TEXT("Result should be valid"), Result.IsValid());
	if (!Result.IsValid())
	{
		return false;
	}

	TestEqual(TEXT("value should be empty string"),
		Result->GetStringField(TEXT("value")), TEXT(""));
	TestFalse(TEXT("Empty text should not include string_table"),
		Result->HasField(TEXT("string_table")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerFTextEnrichmentPatternTest,
	"Cortex.Core.Serializer.TextToJson.EnrichmentPattern",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSerializerFTextEnrichmentPatternTest::RunTest(const FString& Parameters)
{
	const FText TestText = FText::FromString(TEXT("Enriched Text"));

	TSharedPtr<FJsonObject> PropertyObject = MakeShared<FJsonObject>();
	PropertyObject->SetStringField(TEXT("name"), TEXT("TestProp"));
	PropertyObject->SetStringField(TEXT("type"), TEXT("FText"));
	PropertyObject->SetStringField(TEXT("value"), TestText.ToString());

	const TSharedPtr<FJsonObject> TextJson = FCortexSerializer::TextToJson(TestText);
	if (TextJson->HasField(TEXT("string_table")))
	{
		PropertyObject->SetObjectField(TEXT("string_table"), TextJson->GetObjectField(TEXT("string_table")));
	}

	TestFalse(TEXT("Literal text should not add string_table sibling"),
		PropertyObject->HasField(TEXT("string_table")));
	TestEqual(TEXT("value should stay plain string"),
		PropertyObject->GetStringField(TEXT("value")), TEXT("Enriched Text"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerJsonToTextStringTableTest,
	"Cortex.Core.Serializer.JsonToText.StringTable",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSerializerJsonToTextStringTableTest::RunTest(const FString& Parameters)
{
	UStringTable* TestTable = NewObject<UStringTable>(
		GetTransientPackage(),
		FName(TEXT("TestStringTable_JsonToText")));
	TestTable->GetMutableStringTable()->SetNamespace(TEXT("TestNS"));
	CortexEngineCompat::SetStringTableSourceString(
		*TestTable->GetMutableStringTable(), TEXT("TestKey"), TEXT("Test Value"));

	TSharedPtr<FJsonObject> StringTableObject = MakeShared<FJsonObject>();
	StringTableObject->SetStringField(TEXT("table_id"), TestTable->GetStringTableId().ToString());
	StringTableObject->SetStringField(TEXT("key"), TEXT("TestKey"));

	TSharedPtr<FJsonObject> TextObject = MakeShared<FJsonObject>();
	TextObject->SetStringField(TEXT("value"), TEXT("Test Value"));
	TextObject->SetObjectField(TEXT("string_table"), StringTableObject);

	UCortexSerializerTextTestObject* TestObject = NewObject<UCortexSerializerTextTestObject>();
	TArray<FString> Warnings;
	const bool bSuccess = FCortexSerializer::JsonToProperty(
		MakeShared<FJsonValueObject>(TextObject),
		UCortexSerializerTextTestObject::StaticClass()->FindPropertyByName(TEXT("Title")),
		UCortexSerializerTextTestObject::StaticClass()->FindPropertyByName(TEXT("Title"))->ContainerPtrToValuePtr<void>(TestObject),
		TestObject,
		Warnings);

	TestTrue(TEXT("Table-backed FText should deserialize"), bSuccess);
	TestEqual(TEXT("No warnings should be reported"), Warnings.Num(), 0);
	TestEqual(TEXT("Text resolves through table"), TestObject->Title.ToString(), TEXT("Test Value"));

	FName TableId;
	FString Key;
	TestTrue(TEXT("Deserialized text keeps string table metadata"),
		FTextInspector::GetTableIdAndKey(TestObject->Title, TableId, Key));
	TestEqual(TEXT("Table id matches"), TableId, TestTable->GetStringTableId());
	TestEqual(TEXT("Key matches"), Key, TEXT("TestKey"));

	TestObject->MarkAsGarbage();
	TestTable->MarkAsGarbage();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerTextDescriptorNormalizeLiteralTest,
	"Cortex.Core.Serializer.TextDescriptor.NormalizeLiteral",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSerializerTextDescriptorNormalizeLiteralTest::RunTest(const FString& Parameters)
{
	TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
	Input->SetStringField(TEXT("type"), TEXT("FText"));
	Input->SetStringField(TEXT("source_kind"), TEXT("literal"));
	Input->SetStringField(TEXT("value"), TEXT("Literal Pay"));

	TArray<FString> Errors;
	TSharedPtr<FJsonObject> Normalized;
	FText Text;
	const bool bOk = FCortexSerializer::NormalizeTextDescriptor(
		MakeShared<FJsonValueObject>(Input),
		Normalized,
		&Text,
		Errors);

	TestTrue(TEXT("literal descriptor normalizes"), bOk);
	TestEqual(TEXT("no errors"), Errors.Num(), 0);
	TestEqual(TEXT("type is FText"), Normalized->GetStringField(TEXT("type")), TEXT("FText"));
	TestEqual(TEXT("source kind is literal"), Normalized->GetStringField(TEXT("source_kind")), TEXT("literal"));
	TestEqual(TEXT("value preserved"), Normalized->GetStringField(TEXT("value")), TEXT("Literal Pay"));
	TestFalse(TEXT("literal has no string table"), Normalized->HasField(TEXT("string_table")));
	TestEqual(TEXT("FText value resolves"), Text.ToString(), TEXT("Literal Pay"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerTextDescriptorNormalizeHistoricalStringTableTest,
	"Cortex.Core.Serializer.TextDescriptor.NormalizeHistoricalStringTable",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSerializerTextDescriptorNormalizeHistoricalStringTableTest::RunTest(const FString& Parameters)
{
	UStringTable* TestTable = NewObject<UStringTable>(
		GetTransientPackage(),
		FName(TEXT("TestStringTable_NormalizeHistorical")));
	TestTable->GetMutableStringTable()->SetNamespace(TEXT("TestNS"));
	CortexEngineCompat::SetStringTableSourceString(
		*TestTable->GetMutableStringTable(), TEXT("PayKey"), TEXT("Pay"));

	TSharedPtr<FJsonObject> StringTable = MakeShared<FJsonObject>();
	StringTable->SetStringField(TEXT("table_id"), TestTable->GetStringTableId().ToString());
	StringTable->SetStringField(TEXT("key"), TEXT("PayKey"));

	TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
	Input->SetStringField(TEXT("value"), TEXT("Pay"));
	Input->SetObjectField(TEXT("string_table"), StringTable);

	TArray<FString> Errors;
	TSharedPtr<FJsonObject> Normalized;
	FText Text;
	const bool bOk = FCortexSerializer::NormalizeTextDescriptor(
		MakeShared<FJsonValueObject>(Input),
		Normalized,
		&Text,
		Errors);

	TestTrue(TEXT("historical string_table shape normalizes"), bOk);
	TestEqual(TEXT("source kind inferred"), Normalized->GetStringField(TEXT("source_kind")), TEXT("string_table"));
	TestEqual(TEXT("type inferred"), Normalized->GetStringField(TEXT("type")), TEXT("FText"));
	TestEqual(TEXT("value preserved"), Normalized->GetStringField(TEXT("value")), TEXT("Pay"));

	const TSharedPtr<FJsonObject>* NormalizedStringTable = nullptr;
	TestTrue(TEXT("normalized output has string_table"),
		Normalized->TryGetObjectField(TEXT("string_table"), NormalizedStringTable));
	TestEqual(TEXT("key preserved"),
		(*NormalizedStringTable)->GetStringField(TEXT("key")), TEXT("PayKey"));

	FName TableId;
	FString Key;
	TestTrue(TEXT("FText keeps table metadata"), FTextInspector::GetTableIdAndKey(Text, TableId, Key));
	TestEqual(TEXT("table id preserved"), TableId, TestTable->GetStringTableId());
	TestEqual(TEXT("key preserved in FText"), Key, TEXT("PayKey"));

	TestTable->MarkAsGarbage();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerTextDescriptorRejectUnsupportedSourceKindTest,
	"Cortex.Core.Serializer.TextDescriptor.RejectUnsupportedSourceKind",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSerializerTextDescriptorRejectUnsupportedSourceKindTest::RunTest(const FString& Parameters)
{
	TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
	Input->SetStringField(TEXT("type"), TEXT("FText"));
	Input->SetStringField(TEXT("source_kind"), TEXT("format"));
	Input->SetStringField(TEXT("value"), TEXT("{Count} items"));

	TArray<FString> Errors;
	TSharedPtr<FJsonObject> Normalized;
	const bool bOk = FCortexSerializer::NormalizeTextDescriptor(
		MakeShared<FJsonValueObject>(Input),
		Normalized,
		nullptr,
		Errors);

	TestFalse(TEXT("unsupported format source kind is rejected"), bOk);
	TestTrue(TEXT("error mentions source_kind"),
		Errors.Num() > 0 && Errors[0].Contains(TEXT("source_kind")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerStructToJsonStringTableTextTest,
	"Cortex.Core.Serializer.JsonToText.StructToJsonStringTable",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSerializerStructToJsonStringTableTextTest::RunTest(const FString& Parameters)
{
	UStringTable* TestTable = NewObject<UStringTable>(
		GetTransientPackage(),
		FName(TEXT("TestStringTable_StructToJsonText")));
	TestTable->GetMutableStringTable()->SetNamespace(TEXT("TestNS"));
	CortexEngineCompat::SetStringTableSourceString(
		*TestTable->GetMutableStringTable(), TEXT("TestKey"), TEXT("Test Value"));

	UCortexSerializerTextTestObject* TestObject = NewObject<UCortexSerializerTextTestObject>();
	TestObject->Title = FText::FromStringTable(TestTable->GetStringTableId(), TEXT("TestKey"));

	const TSharedPtr<FJsonObject> Result = FCortexSerializer::StructToJson(
		UCortexSerializerTextTestObject::StaticClass(),
		TestObject);

	TestTrue(TEXT("Struct JSON should be valid"), Result.IsValid());
	const TSharedPtr<FJsonObject>* TitleObject = nullptr;
	TestTrue(TEXT("FText property should serialize as object"),
		Result.IsValid() && Result->TryGetObjectField(TEXT("Title"), TitleObject));
	if (TitleObject != nullptr && (*TitleObject).IsValid())
	{
		TestEqual(TEXT("FText object should include type"),
			(*TitleObject)->GetStringField(TEXT("type")), TEXT("FText"));
		TestTrue(TEXT("FText object should include source_kind"),
			(*TitleObject)->HasTypedField<EJson::String>(TEXT("source_kind")));
		TestEqual(TEXT("FText object should include value"),
			(*TitleObject)->GetStringField(TEXT("value")), TEXT("Test Value"));
		TestTrue(TEXT("FText object should include string_table"),
			(*TitleObject)->HasField(TEXT("string_table")));

		const TSharedPtr<FJsonObject>* StringTableObject = nullptr;
		if ((*TitleObject)->TryGetObjectField(TEXT("string_table"), StringTableObject) && StringTableObject != nullptr)
		{
			TestEqual(TEXT("Serialized table id matches"),
				(*StringTableObject)->GetStringField(TEXT("table_id")),
				TestTable->GetStringTableId().ToString());
			TestEqual(TEXT("Serialized key matches"),
				(*StringTableObject)->GetStringField(TEXT("key")),
				TEXT("TestKey"));
		}
	}

	TestObject->MarkAsGarbage();
	TestTable->MarkAsGarbage();
	return true;
}

// Issue 373: a bare string that spells localization export text is imported the way the Editor
// imports text, instead of being stored as a literal display string.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerTextDescriptorImportLocalizationExportTextTest,
	"Cortex.Core.Serializer.TextDescriptor.ImportLocalizationExportText",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSerializerTextDescriptorImportLocalizationExportTextTest::RunTest(const FString& Parameters)
{
	UStringTable* TestTable = NewObject<UStringTable>(
		GetTransientPackage(),
		FName(TEXT("TestStringTable_ExportText")));
	TestTable->GetMutableStringTable()->SetNamespace(TEXT("TestNS"));
	CortexEngineCompat::SetStringTableSourceString(
		*TestTable->GetMutableStringTable(), TEXT("PayKey"), TEXT("Pay"));

	// LOCTABLE(...) becomes a String Table reference, not literal display text.
	{
		const FString ExportText = FString::Printf(
			TEXT("LOCTABLE(\"%s\", \"PayKey\")"),
			*TestTable->GetStringTableId().ToString());

		TArray<FString> Errors;
		TSharedPtr<FJsonObject> Normalized;
		FText Text;
		const bool bOk = FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueString>(ExportText),
			Normalized,
			&Text,
			Errors);

		TestTrue(TEXT("LOCTABLE export text is accepted"), bOk);
		TestEqual(TEXT("LOCTABLE import reports no errors"), Errors.Num(), 0);
		if (bOk && Normalized.IsValid())
		{
			TestEqual(TEXT("LOCTABLE import reports a String Table source"),
				Normalized->GetStringField(TEXT("source_kind")), TEXT("string_table"));
			TestEqual(TEXT("LOCTABLE import resolves the table source string"),
				Normalized->GetStringField(TEXT("value")), TEXT("Pay"));
			const TSharedPtr<FJsonObject>* StringTableObject = nullptr;
			if (TestTrue(TEXT("LOCTABLE import exposes string_table"),
					Normalized->TryGetObjectField(TEXT("string_table"), StringTableObject)
					&& StringTableObject != nullptr))
			{
				TestEqual(TEXT("LOCTABLE import keeps the table id"),
					(*StringTableObject)->GetStringField(TEXT("table_id")),
					TestTable->GetStringTableId().ToString());
				TestEqual(TEXT("LOCTABLE import keeps the key"),
					(*StringTableObject)->GetStringField(TEXT("key")), TEXT("PayKey"));
			}
		}

		FName TableId;
		FString Key;
		TestTrue(TEXT("LOCTABLE import produces a table-backed FText"),
			FTextInspector::GetTableIdAndKey(Text, TableId, Key));
		TestEqual(TEXT("LOCTABLE import table id survives"), TableId, TestTable->GetStringTableId());
		TestEqual(TEXT("LOCTABLE import key survives"), Key, TEXT("PayKey"));
	}

	// NSLOCTEXT(...) becomes a namespaced literal with the same identity.
	{
		TArray<FString> Errors;
		TSharedPtr<FJsonObject> Normalized;
		FText Text;
		const bool bOk = FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueString>(TEXT("NSLOCTEXT(\"TestNS\", \"HelloKey\", \"Hello Default\")")),
			Normalized,
			&Text,
			Errors);

		TestTrue(TEXT("NSLOCTEXT export text is accepted"), bOk);
		TestEqual(TEXT("NSLOCTEXT import reports no errors"), Errors.Num(), 0);
		if (bOk && Normalized.IsValid())
		{
			TestEqual(TEXT("NSLOCTEXT import is a literal"),
				Normalized->GetStringField(TEXT("source_kind")), TEXT("literal"));
			TestEqual(TEXT("NSLOCTEXT import keeps the display text"),
				Normalized->GetStringField(TEXT("value")), TEXT("Hello Default"));
			FString Namespace;
			FString ParsedKey;
			TestTrue(TEXT("NSLOCTEXT import keeps the namespace"),
				Normalized->TryGetStringField(TEXT("namespace"), Namespace));
			TestEqual(TEXT("NSLOCTEXT namespace value"), Namespace, TEXT("TestNS"));
			TestTrue(TEXT("NSLOCTEXT import keeps the key"),
				Normalized->TryGetStringField(TEXT("key"), ParsedKey));
			TestEqual(TEXT("NSLOCTEXT key value"), ParsedKey, TEXT("HelloKey"));
		}
		TestEqual(TEXT("NSLOCTEXT import resolves the display text"), Text.ToString(), TEXT("Hello Default"));
	}

	// A plain string keeps the literal contract.
	{
		TArray<FString> Errors;
		TSharedPtr<FJsonObject> Normalized;
		FText Text;
		const bool bOk = FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueString>(TEXT("Hello World")),
			Normalized,
			&Text,
			Errors);

		TestTrue(TEXT("plain string is accepted"), bOk);
		TestEqual(TEXT("plain string reports no errors"), Errors.Num(), 0);
		TestEqual(TEXT("plain string stays a literal"),
			Normalized->GetStringField(TEXT("source_kind")), TEXT("literal"));
		TestEqual(TEXT("plain string keeps its display text"),
			Normalized->GetStringField(TEXT("value")), TEXT("Hello World"));
	}

	// A structured literal stays literal even when its display text looks like export text.
	{
		TSharedPtr<FJsonObject> LiteralInput = MakeShared<FJsonObject>();
		LiteralInput->SetStringField(TEXT("source_kind"), TEXT("literal"));
		LiteralInput->SetStringField(
			TEXT("value"), TEXT("LOCTABLE(\"/Game/Test/ST_Test.ST_Test\", \"PayKey\")"));

		TArray<FString> Errors;
		TSharedPtr<FJsonObject> Normalized;
		FText Text;
		const bool bOk = FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueObject>(LiteralInput),
			Normalized,
			&Text,
			Errors);

		TestTrue(TEXT("structured literal is accepted"), bOk);
		TestEqual(TEXT("structured literal reports no errors"), Errors.Num(), 0);
		TestEqual(TEXT("structured literal keeps source_kind literal"),
			Normalized->GetStringField(TEXT("source_kind")), TEXT("literal"));
		FName TableId;
		FString Key;
		TestFalse(TEXT("structured literal is not imported as a String Table reference"),
			FTextInspector::GetTableIdAndKey(Text, TableId, Key));
	}

	TestTable->MarkAsGarbage();
	return true;
}

// Issue 373: a marker-prefixed value that is not complete export text is refused, never stored as
// a literal.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerTextDescriptorImportLocalizationExportTextRefusedTest,
	"Cortex.Core.Serializer.TextDescriptor.ImportLocalizationExportTextRefused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSerializerTextDescriptorImportLocalizationExportTextRefusedTest::RunTest(const FString& Parameters)
{
	// Missing the key argument: the engine's complex parser rejects it.
	{
		TArray<FString> Errors;
		TSharedPtr<FJsonObject> Normalized;
		FText Text;
		const bool bOk = FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueString>(TEXT("LOCTABLE(\"/Game/Test/ST_Test.ST_Test\")")),
			Normalized,
			&Text,
			Errors);

		TestFalse(TEXT("malformed LOCTABLE is refused"), bOk);
		TestTrue(TEXT("refusal names export text"),
			Errors.Num() > 0 && Errors[0].Contains(TEXT("export text")));
	}

	// Complete, resolvable export text followed by trailing content is not a complete value.
	UStringTable* TestTable = NewObject<UStringTable>(
		GetTransientPackage(),
		FName(TEXT("TestStringTable_ExportTextTrailing")));
	TestTable->GetMutableStringTable()->SetNamespace(TEXT("TestNS"));
	CortexEngineCompat::SetStringTableSourceString(
		*TestTable->GetMutableStringTable(), TEXT("Pay"), TEXT("Pay"));
	{
		const FString TrailingValue = FString::Printf(
			TEXT("LOCTABLE(\"%s\", \"Pay\") trailing"),
			*TestTable->GetStringTableId().ToString());

		TArray<FString> Errors;
		TSharedPtr<FJsonObject> Normalized;
		FText Text;
		const bool bOk = FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueString>(TrailingValue),
			Normalized,
			&Text,
			Errors);

		TestFalse(TEXT("export text with trailing content is refused"), bOk);
		TestTrue(TEXT("refusal names trailing content"),
			Errors.Num() > 0 && Errors[0].Contains(TEXT("trailing")));
	}

	TestTable->MarkAsGarbage();
	return true;
}

// Issue 373: the canonical String Table identity is accepted without a redundant display value.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerTextDescriptorStringTableWithoutValueTest,
	"Cortex.Core.Serializer.TextDescriptor.StringTableWithoutValue",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSerializerTextDescriptorStringTableWithoutValueTest::RunTest(const FString& Parameters)
{
	UStringTable* TestTable = NewObject<UStringTable>(
		GetTransientPackage(),
		FName(TEXT("TestStringTable_WithoutValue")));
	TestTable->GetMutableStringTable()->SetNamespace(TEXT("TestNS"));
	CortexEngineCompat::SetStringTableSourceString(
		*TestTable->GetMutableStringTable(), TEXT("PayKey"), TEXT("Pay"));

	TSharedPtr<FJsonObject> StringTable = MakeShared<FJsonObject>();
	StringTable->SetStringField(TEXT("table_id"), TestTable->GetStringTableId().ToString());
	StringTable->SetStringField(TEXT("key"), TEXT("PayKey"));

	TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
	Input->SetStringField(TEXT("type"), TEXT("FText"));
	Input->SetStringField(TEXT("source_kind"), TEXT("string_table"));
	Input->SetObjectField(TEXT("string_table"), StringTable);

	TArray<FString> Errors;
	TSharedPtr<FJsonObject> Normalized;
	FText Text;
	const bool bOk = FCortexSerializer::NormalizeTextDescriptor(
		MakeShared<FJsonValueObject>(Input),
		Normalized,
		&Text,
		Errors);

	TestTrue(TEXT("value-less String Table descriptor is accepted"), bOk);
	TestEqual(TEXT("value-less descriptor reports no errors"), Errors.Num(), 0);
	if (bOk && Normalized.IsValid())
	{
		TestEqual(TEXT("source kind preserved"),
			Normalized->GetStringField(TEXT("source_kind")), TEXT("string_table"));
		TestEqual(TEXT("missing value is resolved from the table"),
			Normalized->GetStringField(TEXT("value")), TEXT("Pay"));

		const TSharedPtr<FJsonObject> ExpectedDescriptor = FCortexSerializer::TextToJson(Text);
		TArray<FString> CompareErrors;
		TestTrue(TEXT("normalized descriptor matches its readback"),
			FCortexSerializer::TextDescriptorsEqual(
				MakeShared<FJsonValueObject>(Normalized),
				MakeShared<FJsonValueObject>(ExpectedDescriptor),
				CompareErrors));
	}

	FName TableId;
	FString Key;
	TestTrue(TEXT("FText keeps table metadata"), FTextInspector::GetTableIdAndKey(Text, TableId, Key));
	TestEqual(TEXT("table id preserved"), TableId, TestTable->GetStringTableId());
	TestEqual(TEXT("key preserved in FText"), Key, TEXT("PayKey"));

	// A value-less descriptor may reference a table that is not loaded. The stored reference is the
	// same; the normalized value is whatever TextToJson reports for that reference, so the
	// descriptor still compares equal to its own readback. The engine logs the missing entry once.
	{
		const FString MissingTableId = FString::Printf(
			TEXT("/Game/Tests/Issue373Missing_%s.Issue373Missing_%s"),
			*FGuid::NewGuid().ToString(EGuidFormats::Digits),
			*FGuid::NewGuid().ToString(EGuidFormats::Digits));

		TSharedPtr<FJsonObject> MissingStringTable = MakeShared<FJsonObject>();
		MissingStringTable->SetStringField(TEXT("table_id"), MissingTableId);
		MissingStringTable->SetStringField(TEXT("key"), TEXT("MissingKey"));

		TSharedPtr<FJsonObject> MissingInput = MakeShared<FJsonObject>();
		MissingInput->SetStringField(TEXT("source_kind"), TEXT("string_table"));
		MissingInput->SetObjectField(TEXT("string_table"), MissingStringTable);

		AddExpectedMessage(
			TEXT("Failed to find string table entry"),
			ELogVerbosity::Warning,
			EAutomationExpectedMessageFlags::Contains,
			1);

		TArray<FString> MissingErrors;
		TSharedPtr<FJsonObject> MissingNormalized;
		FText MissingText;
		const bool bMissingOk = FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueObject>(MissingInput),
			MissingNormalized,
			&MissingText,
			MissingErrors);

		TestTrue(TEXT("unloaded table descriptor is accepted"), bMissingOk);
		TestEqual(TEXT("unloaded table descriptor reports no errors"), MissingErrors.Num(), 0);
		if (bMissingOk && MissingNormalized.IsValid())
		{
			const TSharedPtr<FJsonObject> Readback = FCortexSerializer::TextToJson(MissingText);
			TestEqual(TEXT("unloaded table value matches the readback"),
				MissingNormalized->GetStringField(TEXT("value")),
				Readback->GetStringField(TEXT("value")));

			TArray<FString> CompareErrors;
			TestTrue(TEXT("unloaded table descriptor matches its readback"),
				FCortexSerializer::TextDescriptorsEqual(
					MakeShared<FJsonValueObject>(MissingNormalized),
					MakeShared<FJsonValueObject>(Readback),
					CompareErrors));
		}
	}

	// A literal descriptor still requires its display value.
	{
		TSharedPtr<FJsonObject> LiteralInput = MakeShared<FJsonObject>();
		LiteralInput->SetStringField(TEXT("source_kind"), TEXT("literal"));

		TArray<FString> LiteralErrors;
		TSharedPtr<FJsonObject> LiteralNormalized;
		const bool bLiteralOk = FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueObject>(LiteralInput),
			LiteralNormalized,
			nullptr,
			LiteralErrors);
		TestFalse(TEXT("literal descriptor without value is refused"), bLiteralOk);
		TestTrue(TEXT("literal refusal names the value"),
			LiteralErrors.Num() > 0 && LiteralErrors[0].Contains(TEXT("value")));
	}

	// A present non-string value is refused explicitly, not treated as missing.
	{
		TSharedPtr<FJsonObject> NonStringInput = MakeShared<FJsonObject>();
		NonStringInput->SetStringField(TEXT("source_kind"), TEXT("string_table"));
		NonStringInput->SetNumberField(TEXT("value"), 5);
		NonStringInput->SetObjectField(TEXT("string_table"), StringTable);

		TArray<FString> NonStringErrors;
		TSharedPtr<FJsonObject> NonStringNormalized;
		const bool bNonStringOk = FCortexSerializer::NormalizeTextDescriptor(
			MakeShared<FJsonValueObject>(NonStringInput),
			NonStringNormalized,
			nullptr,
			NonStringErrors);
		TestFalse(TEXT("non-string value is refused"), bNonStringOk);
		TestTrue(TEXT("non-string refusal names the value type"),
			NonStringErrors.Num() > 0 && NonStringErrors[0].Contains(TEXT("string")));
	}

	TestTable->MarkAsGarbage();
	return true;
}

