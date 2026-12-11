// CortexSerializerStructTextTest.cpp
// Tests for FCortexSerializer::JsonToProperty Unreal text-form struct values.

#include "CoreMinimal.h"
#include "Misc/AutomationTest.h"
#include "CortexSerializer.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Math/Color.h"

namespace
{
	FStructProperty* FindLinearColorProperty()
	{
		UClass* VecParamClass = FindObject<UClass>(nullptr,
			TEXT("/Script/Engine.MaterialExpressionVectorParameter"));
		if (VecParamClass == nullptr)
		{
			return nullptr;
		}

		return CastField<FStructProperty>(VecParamClass->FindPropertyByName(TEXT("DefaultValue")));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerStructTextLinearColorTest,
	"Cortex.Core.Serializer.StructText.LinearColor",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexSerializerStructTextLinearColorTest::RunTest(const FString& Parameters)
{
	FStructProperty* StructProp = FindLinearColorProperty();
	if (StructProp == nullptr)
	{
		AddInfo(TEXT("MaterialExpressionVectorParameter.DefaultValue not found — skipping"));
		return true;
	}

	FLinearColor Result = FLinearColor::Black;
	TArray<FString> Warnings;
	const bool bOk = FCortexSerializer::JsonToProperty(
		MakeShared<FJsonValueString>(TEXT("(R=0.8,G=0.2,B=0.1,A=1)")),
		StructProp,
		&Result,
		nullptr,
		Warnings);

	TestTrue(TEXT("Unreal text form parses"), bOk);
	TestEqual(TEXT("No warnings"), Warnings.Num(), 0);
	TestTrue(TEXT("R ~= 0.8"), FMath::IsNearlyEqual(Result.R, 0.8f, 0.0001f));
	TestTrue(TEXT("G ~= 0.2"), FMath::IsNearlyEqual(Result.G, 0.2f, 0.0001f));
	TestTrue(TEXT("B ~= 0.1"), FMath::IsNearlyEqual(Result.B, 0.1f, 0.0001f));
	TestTrue(TEXT("A ~= 1.0"), FMath::IsNearlyEqual(Result.A, 1.0f, 0.0001f));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerStructTextInvalidRefusedTest,
	"Cortex.Core.Serializer.StructText.InvalidRefused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexSerializerStructTextInvalidRefusedTest::RunTest(const FString& Parameters)
{
	FStructProperty* StructProp = FindLinearColorProperty();
	if (StructProp == nullptr)
	{
		AddInfo(TEXT("MaterialExpressionVectorParameter.DefaultValue not found — skipping"));
		return true;
	}

	FLinearColor Result(0.25f, 0.5f, 0.75f, 1.0f);
	TArray<FString> Warnings;
	const bool bOk = FCortexSerializer::JsonToProperty(
		MakeShared<FJsonValueString>(TEXT("not-a-color")),
		StructProp,
		&Result,
		nullptr,
		Warnings);

	TestFalse(TEXT("Invalid text is refused"), bOk);
	TestTrue(TEXT("Warnings are emitted"), Warnings.Num() > 0);
	if (Warnings.Num() > 0)
	{
		const FString& ShapeWarning = Warnings.Last();
		TestTrue(TEXT("Warning names the object form"), ShapeWarning.Contains(TEXT("object")));
		TestTrue(TEXT("Warning names the text form"), ShapeWarning.Contains(TEXT("text")));
	}
	TestTrue(TEXT("R unchanged"), FMath::IsNearlyEqual(Result.R, 0.25f, 0.0001f));
	TestTrue(TEXT("G unchanged"), FMath::IsNearlyEqual(Result.G, 0.5f, 0.0001f));
	TestTrue(TEXT("B unchanged"), FMath::IsNearlyEqual(Result.B, 0.75f, 0.0001f));
	TestTrue(TEXT("A unchanged"), FMath::IsNearlyEqual(Result.A, 1.0f, 0.0001f));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerStructTextScientificNotationTest,
	"Cortex.Core.Serializer.StructText.ScientificNotation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexSerializerStructTextScientificNotationTest::RunTest(const FString& Parameters)
{
	FStructProperty* StructProp = FindLinearColorProperty();
	if (StructProp == nullptr)
	{
		AddInfo(TEXT("MaterialExpressionVectorParameter.DefaultValue not found — skipping"));
		return true;
	}

	FLinearColor Result = FLinearColor::Black;
	TArray<FString> Warnings;
	const bool bOk = FCortexSerializer::JsonToProperty(
		MakeShared<FJsonValueString>(TEXT("(R=8e-1,G=2e-1,B=1e-1,A=1)")),
		StructProp,
		&Result,
		nullptr,
		Warnings);

	TestTrue(TEXT("Scientific notation parses"), bOk);
	TestEqual(TEXT("No warnings"), Warnings.Num(), 0);
	TestTrue(TEXT("R ~= 0.8"), FMath::IsNearlyEqual(Result.R, 0.8f, 0.0001f));
	TestTrue(TEXT("G ~= 0.2"), FMath::IsNearlyEqual(Result.G, 0.2f, 0.0001f));
	TestTrue(TEXT("B ~= 0.1"), FMath::IsNearlyEqual(Result.B, 0.1f, 0.0001f));
	TestTrue(TEXT("A ~= 1.0"), FMath::IsNearlyEqual(Result.A, 1.0f, 0.0001f));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerStructTextMalformedFieldRefusedTest,
	"Cortex.Core.Serializer.StructText.MalformedFieldRefused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexSerializerStructTextMalformedFieldRefusedTest::RunTest(const FString& Parameters)
{
	FStructProperty* StructProp = FindLinearColorProperty();
	if (StructProp == nullptr)
	{
		AddInfo(TEXT("MaterialExpressionVectorParameter.DefaultValue not found — skipping"));
		return true;
	}

	// The engine lexer silently writes zero for "bad"; the strict parser must refuse instead.
	FLinearColor Result(0.25f, 0.5f, 0.75f, 1.0f);
	TArray<FString> Warnings;
	const bool bOk = FCortexSerializer::JsonToProperty(
		MakeShared<FJsonValueString>(TEXT("(R=bad,G=0.2,B=0.1,A=1)")),
		StructProp,
		&Result,
		nullptr,
		Warnings);

	TestFalse(TEXT("Malformed field value is refused"), bOk);
	TestTrue(TEXT("Warnings are emitted"), Warnings.Num() > 0);
	TestTrue(TEXT("R unchanged"), FMath::IsNearlyEqual(Result.R, 0.25f, 0.0001f));
	TestTrue(TEXT("G unchanged"), FMath::IsNearlyEqual(Result.G, 0.5f, 0.0001f));
	TestTrue(TEXT("B unchanged"), FMath::IsNearlyEqual(Result.B, 0.75f, 0.0001f));
	TestTrue(TEXT("A unchanged"), FMath::IsNearlyEqual(Result.A, 1.0f, 0.0001f));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerStructTextPartialKeepsLiveValuesTest,
	"Cortex.Core.Serializer.StructText.PartialKeepsLiveValues",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexSerializerStructTextPartialKeepsLiveValuesTest::RunTest(const FString& Parameters)
{
	FStructProperty* StructProp = FindLinearColorProperty();
	if (StructProp == nullptr)
	{
		AddInfo(TEXT("MaterialExpressionVectorParameter.DefaultValue not found — skipping"));
		return true;
	}

	FLinearColor Result(0.25f, 0.5f, 0.75f, 1.0f);
	TArray<FString> Warnings;
	const bool bOk = FCortexSerializer::JsonToProperty(
		MakeShared<FJsonValueString>(TEXT("(R=0.4)")),
		StructProp,
		&Result,
		nullptr,
		Warnings);

	TestTrue(TEXT("Partial text parses"), bOk);
	TestEqual(TEXT("No warnings"), Warnings.Num(), 0);
	TestTrue(TEXT("R ~= 0.4"), FMath::IsNearlyEqual(Result.R, 0.4f, 0.0001f));
	TestTrue(TEXT("G keeps live value"), FMath::IsNearlyEqual(Result.G, 0.5f, 0.0001f));
	TestTrue(TEXT("B keeps live value"), FMath::IsNearlyEqual(Result.B, 0.75f, 0.0001f));
	TestTrue(TEXT("A keeps live value"), FMath::IsNearlyEqual(Result.A, 1.0f, 0.0001f));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSerializerStructTextObjectFormUnchangedTest,
	"Cortex.Core.Serializer.StructText.ObjectFormUnchanged",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexSerializerStructTextObjectFormUnchangedTest::RunTest(const FString& Parameters)
{
	FStructProperty* StructProp = FindLinearColorProperty();
	if (StructProp == nullptr)
	{
		AddInfo(TEXT("MaterialExpressionVectorParameter.DefaultValue not found — skipping"));
		return true;
	}

	TSharedPtr<FJsonObject> JsonObject = MakeShared<FJsonObject>();
	JsonObject->SetNumberField(TEXT("R"), 0.4);
	JsonObject->SetNumberField(TEXT("G"), 0.3);
	JsonObject->SetNumberField(TEXT("B"), 0.2);
	JsonObject->SetNumberField(TEXT("A"), 1.0);

	FLinearColor Result = FLinearColor::Black;
	TArray<FString> Warnings;
	const bool bOk = FCortexSerializer::JsonToProperty(
		MakeShared<FJsonValueObject>(JsonObject),
		StructProp,
		&Result,
		nullptr,
		Warnings);

	TestTrue(TEXT("Object form still parses"), bOk);
	TestEqual(TEXT("No warnings"), Warnings.Num(), 0);
	TestTrue(TEXT("R ~= 0.4"), FMath::IsNearlyEqual(Result.R, 0.4f, 0.0001f));
	TestTrue(TEXT("G ~= 0.3"), FMath::IsNearlyEqual(Result.G, 0.3f, 0.0001f));
	TestTrue(TEXT("B ~= 0.2"), FMath::IsNearlyEqual(Result.B, 0.2f, 0.0001f));
	TestTrue(TEXT("A ~= 1.0"), FMath::IsNearlyEqual(Result.A, 1.0f, 0.0001f));

	return true;
}
