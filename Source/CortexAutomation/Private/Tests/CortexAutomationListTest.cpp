#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "CortexAutomationCommandHandler.h"
#include "CortexAutomationErrorCodes.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace CortexAutomationListTests
{
	FCortexCommandResult RunCommand(
		FCortexCommandRouter& Router,
		const TCHAR* Command,
		const TSharedPtr<FJsonObject>& Params)
	{
		return Router.Execute(FString::Printf(TEXT("automation.%s"), Command), Params);
	}

	const TArray<TSharedPtr<FJsonValue>>* ReadTests(const FCortexCommandResult& Result)
	{
		const TArray<TSharedPtr<FJsonValue>>* Tests = nullptr;
		if (!Result.bSuccess || !Result.Data.IsValid()
			|| !Result.Data->TryGetArrayField(TEXT("tests"), Tests))
		{
			return nullptr;
		}
		return Tests;
	}

	TSharedPtr<FJsonObject> MakeListParams(const FString& Prefix, const FString& Contains, int32 Limit, const FString& Cursor)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		if (!Prefix.IsEmpty())
		{
			Params->SetStringField(TEXT("prefix"), Prefix);
		}
		if (!Contains.IsEmpty())
		{
			Params->SetStringField(TEXT("contains"), Contains);
		}
		if (Limit > 0)
		{
			Params->SetNumberField(TEXT("limit"), Limit);
		}
		if (!Cursor.IsEmpty())
		{
			Params->SetStringField(TEXT("cursor"), Cursor);
		}
		return Params;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAutomationListRealFrameworkTest,
	"Cortex.Automation.List.RealFrameworkPages",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAutomationListRealFrameworkTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("automation"), TEXT("Cortex Automation"), TEXT("1.0.0"),
		MakeShared<FCortexAutomationCommandHandler>());

	const FCortexCommandResult PageOne = CortexAutomationListTests::RunCommand(
		Router, TEXT("list_tests"),
		CortexAutomationListTests::MakeListParams(TEXT("Cortex.Automation.Fixture"), TEXT(""), 1, TEXT("")));
	TestTrue(TEXT("first page succeeds"), PageOne.bSuccess);
	if (!PageOne.bSuccess || !PageOne.Data.IsValid())
	{
		return false;
	}
	const int32 Total = static_cast<int32>(PageOne.Data->GetNumberField(TEXT("total")));
	TestTrue(TEXT("fixture prefix matches at least two tests"), Total >= 2);
	TestEqual(TEXT("first page returns one row"), static_cast<int32>(PageOne.Data->GetNumberField(TEXT("returned_count"))), 1);
	TestTrue(TEXT("first page has more"), PageOne.Data->GetBoolField(TEXT("has_more")));
	FString NextCursor;
	TestTrue(TEXT("first page has next cursor"), PageOne.Data->TryGetStringField(TEXT("next_cursor"), NextCursor));
	const TArray<TSharedPtr<FJsonValue>>* PageOneTests = CortexAutomationListTests::ReadTests(PageOne);
	if (!TestNotNull(TEXT("first page tests array"), PageOneTests) || !TestTrue(TEXT("first page one row"), PageOneTests->Num() == 1))
	{
		return false;
	}
	const TSharedPtr<FJsonObject>* FirstRow = nullptr;
	TestTrue(TEXT("first row object"), (*PageOneTests)[0]->TryGetObject(FirstRow) && FirstRow != nullptr);
	FString FirstName;
	if (FirstRow != nullptr)
	{
		(*FirstRow)->TryGetStringField(TEXT("full_name"), FirstName);
	}
	TestTrue(TEXT("first page row is AlphaFast"), FirstName == TEXT("Cortex.Automation.Fixture.AlphaFast"));
	if (FirstRow != nullptr)
	{
		const TArray<TSharedPtr<FJsonValue>>* Flags = nullptr;
		TestTrue(TEXT("flags array present"), (*FirstRow)->TryGetArrayField(TEXT("flags"), Flags) && Flags != nullptr);
		if (Flags != nullptr)
		{
			bool bHasEditorContext = false;
			bool bHasEngineFilter = false;
			for (const TSharedPtr<FJsonValue>& Flag : *Flags)
			{
				FString Name;
				if (Flag.IsValid() && Flag->TryGetString(Name))
				{
					bHasEditorContext |= Name == TEXT("EditorContext");
					bHasEngineFilter |= Name == TEXT("EngineFilter");
				}
			}
			TestTrue(TEXT("flags include EditorContext"), bHasEditorContext);
			TestTrue(TEXT("flags include EngineFilter"), bHasEngineFilter);
		}
		TestTrue(TEXT("row enabled"), (*FirstRow)->GetBoolField(TEXT("enabled")));
	}

	const FCortexCommandResult PageTwo = CortexAutomationListTests::RunCommand(
		Router, TEXT("list_tests"),
		CortexAutomationListTests::MakeListParams(TEXT("Cortex.Automation.Fixture"), TEXT(""), 1, NextCursor));
	TestTrue(TEXT("second page succeeds"), PageTwo.bSuccess);
	if (!PageTwo.bSuccess || !PageTwo.Data.IsValid())
	{
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* PageTwoTests = CortexAutomationListTests::ReadTests(PageTwo);
	if (!TestNotNull(TEXT("second page tests array"), PageTwoTests) || !TestTrue(TEXT("second page one row"), PageTwoTests->Num() == 1))
	{
		return false;
	}
	const TSharedPtr<FJsonObject>* SecondRow = nullptr;
	TestTrue(TEXT("second row object"), (*PageTwoTests)[0]->TryGetObject(SecondRow) && SecondRow != nullptr);
	FString SecondName;
	if (SecondRow != nullptr)
	{
		(*SecondRow)->TryGetStringField(TEXT("full_name"), SecondName);
	}
	TestTrue(TEXT("second page row differs from the first"), SecondName != FirstName);
	TestEqual(TEXT("second page total is stable"), static_cast<int32>(PageTwo.Data->GetNumberField(TEXT("total"))), Total);

	const FCortexCommandResult ContainsOnly = CortexAutomationListTests::RunCommand(
		Router, TEXT("list_tests"),
		CortexAutomationListTests::MakeListParams(TEXT("Cortex.Automation.Fixture"), TEXT("Bravo"), 50, TEXT("")));
	TestTrue(TEXT("prefix+contains succeeds"), ContainsOnly.bSuccess);
	if (ContainsOnly.bSuccess && ContainsOnly.Data.IsValid())
	{
		TestEqual(TEXT("prefix+contains matches only BravoDelay"),
			static_cast<int32>(ContainsOnly.Data->GetNumberField(TEXT("total"))), 1);
	}

	TSharedPtr<FJsonObject> BadCursor = CortexAutomationListTests::MakeListParams(TEXT("Cortex.Automation.Fixture"), TEXT(""), 10, TEXT("nope"));
	const FCortexCommandResult BadCursorResult = CortexAutomationListTests::RunCommand(Router, TEXT("list_tests"), BadCursor);
	TestFalse(TEXT("malformed cursor fails"), BadCursorResult.bSuccess);
	TestEqual(TEXT("malformed cursor code"), BadCursorResult.ErrorCode, CortexAutomationErrorCodes::InvalidCursor);

	BadCursor->SetStringField(TEXT("cursor"), TEXT("999"));
	const FCortexCommandResult BigCursorResult = CortexAutomationListTests::RunCommand(Router, TEXT("list_tests"), BadCursor);
	TestFalse(TEXT("out-of-range cursor fails"), BigCursorResult.bSuccess);
	TestEqual(TEXT("out-of-range cursor code"), BigCursorResult.ErrorCode, CortexAutomationErrorCodes::InvalidCursor);

	TSharedPtr<FJsonObject> BadLimit = MakeShared<FJsonObject>();
	BadLimit->SetNumberField(TEXT("limit"), 0);
	const FCortexCommandResult BadLimitResult = CortexAutomationListTests::RunCommand(Router, TEXT("list_tests"), BadLimit);
	TestFalse(TEXT("limit 0 fails"), BadLimitResult.bSuccess);
	TestEqual(TEXT("limit 0 code"), BadLimitResult.ErrorCode, CortexErrorCodes::InvalidField);

	BadLimit->SetNumberField(TEXT("limit"), 201);
	const FCortexCommandResult BigLimitResult = CortexAutomationListTests::RunCommand(Router, TEXT("list_tests"), BadLimit);
	TestFalse(TEXT("limit 201 fails"), BigLimitResult.bSuccess);
	TestEqual(TEXT("limit 201 code"), BigLimitResult.ErrorCode, CortexErrorCodes::InvalidField);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAutomationBackendBusyRefusalTest,
	"Cortex.Automation.Backend.BusyRefusalUnderRunner",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAutomationBackendBusyRefusalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("automation"), TEXT("Cortex Automation"), TEXT("1.0.0"),
		MakeShared<FCortexAutomationCommandHandler>());

	TSharedPtr<FJsonObject> Filters = MakeShared<FJsonObject>();
	TArray<TSharedPtr<FJsonValue>> FilterValues;
	FilterValues.Add(MakeShared<FJsonValueString>(TEXT("Cortex.Automation.Fixture.AlphaFast")));
	Filters->SetArrayField(TEXT("filters"), FilterValues);
	const FCortexCommandResult Result = CortexAutomationListTests::RunCommand(Router, TEXT("run_tests"), Filters);
	TestFalse(TEXT("run_tests refuses inside an active automation session"), Result.bSuccess);
	TestEqual(TEXT("busy refusal is AUTOMATION_BUSY"), Result.ErrorCode, CortexAutomationErrorCodes::AutomationBusy);
	return true;
}

#endif
