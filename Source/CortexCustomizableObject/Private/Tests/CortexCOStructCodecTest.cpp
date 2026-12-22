#include "Misc/AutomationTest.h"

#include "Dom/JsonObject.h"
#include "Operations/CortexCOStructCodec.h"
#include "StructUtils/InstancedStruct.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOStructCodecTest,
	"Cortex.CustomizableObject.Parameters.InstancedStructCodec",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOStructCodecTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FInstancedStruct Seed;
	Seed.InitializeAs<FLinearColor>(0.1f, 0.2f, 0.3f, 1.0f);

	// Read: the struct's fields as a JSON object.
	TSharedPtr<FJsonValue> Json;
	if (!TestTrue(TEXT("a valid struct converts to JSON"), CortexCO::InstancedStructToJson(Seed, Json)))
	{
		return false;
	}
	const TSharedPtr<FJsonObject>* Fields = nullptr;
	if (!TestTrue(TEXT("the JSON is an object"), Json->TryGetObject(Fields) && Fields != nullptr))
	{
		return false;
	}
	TestTrue(TEXT("fields are named after the struct properties"),
		(*Fields)->HasField(TEXT("r")) && (*Fields)->HasField(TEXT("g")) && (*Fields)->HasField(TEXT("b")) && (*Fields)->HasField(TEXT("a")));
	TestFalse(TEXT("an empty InstancedStruct has no JSON form"), CortexCO::InstancedStructToJson(FInstancedStruct(), Json));

	// Write: omitted fields keep the seed's values and the type stays the seed's.
	TSharedRef<FJsonObject> Patch = MakeShared<FJsonObject>();
	Patch->SetNumberField(TEXT("g"), 0.9);
	FInstancedStruct Parsed;
	FString Reason;
	if (TestTrue(TEXT("a partial object parses over the seed"),
		CortexCO::ParseInstancedStructJson(Seed, MakeShared<FJsonValueObject>(Patch), Parsed, Reason)))
	{
		const FLinearColor* Color = Parsed.GetPtr<FLinearColor>();
		if (TestNotNull(TEXT("the parsed value keeps the seed type"), Color))
		{
			TestTrue(TEXT("g is written and r/b/a keep the seed"),
				FMath::IsNearlyEqual(Color->G, 0.9f, 1e-4f) && FMath::IsNearlyEqual(Color->R, 0.1f, 1e-4f)
				&& FMath::IsNearlyEqual(Color->B, 0.3f, 1e-4f) && FMath::IsNearlyEqual(Color->A, 1.0f, 1e-4f));
		}
		TestFalse(TEXT("the parsed value differs from the seed"), CortexCO::InstancedStructEquals(Seed, Parsed));
		FInstancedStruct Copy = Parsed;
		TestTrue(TEXT("a copy equals its source"), CortexCO::InstancedStructEquals(Parsed, Copy));
	}

	// Refusals carry a reason and never produce a value.
	TSharedRef<FJsonObject> Unknown = MakeShared<FJsonObject>();
	Unknown->SetNumberField(TEXT("magenta"), 1.0);
	FInstancedStruct Refused;
	TestFalse(TEXT("an unknown key is refused"),
		CortexCO::ParseInstancedStructJson(Seed, MakeShared<FJsonValueObject>(Unknown), Refused, Reason));
	TestTrue(TEXT("the reason names the unknown field"), Reason.Contains(TEXT("magenta")));
	TestFalse(TEXT("a refused parse yields no value"), Refused.IsValid());
	TestFalse(TEXT("a non-object is refused"),
		CortexCO::ParseInstancedStructJson(Seed, MakeShared<FJsonValueNumber>(1.0), Refused, Reason));
	TestFalse(TEXT("a missing value is refused"), CortexCO::ParseInstancedStructJson(Seed, nullptr, Refused, Reason));
	TestFalse(TEXT("an empty seed is refused"),
		CortexCO::ParseInstancedStructJson(FInstancedStruct(), MakeShared<FJsonValueObject>(Patch), Refused, Reason));

	// The engine's JSON converter logs while importing the mismatched value; that log is the expected side effect.
	AddExpectedError(TEXT("used as a"), EAutomationExpectedErrorFlags::Contains, 1);
	TSharedRef<FJsonObject> WrongType = MakeShared<FJsonObject>();
	WrongType->SetObjectField(TEXT("r"), MakeShared<FJsonObject>());
	TestFalse(TEXT("a value of the wrong type is refused"),
		CortexCO::ParseInstancedStructJson(Seed, MakeShared<FJsonValueObject>(WrongType), Refused, Reason));
	TestFalse(TEXT("the wrong-type parse yields no value"), Refused.IsValid());
	TSharedRef<FJsonObject> TextNumber = MakeShared<FJsonObject>();
	TextNumber->SetStringField(TEXT("g"), TEXT("0.5"));
	TestFalse(TEXT("a number given as text is refused"),
		CortexCO::ParseInstancedStructJson(Seed, MakeShared<FJsonValueObject>(TextNumber), Refused, Reason));

	// An integer field must not be silently truncated, even when the value is large.
	FInstancedStruct PointSeed;
	PointSeed.InitializeAs<FIntPoint>(1, 2);
	TSharedRef<FJsonObject> Fraction = MakeShared<FJsonObject>();
	Fraction->SetNumberField(TEXT("x"), 20000.5);
	FInstancedStruct PointResult;
	TestFalse(TEXT("a fractional value for an integer field is refused"),
		CortexCO::ParseInstancedStructJson(PointSeed, MakeShared<FJsonValueObject>(Fraction), PointResult, Reason));
	TSharedRef<FJsonObject> Whole = MakeShared<FJsonObject>();
	Whole->SetNumberField(TEXT("x"), 20001);
	if (TestTrue(TEXT("a whole value for an integer field is accepted"),
		CortexCO::ParseInstancedStructJson(PointSeed, MakeShared<FJsonValueObject>(Whole), PointResult, Reason)))
	{
		const FIntPoint* Point = PointResult.GetPtr<FIntPoint>();
		TestTrue(TEXT("the integer is stored exactly"), Point != nullptr && Point->X == 20001 && Point->Y == 2);
	}

	// A float field holds a large whole number within single precision.
	TSharedRef<FJsonObject> Large = MakeShared<FJsonObject>();
	Large->SetNumberField(TEXT("r"), 123456789.0);
	FInstancedStruct LargeResult;
	TestTrue(TEXT("a large whole value for a float field is accepted at single precision"),
		CortexCO::ParseInstancedStructJson(Seed, MakeShared<FJsonValueObject>(Large), LargeResult, Reason));

	// Different struct types never compare equal.
	FInstancedStruct Other;
	Other.InitializeAs<FVector>(1.0, 2.0, 3.0);
	TestFalse(TEXT("different struct types are not equal"), CortexCO::InstancedStructEquals(Seed, Other));
	return true;
}
