#include "Misc/AutomationTest.h"
#include "CortexRichCurveJson.h"
#include "Curves/RealCurve.h"
#include "Curves/RichCurve.h"

#include <limits>

namespace CortexRichCurveJsonTest
{
	FCortexRichCurveData MakeFullCurve()
	{
		FCortexRichCurveData Curve;
		Curve.bHasDefaultValue = true;
		Curve.DefaultValue = 0.25;
		Curve.bHasPreInfinityExtrap = true;
		Curve.PreInfinityExtrap = RCCE_Cycle;
		Curve.bHasPostInfinityExtrap = true;
		Curve.PostInfinityExtrap = RCCE_Linear;

		FCortexRichCurveKey UserKey;
		UserKey.Time = 0.0;
		UserKey.Value = 1.0;
		UserKey.ArriveTangent = -1.5;
		UserKey.LeaveTangent = 2.5;
		UserKey.ArriveTangentWeight = 0.25;
		UserKey.LeaveTangentWeight = 0.75;
		UserKey.InterpMode = RCIM_Cubic;
		UserKey.TangentMode = RCTM_User;
		UserKey.TangentWeightMode = RCTWM_WeightedBoth;
		Curve.Keys.Add(UserKey);

		FCortexRichCurveKey BreakKey;
		BreakKey.Time = 1.0;
		BreakKey.Value = 4.0;
		BreakKey.ArriveTangent = -3.0;
		BreakKey.LeaveTangent = 3.0;
		BreakKey.InterpMode = RCIM_Cubic;
		BreakKey.TangentMode = RCTM_Break;
		Curve.Keys.Add(BreakKey);

		FCortexRichCurveKey AutoKey;
		AutoKey.Time = 2.0;
		AutoKey.Value = 0.0;
		AutoKey.InterpMode = RCIM_Cubic;
		AutoKey.TangentMode = RCTM_Auto;
		Curve.Keys.Add(AutoKey);

		return Curve;
	}

