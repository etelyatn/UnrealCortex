#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "CortexAICommandHandler.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAIRegistrationTest,
	"Cortex.AI.Registration.CommandContract",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAIRegistrationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TArray<FCortexCommandInfo> Commands = FCortexAICommandHandler().GetSupportedCommands();

	const TCHAR* Reads[] = {
		TEXT("list_trees"), TEXT("get_tree"), TEXT("validate"), TEXT("get_blackboard"),
		TEXT("list_queries"), TEXT("get_query") };
	const TCHAR* Writes[] = {
		TEXT("add_key"), TEXT("update_key"), TEXT("remove_key"), TEXT("add_node"),
		TEXT("remove_node"), TEXT("move_node"), TEXT("set_node_properties"),
		TEXT("add_option"), TEXT("remove_option"), TEXT("add_test"), TEXT("remove_test"),
		TEXT("set_query_node_properties") };
	TestEqual(TEXT("command count"), Commands.Num(), static_cast<int32>(UE_ARRAY_COUNT(Reads) + UE_ARRAY_COUNT(Writes)));

	auto Check = [this, &Commands](const TCHAR* Name, bool bWrite)
	{
		const FCortexCommandInfo* Command = Commands.FindByPredicate([Name](const FCortexCommandInfo& Info) { return Info.Name == Name; });
		if (!TestNotNull(FString::Printf(TEXT("%s declared"), Name), Command))
		{
			return;
		}
		for (const TCHAR* ParamName : { TEXT("expected_fingerprint"), TEXT("dry_run"), TEXT("save") })
		{
			TestEqual(
				FString::Printf(TEXT("%s declares %s"), Name, ParamName),
				Command->Params.ContainsByPredicate([ParamName](const FCortexParamInfo& Param) { return Param.Name == ParamName; }),
				bWrite);
		}
	};
	for (const TCHAR* Name : Reads)
	{
		Check(Name, false);
	}
	for (const TCHAR* Name : Writes)
	{
		Check(Name, true);
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
