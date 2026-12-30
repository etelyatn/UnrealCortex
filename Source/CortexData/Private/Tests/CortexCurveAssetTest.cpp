// Issue 356: standalone curve assets - full key data read/write and explicit changed semantics.

#include "Misc/AutomationTest.h"

#include "CortexCommandRouter.h"
#include "CortexTestRetire.h"
#include "CortexDataCommandHandler.h"
#include "CortexTypes.h"
#include "Curves/CurveFloat.h"
#include "Curves/CurveLinearColor.h"
#include "Curves/CurveVector.h"
#include "Curves/RealCurve.h"
#include "Curves/RichCurve.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/CurveTable.h"
#include "Misc/Guid.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexCurveAssetTest
{
	struct FFixture
	{
		FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
		FString Dir = FString::Printf(TEXT("/Game/Temp/CortexIssue356Curve_%s"), *Suffix);
		TArray<UPackage*> Packages;

		~FFixture()
		{
			if (GEditor && GEditor->Trans)
			{
				GEditor->Trans->Reset(FText::FromString(TEXT("Retire issue 356 curve asset fixture")));
			}
			for (TObjectIterator<UObject> It; It; ++It)
			{
				UObject* Object = *It;
				if (Object && Object->IsAsset() && Object->GetOutermost()->GetName().StartsWith(Dir))
				{
					Object->GetOutermost()->ClearDirtyFlag();
					Object->ClearFlags(RF_Public | RF_Standalone);
					Object->MarkAsGarbage();
				}
			}
			for (UPackage* Package : Packages)
			{
				if (Package)
				{
					Package->ClearDirtyFlag();
					Package->MarkAsGarbage();
				}
			}
			CortexTest::CollectAllGarbage();
		}

		template <typename TCurve>
		TCurve* Create(const FString& Name)
		{
			UPackage* Package = CreatePackage(*FString::Printf(TEXT("%s/%s"), *Dir, *Name));
			Packages.Add(Package);
			return NewObject<TCurve>(Package, FName(*Name), RF_Public | RF_Standalone | RF_Transactional);
		}
	};

	void AddCurveKeys(FRichCurve& Curve)
	{
		FRichCurveKey UserKey;
		UserKey.Time = 0.0f;
		UserKey.Value = 1.0f;
		UserKey.ArriveTangent = -1.5f;
		UserKey.LeaveTangent = 2.5f;
		UserKey.ArriveTangentWeight = 0.25f;
		UserKey.LeaveTangentWeight = 0.75f;
		UserKey.InterpMode = RCIM_Cubic;
		UserKey.TangentMode = RCTM_User;
		UserKey.TangentWeightMode = RCTWM_WeightedBoth;

		FRichCurveKey LinearKey;
		LinearKey.Time = 1.0f;
		LinearKey.Value = 4.0f;
		LinearKey.InterpMode = RCIM_Linear;
		LinearKey.TangentMode = RCTM_None;

		Curve.SetKeys({ UserKey, LinearKey });
		Curve.SetDefaultValue(0.5f);
		Curve.PreInfinityExtrap = RCCE_Cycle;
		Curve.PostInfinityExtrap = RCCE_Linear;
	}

	TSharedPtr<FJsonObject> MakeKey(const double Time, const double Value, const TCHAR* TangentMode)
	{
		TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
		Key->SetNumberField(TEXT("time"), Time);
		Key->SetNumberField(TEXT("value"), Value);
		Key->SetStringField(TEXT("interp_mode"), TEXT("RCIM_Cubic"));
		Key->SetStringField(TEXT("tangent_mode"), TangentMode);
		Key->SetNumberField(TEXT("arrive_tangent"), -2.0);
		Key->SetNumberField(TEXT("leave_tangent"), 3.0);
		return Key;
	}

	const TSharedPtr<FJsonObject> FindCurve(const TSharedPtr<FJsonObject>& Data, const FString& Name)
	{
		const TArray<TSharedPtr<FJsonValue>>* Curves = nullptr;
		if (!Data.IsValid() || !Data->TryGetArrayField(TEXT("curves"), Curves) || Curves == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Curves)
		{
			const TSharedPtr<FJsonObject> Curve = Value->AsObject();
			if (Curve.IsValid() && Curve->GetStringField(TEXT("name")) == Name)
			{
				return Curve;
			}
		}
		return nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCurveAssetGetSetTest,
	"Cortex.Data.CurveAsset.GetSetRoundTrip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCurveAssetGetSetTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexCurveAssetTest;

	FFixture Fixture;
	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("data"), TEXT("Cortex Data"), TEXT("1.0.1"),
		MakeShared<FCortexDataCommandHandler>());

	UCurveFloat* FloatCurve = Fixture.Create<UCurveFloat>(TEXT("Curve_Float"));
	if (!TestNotNull(TEXT("float curve"), FloatCurve))
	{
		return false;
	}
	AddCurveKeys(FloatCurve->FloatCurve);

	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), FloatCurve->GetPathName());
	const FCortexCommandResult Read = Router.Execute(TEXT("data.get_curve"), GetParams);
	if (!TestTrue(*FString::Printf(TEXT("get_curve succeeds (%s: %s)"), *Read.ErrorCode, *Read.ErrorMessage), Read.bSuccess))
	{
		return false;
	}
	TestEqual(TEXT("curve type"), Read.Data->GetStringField(TEXT("curve_type")), FString(TEXT("float")));
	const TSharedPtr<FJsonObject> ReadCurve = FindCurve(Read.Data, TEXT("Float"));
	if (!TestNotNull(TEXT("float channel"), ReadCurve.Get()))
	{
		return false;
	}
	TestEqual(TEXT("default value"), ReadCurve->GetNumberField(TEXT("default_value")), 0.5);
	TestEqual(TEXT("pre extrapolation"), ReadCurve->GetStringField(TEXT("pre_infinity_extrap")), FString(TEXT("RCCE_Cycle")));
	TestEqual(TEXT("post extrapolation"), ReadCurve->GetStringField(TEXT("post_infinity_extrap")), FString(TEXT("RCCE_Linear")));
	TestEqual(TEXT("key count"), static_cast<int32>(ReadCurve->GetNumberField(TEXT("key_count"))), 2);

	const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
	if (!TestTrue(TEXT("keys"), ReadCurve->TryGetArrayField(TEXT("keys"), Keys) && Keys && Keys->Num() == 2))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> UserKey = (*Keys)[0]->AsObject();
	TestEqual(TEXT("user tangent mode"), UserKey->GetStringField(TEXT("tangent_mode")), FString(TEXT("RCTM_User")));
	TestEqual(TEXT("arrive tangent"), UserKey->GetNumberField(TEXT("arrive_tangent")), -1.5);
	TestEqual(TEXT("leave tangent"), UserKey->GetNumberField(TEXT("leave_tangent")), 2.5);
	TestEqual(TEXT("arrive weight"), UserKey->GetNumberField(TEXT("arrive_tangent_weight")), 0.25);
	TestEqual(TEXT("leave weight"), UserKey->GetNumberField(TEXT("leave_tangent_weight")), 0.75);

	TSharedPtr<FJsonObject> SetParams = MakeShared<FJsonObject>();
	SetParams->SetStringField(TEXT("asset_path"), FloatCurve->GetPathName());
	SetParams->SetStringField(TEXT("curve"), TEXT("Float"));
	SetParams->SetNumberField(TEXT("default_value"), 0.3);
	SetParams->SetStringField(TEXT("pre_infinity_extrap"), TEXT("RCCE_Oscillate"));
	SetParams->SetStringField(TEXT("post_infinity_extrap"), TEXT("RCCE_None"));
	SetParams->SetArrayField(TEXT("keys"), {
		MakeShared<FJsonValueObject>(MakeKey(0.1, 0.2, TEXT("RCTM_User"))),
		MakeShared<FJsonValueObject>(MakeKey(1.5, 6.0, TEXT("RCTM_Break")))
	});
	const FCortexCommandResult Set = Router.Execute(TEXT("data.set_curve_keys"), SetParams);
	if (!TestTrue(*FString::Printf(TEXT("set_curve_keys succeeds (%s: %s)"), *Set.ErrorCode, *Set.ErrorMessage), Set.bSuccess))
	{
		return false;
	}
	TestTrue(TEXT("changed"), Set.Data->GetBoolField(TEXT("changed")));
	TestEqual(TEXT("keys updated"), static_cast<int32>(Set.Data->GetNumberField(TEXT("key_count"))), 2);
	TestTrue(TEXT("package is dirty"), FloatCurve->GetOutermost()->IsDirty());
	TestEqual(TEXT("curve keys replaced"), FloatCurve->FloatCurve.GetNumKeys(), 2);
	TestEqual(TEXT("default applied"), FloatCurve->FloatCurve.GetDefaultValue(), static_cast<float>(0.3));
	TestTrue(TEXT("pre extrapolation applied"), FloatCurve->FloatCurve.PreInfinityExtrap == RCCE_Oscillate);
	TestTrue(TEXT("post extrapolation applied"), FloatCurve->FloatCurve.PostInfinityExtrap == RCCE_None);
	{
		const TArray<FRichCurveKey>& Written = FloatCurve->FloatCurve.GetConstRefOfKeys();
		TestEqual(TEXT("user tangent kept"), Written[0].LeaveTangent, 3.0f);
		TestEqual(TEXT("break tangent kept"), Written[1].ArriveTangent, -2.0f);
	}

	const bool bDirtyBefore = FloatCurve->GetOutermost()->IsDirty();
	const FCortexCommandResult Identical = Router.Execute(TEXT("data.set_curve_keys"), SetParams);
	if (TestTrue(TEXT("identical write succeeds"), Identical.bSuccess))
	{
		TestFalse(TEXT("identical write reports changed:false"), Identical.Data->GetBoolField(TEXT("changed")));
	}
	TestEqual(TEXT("identical write leaves the dirty flag unchanged"), FloatCurve->GetOutermost()->IsDirty(), bDirtyBefore);

	// Vector and color channels are addressable by name.
	UCurveVector* VectorCurve = Fixture.Create<UCurveVector>(TEXT("Curve_Vector"));
	UCurveLinearColor* ColorCurve = Fixture.Create<UCurveLinearColor>(TEXT("Curve_Color"));
	if (!TestNotNull(TEXT("vector curve"), VectorCurve) || !TestNotNull(TEXT("color curve"), ColorCurve))
	{
		return false;
	}
	AddCurveKeys(VectorCurve->FloatCurves[1]);
	AddCurveKeys(ColorCurve->FloatCurves[3]);

	TSharedPtr<FJsonObject> VectorParams = MakeShared<FJsonObject>();
	VectorParams->SetStringField(TEXT("asset_path"), VectorCurve->GetPathName());
	VectorParams->SetStringField(TEXT("curve"), TEXT("Y"));
	VectorParams->SetNumberField(TEXT("max_keys"), 1);
	const FCortexCommandResult VectorRead = Router.Execute(TEXT("data.get_curve"), VectorParams);
	if (TestTrue(TEXT("vector get_curve succeeds"), VectorRead.bSuccess))
	{
		const TSharedPtr<FJsonObject> YCurve = FindCurve(VectorRead.Data, TEXT("Y"));
		if (TestNotNull(TEXT("Y channel"), YCurve.Get()))
		{
			TestTrue(TEXT("channel max_keys truncates explicitly"), YCurve->GetBoolField(TEXT("keys_truncated")));
			TestEqual(TEXT("channel full count"), static_cast<int32>(YCurve->GetNumberField(TEXT("key_count"))), 2);
		}
	}

	TSharedPtr<FJsonObject> ColorParams = MakeShared<FJsonObject>();
	ColorParams->SetStringField(TEXT("asset_path"), ColorCurve->GetPathName());
	ColorParams->SetStringField(TEXT("curve"), TEXT("A"));
	const FCortexCommandResult ColorRead = Router.Execute(TEXT("data.get_curve"), ColorParams);
	TestTrue(TEXT("color A channel succeeds"), ColorRead.bSuccess);

	// A non-single-channel asset needs an explicit channel for writes.
	{
		TSharedPtr<FJsonObject> MissingChannel = MakeShared<FJsonObject>();
		MissingChannel->SetStringField(TEXT("asset_path"), VectorCurve->GetPathName());
		MissingChannel->SetArrayField(TEXT("keys"), {
			MakeShared<FJsonValueObject>(MakeKey(0.25, 1.25, TEXT("RCTM_User")))
		});
		const FCortexCommandResult Refused = Router.Execute(TEXT("data.set_curve_keys"), MissingChannel);
		TestFalse(TEXT("vector write without curve is refused"), Refused.bSuccess);
		TestEqual(TEXT("missing channel code"), Refused.ErrorCode, FString(CortexErrorCodes::InvalidField));
	}

	// A vector channel write replaces only that channel.
	{
		TSharedPtr<FJsonObject> VectorSet = MakeShared<FJsonObject>();
		VectorSet->SetStringField(TEXT("asset_path"), VectorCurve->GetPathName());
		VectorSet->SetStringField(TEXT("curve"), TEXT("Y"));
		VectorSet->SetArrayField(TEXT("keys"), {
			MakeShared<FJsonValueObject>(MakeKey(0.25, 1.25, TEXT("RCTM_User")))
		});
		const FCortexCommandResult Written = Router.Execute(TEXT("data.set_curve_keys"), VectorSet);
		if (TestTrue(*FString::Printf(TEXT("vector channel write succeeds (%s: %s)"),
			*Written.ErrorCode, *Written.ErrorMessage), Written.bSuccess))
		{
			TestTrue(TEXT("vector channel changed"), Written.Data->GetBoolField(TEXT("changed")));
			TestEqual(TEXT("Y channel replaced"), VectorCurve->FloatCurves[1].GetNumKeys(), 1);
			TestEqual(TEXT("X channel untouched"), VectorCurve->FloatCurves[0].GetNumKeys(), 0);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCurveAssetRefusalTest,
	"Cortex.Data.CurveAsset.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCurveAssetRefusalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexCurveAssetTest;

	FFixture Fixture;
	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("data"), TEXT("Cortex Data"), TEXT("1.0.1"),
		MakeShared<FCortexDataCommandHandler>());

	UCurveFloat* FloatCurve = Fixture.Create<UCurveFloat>(TEXT("Curve_Refuse"));
	if (!TestNotNull(TEXT("float curve"), FloatCurve))
	{
		return false;
	}
	AddCurveKeys(FloatCurve->FloatCurve);

	const TCHAR* Missing = TEXT("/Game/NoSuchPath/CortexIssue356_Curve.CortexIssue356_Curve");
	TSharedPtr<FJsonObject> MissingParams = MakeShared<FJsonObject>();
	MissingParams->SetStringField(TEXT("asset_path"), Missing);
	const FCortexCommandResult MissingResult = Router.Execute(TEXT("data.get_curve"), MissingParams);
	TestFalse(TEXT("missing curve refused"), MissingResult.bSuccess);
	TestEqual(TEXT("missing curve code"), MissingResult.ErrorCode, FString(CortexErrorCodes::AssetNotFound));

	UCurveTable* Table = Fixture.Create<UCurveTable>(TEXT("NotACurve"));
	TSharedPtr<FJsonObject> WrongClassParams = MakeShared<FJsonObject>();
	WrongClassParams->SetStringField(TEXT("asset_path"), Table->GetPathName());
	const FCortexCommandResult WrongClass = Router.Execute(TEXT("data.get_curve"), WrongClassParams);
	TestFalse(TEXT("non-curve asset refused"), WrongClass.bSuccess);
	TestEqual(TEXT("non-curve asset code"), WrongClass.ErrorCode, FString(CortexErrorCodes::InvalidValue));

	TSharedPtr<FJsonObject> UnknownChannelParams = MakeShared<FJsonObject>();
	UnknownChannelParams->SetStringField(TEXT("asset_path"), FloatCurve->GetPathName());
	UnknownChannelParams->SetStringField(TEXT("curve"), TEXT("Y"));
	const FCortexCommandResult UnknownChannel = Router.Execute(TEXT("data.get_curve"), UnknownChannelParams);
	TestFalse(TEXT("unknown float channel refused"), UnknownChannel.bSuccess);
	TestEqual(TEXT("unknown channel code"), UnknownChannel.ErrorCode, FString(CortexErrorCodes::InvalidField));

	TSharedPtr<FJsonObject> DuplicateParams = MakeShared<FJsonObject>();
	DuplicateParams->SetStringField(TEXT("asset_path"), FloatCurve->GetPathName());
	DuplicateParams->SetArrayField(TEXT("keys"), {
		MakeShared<FJsonValueObject>(MakeKey(0.0, 1.0, TEXT("RCTM_User"))),
		MakeShared<FJsonValueObject>(MakeKey(0.0, 2.0, TEXT("RCTM_User")))
	});
	const FCortexCommandResult Duplicate = Router.Execute(TEXT("data.set_curve_keys"), DuplicateParams);
	TestFalse(TEXT("duplicate times refused"), Duplicate.bSuccess);
	TestEqual(TEXT("duplicate times code"), Duplicate.ErrorCode, FString(CortexErrorCodes::InvalidField));

	// A package outside the writable mounted roots cannot be a write target.
	UPackage* EnginePackage = CreatePackage(TEXT("/Engine/CortexIssue356/Curve_ReadOnly"));
	UCurveFloat* EngineCurve = NewObject<UCurveFloat>(EnginePackage, TEXT("Curve_ReadOnly"), RF_Public | RF_Standalone);
	Fixture.Packages.Add(EnginePackage);
	TSharedPtr<FJsonObject> ReadOnlyParams = MakeShared<FJsonObject>();
	ReadOnlyParams->SetStringField(TEXT("asset_path"), EngineCurve->GetPathName());
	ReadOnlyParams->SetArrayField(TEXT("keys"), { MakeShared<FJsonValueObject>(MakeKey(0.0, 1.0, TEXT("RCTM_User"))) });
	const FCortexCommandResult ReadOnly = Router.Execute(TEXT("data.set_curve_keys"), ReadOnlyParams);
	TestFalse(TEXT("read-only root refused"), ReadOnly.bSuccess);
	TestEqual(TEXT("read-only root code"), ReadOnly.ErrorCode, FString(CortexErrorCodes::InvalidField));
	return true;
}

#endif
