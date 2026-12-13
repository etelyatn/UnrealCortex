#include "Misc/AutomationTest.h"

#include "CortexMetaSoundCommandHandler.h"
#include "Modules/ModuleManager.h"

namespace
{
const FCortexCommandInfo* FindCommand(const TArray<FCortexCommandInfo>& Commands, const TCHAR* Name)
{
	return Commands.FindByPredicate([Name](const FCortexCommandInfo& Command)
	{
		return Command.Name == Name;
	});
}

bool HasParam(const FCortexCommandInfo& Command, const TCHAR* Name, bool bRequired)
{
	const FCortexParamInfo* Param = Command.Params.FindByPredicate([Name](const FCortexParamInfo& Candidate)
	{
		return Candidate.Name == Name;
	});
	return Param != nullptr && Param->bRequired == bRequired;
}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundModuleLoadTest,
	"Cortex.MetaSound.ModuleLoad",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundModuleLoadTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	TestTrue(TEXT("CortexMetaSound module exists"), FModuleManager::Get().ModuleExists(TEXT("CortexMetaSound")));
	FModuleManager::LoadModuleChecked<IModuleInterface>(TEXT("CortexMetaSound"));
	TestTrue(TEXT("CortexMetaSound module is loaded"), FModuleManager::Get().IsModuleLoaded(TEXT("CortexMetaSound")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundCapabilitiesTest,
	"Cortex.MetaSound.Capabilities.Surface",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundCapabilitiesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FCortexMetaSoundCommandHandler Handler;
	const TArray<FCortexCommandInfo> Commands = Handler.GetSupportedCommands();

	TestEqual(TEXT("the metasound domain exposes ten commands"), Commands.Num(), 10);

	const FCortexCommandInfo* CreateSource = FindCommand(Commands, TEXT("create_source"));
	if (TestNotNull(TEXT("create_source is declared"), CreateSource))
	{
		TestTrue(TEXT("create_source asset_path is required"), HasParam(*CreateSource, TEXT("asset_path"), true));
		TestTrue(TEXT("create_source format is optional"), HasParam(*CreateSource, TEXT("format"), false));
		TestTrue(TEXT("create_source one_shot is optional"), HasParam(*CreateSource, TEXT("one_shot"), false));
		TestTrue(TEXT("create_source save is optional"), HasParam(*CreateSource, TEXT("save"), false));
	}

	const FCortexCommandInfo* CreatePatch = FindCommand(Commands, TEXT("create_patch"));
	if (TestNotNull(TEXT("create_patch is declared"), CreatePatch))
	{
		TestTrue(TEXT("create_patch asset_path is required"), HasParam(*CreatePatch, TEXT("asset_path"), true));
		TestTrue(TEXT("create_patch save is optional"), HasParam(*CreatePatch, TEXT("save"), false));
	}

	const FCortexCommandInfo* GetGraph = FindCommand(Commands, TEXT("get_graph"));
	if (TestNotNull(TEXT("get_graph is declared"), GetGraph))
	{
		TestTrue(TEXT("get_graph asset_path is required"), HasParam(*GetGraph, TEXT("asset_path"), true));
		TestTrue(TEXT("get_graph page is optional"), HasParam(*GetGraph, TEXT("page"), false));
	}

	const FCortexCommandInfo* AddNode = FindCommand(Commands, TEXT("add_node"));
	if (TestNotNull(TEXT("add_node is declared"), AddNode))
	{
		TestTrue(TEXT("add_node asset_path is required"), HasParam(*AddNode, TEXT("asset_path"), true));
		TestTrue(TEXT("add_node page is optional"), HasParam(*AddNode, TEXT("page"), false));
		TestTrue(TEXT("add_node expected_fingerprint is required"), HasParam(*AddNode, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("add_node nodes is required"), HasParam(*AddNode, TEXT("nodes"), true));
		TestTrue(TEXT("add_node dry_run is optional"), HasParam(*AddNode, TEXT("dry_run"), false));
		TestTrue(TEXT("add_node save is optional"), HasParam(*AddNode, TEXT("save"), false));
	}

	const FCortexCommandInfo* Connect = FindCommand(Commands, TEXT("connect"));
	if (TestNotNull(TEXT("connect is declared"), Connect))
	{
		TestTrue(TEXT("connect asset_path is required"), HasParam(*Connect, TEXT("asset_path"), true));
		TestTrue(TEXT("connect expected_fingerprint is required"), HasParam(*Connect, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("connect connections is required"), HasParam(*Connect, TEXT("connections"), true));
		TestTrue(TEXT("connect dry_run is optional"), HasParam(*Connect, TEXT("dry_run"), false));
		TestTrue(TEXT("connect save is optional"), HasParam(*Connect, TEXT("save"), false));
	}

	const FCortexCommandInfo* SetInput = FindCommand(Commands, TEXT("set_input"));
	if (TestNotNull(TEXT("set_input is declared"), SetInput))
	{
		TestTrue(TEXT("set_input asset_path is required"), HasParam(*SetInput, TEXT("asset_path"), true));
		TestTrue(TEXT("set_input expected_fingerprint is required"), HasParam(*SetInput, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("set_input inputs is required"), HasParam(*SetInput, TEXT("inputs"), true));
		TestTrue(TEXT("set_input save is optional"), HasParam(*SetInput, TEXT("save"), false));
	}

	const FCortexCommandInfo* AddGraphInput = FindCommand(Commands, TEXT("add_graph_input"));
	if (TestNotNull(TEXT("add_graph_input is declared"), AddGraphInput))
	{
		TestTrue(TEXT("add_graph_input asset_path is required"), HasParam(*AddGraphInput, TEXT("asset_path"), true));
		TestTrue(TEXT("add_graph_input expected_fingerprint is required"), HasParam(*AddGraphInput, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("add_graph_input inputs is required"), HasParam(*AddGraphInput, TEXT("inputs"), true));
		TestTrue(TEXT("add_graph_input save is optional"), HasParam(*AddGraphInput, TEXT("save"), false));
	}

	const FCortexCommandInfo* AddGraphOutput = FindCommand(Commands, TEXT("add_graph_output"));
	if (TestNotNull(TEXT("add_graph_output is declared"), AddGraphOutput))
	{
		TestTrue(TEXT("add_graph_output asset_path is required"), HasParam(*AddGraphOutput, TEXT("asset_path"), true));
		TestTrue(TEXT("add_graph_output expected_fingerprint is required"), HasParam(*AddGraphOutput, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("add_graph_output outputs is required"), HasParam(*AddGraphOutput, TEXT("outputs"), true));
		TestTrue(TEXT("add_graph_output save is optional"), HasParam(*AddGraphOutput, TEXT("save"), false));
	}

	const FCortexCommandInfo* Compile = FindCommand(Commands, TEXT("compile"));
	if (TestNotNull(TEXT("compile is declared"), Compile))
	{
		TestTrue(TEXT("compile asset_path is required"), HasParam(*Compile, TEXT("asset_path"), true));
		TestTrue(TEXT("compile page is optional"), HasParam(*Compile, TEXT("page"), false));
		TestTrue(TEXT("compile diagnostic_limit is optional"), HasParam(*Compile, TEXT("diagnostic_limit"), false));
	}

	const FCortexCommandInfo* Audition = FindCommand(Commands, TEXT("audition"));
	if (TestNotNull(TEXT("audition is declared"), Audition))
	{
		TestTrue(TEXT("audition asset_path is required"), HasParam(*Audition, TEXT("asset_path"), true));
		TestTrue(TEXT("audition seconds is optional"), HasParam(*Audition, TEXT("seconds"), false));
	}

	const TSet<FString> ExpectedNames = {
		TEXT("create_source"),
		TEXT("create_patch"),
		TEXT("get_graph"),
		TEXT("add_node"),
		TEXT("connect"),
		TEXT("set_input"),
		TEXT("add_graph_input"),
		TEXT("add_graph_output"),
		TEXT("compile"),
		TEXT("audition"),
	};
	for (const FCortexCommandInfo& Command : Commands)
	{
		TestTrue(*FString::Printf(TEXT("unexpected command %s"), *Command.Name), ExpectedNames.Contains(Command.Name));
	}

	return true;
}
