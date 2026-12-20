#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "CortexAutomationCommandHandler.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

namespace CortexAutomationRegistrationTests
{
	const FCortexCommandInfo* FindCommand(const TArray<FCortexCommandInfo>& Commands, const TCHAR* Name)
	{
		return Commands.FindByPredicate([Name](const FCortexCommandInfo& Info)
		{
			return Info.Name == Name;
		});
	}

	bool HasParam(const FCortexCommandInfo& Command, const TCHAR* Name, const TCHAR* Type, bool bRequired)
	{
		const FCortexParamInfo* Param = Command.Params.FindByPredicate([Name](const FCortexParamInfo& Info)
		{
			return Info.Name == Name;
		});
		return Param != nullptr && Param->Type == Type && Param->bRequired == bRequired;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAutomationRegistrationTest,
	"Cortex.Automation.Registration.CommandContract",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAutomationRegistrationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexAutomationCommandHandler Handler;
	const TArray<FCortexCommandInfo> Commands = Handler.GetSupportedCommands();
	TestEqual(TEXT("five automation commands are declared"), Commands.Num(), 5);

	const FCortexCommandInfo* ListTests = CortexAutomationRegistrationTests::FindCommand(Commands, TEXT("list_tests"));
	const FCortexCommandInfo* RunTests = CortexAutomationRegistrationTests::FindCommand(Commands, TEXT("run_tests"));
	const FCortexCommandInfo* GetRun = CortexAutomationRegistrationTests::FindCommand(Commands, TEXT("get_run"));
	const FCortexCommandInfo* CancelRun = CortexAutomationRegistrationTests::FindCommand(Commands, TEXT("cancel_run"));
	const FCortexCommandInfo* ListReports = CortexAutomationRegistrationTests::FindCommand(Commands, TEXT("list_reports"));
	if (!TestNotNull(TEXT("list_tests declared"), ListTests)
		|| !TestNotNull(TEXT("run_tests declared"), RunTests)
		|| !TestNotNull(TEXT("get_run declared"), GetRun)
		|| !TestNotNull(TEXT("cancel_run declared"), CancelRun)
		|| !TestNotNull(TEXT("list_reports declared"), ListReports))
	{
		return false;
	}

	TestTrue(TEXT("list_tests strict"), ListTests->bStrictParams);
	TestTrue(TEXT("list_tests prefix"), CortexAutomationRegistrationTests::HasParam(*ListTests, TEXT("prefix"), TEXT("string"), false));
	TestTrue(TEXT("list_tests contains"), CortexAutomationRegistrationTests::HasParam(*ListTests, TEXT("contains"), TEXT("string"), false));
	TestTrue(TEXT("list_tests limit"), CortexAutomationRegistrationTests::HasParam(*ListTests, TEXT("limit"), TEXT("number"), false));
	TestTrue(TEXT("list_tests cursor"), CortexAutomationRegistrationTests::HasParam(*ListTests, TEXT("cursor"), TEXT("string"), false));

	TestTrue(TEXT("run_tests strict"), RunTests->bStrictParams);
	TestTrue(TEXT("run_tests filters required"), CortexAutomationRegistrationTests::HasParam(*RunTests, TEXT("filters"), TEXT("array"), true));
	TestTrue(TEXT("run_tests exclude"), CortexAutomationRegistrationTests::HasParam(*RunTests, TEXT("exclude"), TEXT("array"), false));
	TestTrue(TEXT("run_tests timeout"), CortexAutomationRegistrationTests::HasParam(*RunTests, TEXT("timeout_seconds"), TEXT("number"), false));
	TestTrue(TEXT("run_tests job_id"), CortexAutomationRegistrationTests::HasParam(*RunTests, TEXT("job_id"), TEXT("string"), false));

	TestTrue(TEXT("get_run strict"), GetRun->bStrictParams);
	TestTrue(TEXT("get_run job_id required"), CortexAutomationRegistrationTests::HasParam(*GetRun, TEXT("job_id"), TEXT("string"), true));
	TestTrue(TEXT("get_run field"), CortexAutomationRegistrationTests::HasParam(*GetRun, TEXT("field"), TEXT("string"), false));
	TestTrue(TEXT("get_run limit"), CortexAutomationRegistrationTests::HasParam(*GetRun, TEXT("limit"), TEXT("number"), false));
	TestTrue(TEXT("get_run cursor"), CortexAutomationRegistrationTests::HasParam(*GetRun, TEXT("cursor"), TEXT("string"), false));

	TestTrue(TEXT("cancel_run strict"), CancelRun->bStrictParams);
	TestTrue(TEXT("cancel_run job_id required"), CortexAutomationRegistrationTests::HasParam(*CancelRun, TEXT("job_id"), TEXT("string"), true));
	TestTrue(TEXT("list_reports strict"), ListReports->bStrictParams);
	TestEqual(TEXT("list_reports has no params"), ListReports->Params.Num(), 0);

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("automation"), TEXT("Cortex Automation"), TEXT("1.0.0"),
		MakeShared<FCortexAutomationCommandHandler>());
	const FCortexCommandResult Unknown = Router.Execute(TEXT("automation.bogus"), MakeShared<FJsonObject>());
	TestFalse(TEXT("unknown command fails"), Unknown.bSuccess);
	TestEqual(TEXT("unknown command code"), Unknown.ErrorCode, CortexErrorCodes::UnknownCommand);

	TSharedPtr<FJsonObject> Extra = MakeShared<FJsonObject>();
	Extra->SetStringField(TEXT("bogus"), TEXT("x"));
	const FCortexCommandResult Undeclared = Router.Execute(TEXT("automation.list_test"), Extra);
	TestFalse(TEXT("unknown domain command fails"), Undeclared.bSuccess);
	TestEqual(TEXT("unknown domain command code"), Undeclared.ErrorCode, CortexErrorCodes::UnknownCommand);
	const FCortexCommandResult UnknownParam = Router.Execute(TEXT("automation.list_tests"), Extra);
	TestFalse(TEXT("undeclared param refused"), UnknownParam.bSuccess);
	TestEqual(TEXT("undeclared param code"), UnknownParam.ErrorCode, CortexErrorCodes::InvalidField);

	return true;
}

#endif
