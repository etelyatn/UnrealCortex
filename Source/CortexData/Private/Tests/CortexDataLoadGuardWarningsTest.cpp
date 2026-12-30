#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexTestRetire.h"
#include "CortexDataCommandHandler.h"
#include "Curves/CurveFloat.h"
#include "Misc/Guid.h"
#include "Misc/OutputDevice.h"
#include "UObject/Package.h"

namespace
{
	class FCortexSkipPackageWarningCapture final : public FOutputDevice
	{
	public:
		int32 SkipPackageWarnings = 0;

		virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override
		{
			(void)Category;

			if (Verbosity != ELogVerbosity::Warning || V == nullptr)
			{
				return;
			}

			const FString Message(V);
			if (Message.Contains(TEXT("SkipPackage")))
			{
				++SkipPackageWarnings;
			}
		}
	};

	FCortexCommandRouter CreateDataRouter()
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(
			TEXT("data"),
			TEXT("Cortex Data"),
			TEXT("1.0.1"),
			MakeShared<FCortexDataCommandHandler>());
		return Router;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexDataAssetMissingNoSkipPackageWarningTest,
	"Cortex.Data.Guards.DataAssetMissing.NoSkipPackageWarning",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexDataAssetMissingNoSkipPackageWarningTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexCommandRouter Router = CreateDataRouter();

	FCortexSkipPackageWarningCapture Capture;
	GLog->AddOutputDevice(&Capture);

	TSharedPtr<FJsonObject> ParamsObject = MakeShared<FJsonObject>();
	ParamsObject->SetStringField(
		TEXT("asset_path"),
		TEXT("/Game/NoSuchPath/DA_DoesNotExist.DA_DoesNotExist"));
	const FCortexCommandResult Result = Router.Execute(TEXT("data.get_data_asset"), ParamsObject);

	GLog->RemoveOutputDevice(&Capture);

	TestFalse(TEXT("get_data_asset should fail for missing asset"), Result.bSuccess);
	TestEqual(TEXT("Error should be ASSET_NOT_FOUND"), Result.ErrorCode, CortexErrorCodes::AssetNotFound);
	TestEqual(TEXT("Missing data asset should not emit SkipPackage warnings"), Capture.SkipPackageWarnings, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCurveTableMissingNoSkipPackageWarningTest,
	"Cortex.Data.Guards.CurveTableMissing.NoSkipPackageWarning",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCurveTableMissingNoSkipPackageWarningTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexCommandRouter Router = CreateDataRouter();

	FCortexSkipPackageWarningCapture Capture;
	GLog->AddOutputDevice(&Capture);

	TSharedPtr<FJsonObject> ParamsObject = MakeShared<FJsonObject>();
	ParamsObject->SetStringField(
		TEXT("table_path"),
		TEXT("/Game/NoSuchPath/CT_DoesNotExist.CT_DoesNotExist"));
	const FCortexCommandResult Result = Router.Execute(TEXT("data.get_curve_table"), ParamsObject);

	GLog->RemoveOutputDevice(&Capture);

	TestFalse(TEXT("get_curve_table should fail for missing table"), Result.bSuccess);
	TestEqual(TEXT("Error should be TABLE_NOT_FOUND"), Result.ErrorCode, CortexErrorCodes::TableNotFound);
	TestEqual(TEXT("Missing curve table should not emit SkipPackage warnings"), Capture.SkipPackageWarnings, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStringTableMissingNoSkipPackageWarningTest,
	"Cortex.Data.Guards.StringTableMissing.NoSkipPackageWarning",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStringTableMissingNoSkipPackageWarningTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexCommandRouter Router = CreateDataRouter();

	FCortexSkipPackageWarningCapture Capture;
	GLog->AddOutputDevice(&Capture);

	TSharedPtr<FJsonObject> ParamsObject = MakeShared<FJsonObject>();
	ParamsObject->SetStringField(
		TEXT("string_table_path"),
		TEXT("/Game/NoSuchPath/ST_DoesNotExist.ST_DoesNotExist"));
	const FCortexCommandResult Result = Router.Execute(TEXT("data.get_translations"), ParamsObject);

	GLog->RemoveOutputDevice(&Capture);

	TestFalse(TEXT("get_translations should fail for missing string table"), Result.bSuccess);
	TestEqual(TEXT("Error should be ASSET_NOT_FOUND"), Result.ErrorCode, CortexErrorCodes::AssetNotFound);
	TestEqual(TEXT("Missing string table should not emit SkipPackage warnings"), Capture.SkipPackageWarnings, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCurveAssetMissingNoSkipPackageWarningTest,
	"Cortex.Data.Guards.CurveAssetMissing.NoSkipPackageWarning",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCurveAssetMissingNoSkipPackageWarningTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexCommandRouter Router = CreateDataRouter();

	FCortexSkipPackageWarningCapture Capture;
	GLog->AddOutputDevice(&Capture);

	TSharedPtr<FJsonObject> ParamsObject = MakeShared<FJsonObject>();
	ParamsObject->SetStringField(
		TEXT("asset_path"),
		TEXT("/Game/NoSuchPath/Curve_DoesNotExist.Curve_DoesNotExist"));
	const FCortexCommandResult Result = Router.Execute(TEXT("data.get_curve"), ParamsObject);

	GLog->RemoveOutputDevice(&Capture);

	TestFalse(TEXT("get_curve should fail for a missing asset"), Result.bSuccess);
	TestEqual(TEXT("Error should be ASSET_NOT_FOUND"), Result.ErrorCode, CortexErrorCodes::AssetNotFound);
	TestEqual(TEXT("Missing curve asset should not emit SkipPackage warnings"), Capture.SkipPackageWarnings, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCurveAssetWrongObjectNoSkipPackageWarningTest,
	"Cortex.Data.Guards.CurveAssetWrongObject.NoSkipPackageWarning",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCurveAssetWrongObjectNoSkipPackageWarningTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString PackageName = FString::Printf(TEXT("/Game/Temp/CortexCurveGuard_%s"), *Suffix);
	UPackage* Package = CreatePackage(*PackageName);
	UCurveFloat* Curve = NewObject<UCurveFloat>(Package, TEXT("Curve_Real"), RF_Public | RF_Standalone);
	if (!TestNotNull(TEXT("curve asset"), Curve))
	{
		return false;
	}

	FCortexCommandRouter Router = CreateDataRouter();
	FCortexSkipPackageWarningCapture Capture;
	GLog->AddOutputDevice(&Capture);

	TSharedPtr<FJsonObject> ParamsObject = MakeShared<FJsonObject>();
	ParamsObject->SetStringField(TEXT("asset_path"), FString::Printf(TEXT("%s.Curve_Missing"), *PackageName));
	const FCortexCommandResult Result = Router.Execute(TEXT("data.get_curve"), ParamsObject);

	GLog->RemoveOutputDevice(&Capture);

	TestFalse(TEXT("a wrong object name is refused"), Result.bSuccess);
	TestEqual(TEXT("Wrong object error is ASSET_NOT_FOUND"), Result.ErrorCode, CortexErrorCodes::AssetNotFound);
	TestEqual(TEXT("Wrong object name should not emit SkipPackage warnings"), Capture.SkipPackageWarnings, 0);

	Curve->GetOutermost()->ClearDirtyFlag();
	Curve->ClearFlags(RF_Public | RF_Standalone);
	Curve->MarkAsGarbage();
	Package->MarkAsGarbage();
	CortexTest::CollectAllGarbage();
	return true;
}
