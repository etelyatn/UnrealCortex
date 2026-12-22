#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "CortexCommandRouter.h"
#include "CortexNavigationCommandHandler.h"
#include "CortexPIEUtils.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Tests/CortexNavTestUtils.h"

namespace CortexNavRegistrationTests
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
	FCortexNavRegistrationTest,
	"Cortex.Navigation.Registration.CommandContract",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNavRegistrationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexNavigationCommandHandler Handler;
	const TArray<FCortexCommandInfo> Commands = Handler.GetSupportedCommands();
	TestEqual(TEXT("five nav commands are declared"), Commands.Num(), 5);

	struct FExpected
	{
		const TCHAR* Name;
		TArray<TPair<const TCHAR*, const TCHAR*>> Required;
	};
	const TArray<FExpected> Expected = {
		{ TEXT("get_info"), {} },
		{ TEXT("project_point"), { { TEXT("point"), TEXT("array") } } },
		{ TEXT("find_path"), { { TEXT("start"), TEXT("array") }, { TEXT("end"), TEXT("array") } } },
		{ TEXT("random_point"), { { TEXT("origin"), TEXT("array") }, { TEXT("radius"), TEXT("number") } } },
		{ TEXT("test_reachable"), { { TEXT("from"), TEXT("array") }, { TEXT("to"), TEXT("array") } } },
	};

	for (const FExpected& Entry : Expected)
	{
		const FCortexCommandInfo* Command = CortexNavRegistrationTests::FindCommand(Commands, Entry.Name);
		if (!TestNotNull(FString::Printf(TEXT("%s declared"), Entry.Name), Command))
		{
			continue;
		}
		TestTrue(FString::Printf(TEXT("%s strict"), Entry.Name), Command->bStrictParams);
		TestTrue(FString::Printf(TEXT("%s world"), Entry.Name), CortexNavRegistrationTests::HasParam(*Command, TEXT("world"), TEXT("string"), false));
		for (const TPair<const TCHAR*, const TCHAR*>& Required : Entry.Required)
		{
			TestTrue(
				FString::Printf(TEXT("%s requires %s"), Entry.Name, Required.Key),
				CortexNavRegistrationTests::HasParam(*Command, Required.Key, Required.Value, true));
		}
		if (FCString::Strcmp(Entry.Name, TEXT("get_info")) != 0)
		{
			TestTrue(FString::Printf(TEXT("%s agent"), Entry.Name), CortexNavRegistrationTests::HasParam(*Command, TEXT("agent"), TEXT("string"), false));
			TestTrue(FString::Printf(TEXT("%s query_filter"), Entry.Name), CortexNavRegistrationTests::HasParam(*Command, TEXT("query_filter"), TEXT("string"), false));
		}
	}

	const FCortexCommandInfo* Random = CortexNavRegistrationTests::FindCommand(Commands, TEXT("random_point"));
	if (TestNotNull(TEXT("random_point declared"), Random))
	{
		TestTrue(TEXT("random_point navigable_radius"), CortexNavRegistrationTests::HasParam(*Random, TEXT("navigable_radius"), TEXT("boolean"), false));
	}
	const FCortexCommandInfo* Reachable = CortexNavRegistrationTests::FindCommand(Commands, TEXT("test_reachable"));
	if (TestNotNull(TEXT("test_reachable declared"), Reachable))
	{
		TestTrue(TEXT("test_reachable radius"), CortexNavRegistrationTests::HasParam(*Reachable, TEXT("radius"), TEXT("number"), false));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNavHandlerWorldTest,
	"Cortex.Navigation.Handler.WorldResolution",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNavHandlerWorldTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexNavTest;

	FCortexNavigationCommandHandler Handler;

	const FCortexCommandResult Unknown = Handler.Execute(TEXT("no_such_command"), Params());
	TestFalse(TEXT("unknown command fails"), Unknown.bSuccess);
	TestEqual(TEXT("unknown command code"), Unknown.ErrorCode, CortexErrorCodes::UnknownCommand);

	TSharedPtr<FJsonObject> BadWorld = Params();
	BadWorld->SetStringField(TEXT("world"), TEXT("bogus"));
	const FCortexCommandResult Bad = Handler.Execute(TEXT("get_info"), BadWorld);
	TestFalse(TEXT("unknown world value fails"), Bad.bSuccess);
	TestEqual(TEXT("unknown world code"), Bad.ErrorCode, CortexErrorCodes::InvalidValue);

	TSharedPtr<FJsonObject> NumericWorld = Params();
	NumericWorld->SetNumberField(TEXT("world"), 3);
	TestEqual(TEXT("non-string world code"), Handler.Execute(TEXT("get_info"), NumericWorld).ErrorCode, CortexErrorCodes::InvalidValue);

	if (FCortexPIEUtils::GetPIEWorld() != nullptr)
	{
		AddInfo(TEXT("PIE is active; skipping the PIE-inactive world resolution cases"));
		return true;
	}

	TSharedPtr<FJsonObject> PieWorld = Params();
	PieWorld->SetStringField(TEXT("world"), TEXT("pie"));
	const FCortexCommandResult Pie = Handler.Execute(TEXT("get_info"), PieWorld);
	TestFalse(TEXT("pie without PIE fails"), Pie.bSuccess);
	TestEqual(TEXT("pie without PIE code"), Pie.ErrorCode, CortexErrorCodes::PIENotActive);

	for (const TCHAR* Mode : { TEXT("auto"), TEXT("editor") })
	{
		TSharedPtr<FJsonObject> Explicit = Params();
		Explicit->SetStringField(TEXT("world"), Mode);
		const FCortexCommandResult Result = Handler.Execute(TEXT("get_info"), Explicit);
		if (TestTrue(FString::Printf(TEXT("world=%s succeeds"), Mode), Result.bSuccess))
		{
			TestEqual(FString::Printf(TEXT("world=%s resolves to editor"), Mode), StringField(Result.Data, TEXT("world")), FString(TEXT("editor")));
		}
	}

	const FCortexCommandResult Default = Handler.Execute(TEXT("get_info"), nullptr);
	if (TestTrue(TEXT("no params succeeds"), Default.bSuccess))
	{
		TestEqual(TEXT("default world is editor without PIE"), StringField(Default.Data, TEXT("world")), FString(TEXT("editor")));
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