	TSharedPtr<FJsonObject> MakeKey(double Time, double Value)
	{
		TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
		Key->SetNumberField(TEXT("time"), Time);
		Key->SetNumberField(TEXT("value"), Value);
		return Key;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexRichCurveJsonRoundTripTest,
	"Cortex.Core.CurveJson.RoundTrip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexRichCurveJsonRoundTripTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexRichCurveJsonTest;

	const FCortexRichCurveData Original = MakeFullCurve();
	const TSharedPtr<FJsonObject> Object = CortexRichCurveJson::SerializeCurve(Original, TEXT("Float"));
	if (!TestNotNull(TEXT("Serialized curve"), Object.Get()))
	{
		return false;
	}

	TestEqual(TEXT("name"), Object->GetStringField(TEXT("name")), FString(TEXT("Float")));
	TestEqual(TEXT("default value"), Object->GetNumberField(TEXT("default_value")), 0.25);
	TestEqual(TEXT("pre extrapolation"), Object->GetStringField(TEXT("pre_infinity_extrap")), FString(TEXT("RCCE_Cycle")));
	TestEqual(TEXT("post extrapolation"), Object->GetStringField(TEXT("post_infinity_extrap")), FString(TEXT("RCCE_Linear")));
	TestEqual(TEXT("key count"), static_cast<int32>(Object->GetNumberField(TEXT("key_count"))), 3);

	const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
	if (!TestTrue(TEXT("keys array"), Object->TryGetArrayField(TEXT("keys"), Keys) && Keys && Keys->Num() == 3))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> FirstKey = (*Keys)[0]->AsObject();
	TestEqual(TEXT("interp mode"), FirstKey->GetStringField(TEXT("interp_mode")), FString(TEXT("RCIM_Cubic")));
	TestEqual(TEXT("tangent mode"), FirstKey->GetStringField(TEXT("tangent_mode")), FString(TEXT("RCTM_User")));
	TestEqual(TEXT("tangent weight mode"), FirstKey->GetStringField(TEXT("tangent_weight_mode")), FString(TEXT("RCTWM_WeightedBoth")));
	TestEqual(TEXT("arrive tangent"), FirstKey->GetNumberField(TEXT("arrive_tangent")), -1.5);
	TestEqual(TEXT("leave tangent"), FirstKey->GetNumberField(TEXT("leave_tangent")), 2.5);
	TestEqual(TEXT("arrive weight"), FirstKey->GetNumberField(TEXT("arrive_tangent_weight")), 0.25);
	TestEqual(TEXT("leave weight"), FirstKey->GetNumberField(TEXT("leave_tangent_weight")), 0.75);

	FCortexRichCurveData Parsed;
	FString Error;
	TestTrue(TEXT("ParseCurve succeeds"), CortexRichCurveJson::ParseCurve(Object, Parsed, Error));
	TestTrue(*FString::Printf(TEXT("Round-trip preserves every field (%s)"), *Error),
		CortexRichCurveJson::CurvesEqual(Original, Parsed));

	// Display-name aliases are accepted per field even when the same word exists in another enum.
	TestTrue(TEXT("Interp display alias"), CortexRichCurveJson::ParseInterpMode(TEXT("cubic"), Parsed.Keys[0].InterpMode, Error));
	TestEqual(TEXT("Interp display alias value"), Parsed.Keys[0].InterpMode, static_cast<int32>(RCIM_Cubic));
	TestTrue(TEXT("Extrapolation display alias"), CortexRichCurveJson::ParseExtrapolation(TEXT("Constant"), Parsed.PreInfinityExtrap, Error));
	TestEqual(TEXT("Extrapolation display alias value"), Parsed.PreInfinityExtrap, static_cast<int32>(RCCE_Constant));
	TestTrue(TEXT("Tangent display alias"), CortexRichCurveJson::ParseTangentMode(TEXT("Smart Auto"), Parsed.Keys[0].TangentMode, Error));
	TestEqual(TEXT("Tangent display alias value"), Parsed.Keys[0].TangentMode, static_cast<int32>(RCTM_SmartAuto));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexRichCurveJsonRejectsBadKeysTest,
	"Cortex.Core.CurveJson.RejectsBadKeys",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexRichCurveJsonRejectsBadKeysTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexRichCurveJsonTest;

	FString Error;
	TArray<FCortexRichCurveKey> Parsed;

	// Duplicate time.
	{
		TArray<TSharedPtr<FJsonValue>> Values = {
			MakeShared<FJsonValueObject>(MakeKey(0.0, 1.0)),
			MakeShared<FJsonValueObject>(MakeKey(0.0, 2.0))
		};
		TestFalse(TEXT("Duplicate time is refused"),
			CortexRichCurveJson::ParseKeys(Values, Parsed, RCIM_Cubic, true, Error));
		TestTrue(TEXT("Duplicate error names the key"), Error.Contains(TEXT("keys[1]")));
	}

	// Unsorted time when the writer requires sorted input.
	{
		TArray<TSharedPtr<FJsonValue>> Values = {
			MakeShared<FJsonValueObject>(MakeKey(1.0, 1.0)),
			MakeShared<FJsonValueObject>(MakeKey(0.0, 2.0))
		};
		TestFalse(TEXT("Unsorted time is refused"),
			CortexRichCurveJson::ParseKeys(Values, Parsed, RCIM_Cubic, true, Error));
	}

	// Non-finite value.
	{
		TSharedPtr<FJsonObject> Bad = MakeKey(0.0, 1.0);
		Bad->SetNumberField(TEXT("value"), std::numeric_limits<double>::quiet_NaN());
		TArray<TSharedPtr<FJsonValue>> Values = { MakeShared<FJsonValueObject>(Bad) };
		TestFalse(TEXT("NaN value is refused"),
			CortexRichCurveJson::ParseKeys(Values, Parsed, RCIM_Cubic, true, Error));
		TestTrue(TEXT("NaN error names the value field"), Error.Contains(TEXT("value")));
	}

	// Missing required value.
	{
		TSharedPtr<FJsonObject> Bad = MakeShared<FJsonObject>();
		Bad->SetNumberField(TEXT("time"), 0.0);
		TArray<TSharedPtr<FJsonValue>> Values = { MakeShared<FJsonValueObject>(Bad) };
		TestFalse(TEXT("Missing value is refused"),
			CortexRichCurveJson::ParseKeys(Values, Parsed, RCIM_Cubic, true, Error));
	}

	// Unknown enum alias.
	{
		TSharedPtr<FJsonObject> Bad = MakeKey(0.0, 1.0);
		Bad->SetStringField(TEXT("interp_mode"), TEXT("Spline"));
		TArray<TSharedPtr<FJsonValue>> Values = { MakeShared<FJsonValueObject>(Bad) };
		TestFalse(TEXT("Unknown interp mode is refused"),
			CortexRichCurveJson::ParseKeys(Values, Parsed, RCIM_Cubic, true, Error));
		TestTrue(TEXT("Unknown enum error names the mode"), Error.Contains(TEXT("interp_mode")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexRichCurveJsonTruncationTest,
	"Cortex.Core.CurveJson.ExplicitTruncation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexRichCurveJsonTruncationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexRichCurveJsonTest;

	const TSharedPtr<FJsonObject> Object = CortexRichCurveJson::SerializeCurve(MakeFullCurve(), TEXT("Float"), 1);
	if (!TestNotNull(TEXT("Serialized curve"), Object.Get()))
	{
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
	TestTrue(TEXT("Only the requested keys are emitted"), Object->TryGetArrayField(TEXT("keys"), Keys) && Keys && Keys->Num() == 1);
	TestEqual(TEXT("Full key count"), static_cast<int32>(Object->GetNumberField(TEXT("key_count"))), 3);
	TestEqual(TEXT("Returned keys"), static_cast<int32>(Object->GetNumberField(TEXT("returned_keys"))), 1);
	TestTrue(TEXT("Truncation flag"), Object->GetBoolField(TEXT("keys_truncated")));
	return true;
}
