#include "Misc/AutomationTest.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "Modules/ModuleManager.h"

namespace
{
	const FCortexCommandInfo* CortexCOFindCommand(const TArray<FCortexCommandInfo>& Commands, const TCHAR* Name)
	{
		return Commands.FindByPredicate([Name](const FCortexCommandInfo& Command)
		{
			return Command.Name == Name;
		});
	}

	bool CortexCOHasParam(const FCortexCommandInfo& Command, const TCHAR* Name, bool bRequired)
	{
		const FCortexParamInfo* Param = Command.Params.FindByPredicate([Name](const FCortexParamInfo& Candidate)
		{
			return Candidate.Name == Name;
		});
		return Param != nullptr && Param->bRequired == bRequired;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOModuleLoadTest,
	"Cortex.CustomizableObject.Registration.ModuleLoad",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOModuleLoadTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	TestTrue(TEXT("CortexCustomizableObject module exists"), FModuleManager::Get().ModuleExists(TEXT("CortexCustomizableObject")));
	FModuleManager::LoadModuleChecked<IModuleInterface>(TEXT("CortexCustomizableObject"));
	TestTrue(TEXT("CortexCustomizableObject module is loaded"), FModuleManager::Get().IsModuleLoaded(TEXT("CortexCustomizableObject")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOSurfaceTest,
	"Cortex.CustomizableObject.Registration.Surface",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOSurfaceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FCortexCustomizableObjectCommandHandler Handler;
	const TArray<FCortexCommandInfo> Commands = Handler.GetSupportedCommands();
	TestEqual(TEXT("the customizable_object domain exposes eleven commands"), Commands.Num(), 11);

	const FCortexCommandInfo* ListInstances = CortexCOFindCommand(Commands, TEXT("list_instances"));
	if (TestNotNull(TEXT("list_instances is declared"), ListInstances))
	{
		TestTrue(TEXT("list_instances path_filter is optional"), CortexCOHasParam(*ListInstances, TEXT("path_filter"), false));
		TestTrue(TEXT("list_instances limit is optional"), CortexCOHasParam(*ListInstances, TEXT("limit"), false));
		TestTrue(TEXT("list_instances offset is optional"), CortexCOHasParam(*ListInstances, TEXT("offset"), false));
	}

	const FCortexCommandInfo* GetInstance = CortexCOFindCommand(Commands, TEXT("get_instance"));
	if (TestNotNull(TEXT("get_instance is declared"), GetInstance))
	{
		TestTrue(TEXT("get_instance asset_path is required"), CortexCOHasParam(*GetInstance, TEXT("asset_path"), true));
		TestTrue(TEXT("get_instance parameter is optional"), CortexCOHasParam(*GetInstance, TEXT("parameter"), false));
		TestTrue(TEXT("get_instance limit is optional"), CortexCOHasParam(*GetInstance, TEXT("limit"), false));
		TestTrue(TEXT("get_instance offset is optional"), CortexCOHasParam(*GetInstance, TEXT("offset"), false));
		TestTrue(TEXT("get_instance option_offset is optional"), CortexCOHasParam(*GetInstance, TEXT("option_offset"), false));
		TestTrue(TEXT("get_instance option_limit is optional"), CortexCOHasParam(*GetInstance, TEXT("option_limit"), false));
	}

	const FCortexCommandInfo* SetParameter = CortexCOFindCommand(Commands, TEXT("set_parameter"));
	if (TestNotNull(TEXT("set_parameter is declared"), SetParameter))
	{
		TestTrue(TEXT("set_parameter instance is required"), CortexCOHasParam(*SetParameter, TEXT("instance"), true));
		TestTrue(TEXT("set_parameter name is required"), CortexCOHasParam(*SetParameter, TEXT("name"), true));
		TestTrue(TEXT("set_parameter value is required"), CortexCOHasParam(*SetParameter, TEXT("value"), true));
		TestTrue(TEXT("set_parameter save is optional"), CortexCOHasParam(*SetParameter, TEXT("save"), false));
	}

	const FCortexCommandInfo* UpdateInstance = CortexCOFindCommand(Commands, TEXT("update_instance"));
	if (TestNotNull(TEXT("update_instance is declared"), UpdateInstance))
	{
		TestTrue(TEXT("update_instance instance is required"), CortexCOHasParam(*UpdateInstance, TEXT("instance"), true));
		TestTrue(TEXT("update_instance parameters is optional"), CortexCOHasParam(*UpdateInstance, TEXT("parameters"), false));
		TestTrue(TEXT("update_instance save is optional"), CortexCOHasParam(*UpdateInstance, TEXT("save"), false));
	}

	const FCortexCommandInfo* Bake = CortexCOFindCommand(Commands, TEXT("bake"));
	if (TestNotNull(TEXT("bake is declared"), Bake))
	{
		TestTrue(TEXT("bake instance is required"), CortexCOHasParam(*Bake, TEXT("instance"), true));
		TestTrue(TEXT("bake output_path is required"), CortexCOHasParam(*Bake, TEXT("output_path"), true));
		TestTrue(TEXT("bake save is optional"), CortexCOHasParam(*Bake, TEXT("save"), false));
		TestTrue(TEXT("bake base_name is optional"), CortexCOHasParam(*Bake, TEXT("base_name"), false));
		TestTrue(TEXT("bake export_all_resources is optional"), CortexCOHasParam(*Bake, TEXT("export_all_resources"), false));
		TestTrue(TEXT("bake dry_run is optional"), CortexCOHasParam(*Bake, TEXT("dry_run"), false));
		TestTrue(TEXT("bake description requires literal save true"), Bake->Description.Contains(TEXT("literally true")));
	}

	const FCortexCommandInfo* GetGraph = CortexCOFindCommand(Commands, TEXT("get_graph"));
	if (TestNotNull(TEXT("get_graph is declared"), GetGraph))
	{
		TestTrue(TEXT("get_graph asset_path is required"), CortexCOHasParam(*GetGraph, TEXT("asset_path"), true));
		TestTrue(TEXT("get_graph node is optional"), CortexCOHasParam(*GetGraph, TEXT("node"), false));
		TestTrue(TEXT("get_graph pin_offset is optional"), CortexCOHasParam(*GetGraph, TEXT("pin_offset"), false));
		TestTrue(TEXT("get_graph pin_limit is optional"), CortexCOHasParam(*GetGraph, TEXT("pin_limit"), false));
		TestTrue(TEXT("get_graph link_offset is optional"), CortexCOHasParam(*GetGraph, TEXT("link_offset"), false));
		TestTrue(TEXT("get_graph link_limit is optional"), CortexCOHasParam(*GetGraph, TEXT("link_limit"), false));
	}

	const FCortexCommandInfo* AddNode = CortexCOFindCommand(Commands, TEXT("add_node"));
	if (TestNotNull(TEXT("add_node is declared"), AddNode))
	{
		TestTrue(TEXT("add_node asset_path is required"), CortexCOHasParam(*AddNode, TEXT("asset_path"), true));
		TestTrue(TEXT("add_node class is required"), CortexCOHasParam(*AddNode, TEXT("class"), true));
		TestTrue(TEXT("add_node expected_fingerprint is required"), CortexCOHasParam(*AddNode, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("add_node group is optional"), CortexCOHasParam(*AddNode, TEXT("group"), false));
		TestTrue(TEXT("add_node dry_run is optional"), CortexCOHasParam(*AddNode, TEXT("dry_run"), false));
		TestTrue(TEXT("add_node save is optional"), CortexCOHasParam(*AddNode, TEXT("save"), false));
	}

	const FCortexCommandInfo* Link = CortexCOFindCommand(Commands, TEXT("link"));
	if (TestNotNull(TEXT("link is declared"), Link))
	{
		TestTrue(TEXT("link asset_path is required"), CortexCOHasParam(*Link, TEXT("asset_path"), true));
		TestTrue(TEXT("link from is required"), CortexCOHasParam(*Link, TEXT("from"), true));
		TestTrue(TEXT("link to is required"), CortexCOHasParam(*Link, TEXT("to"), true));
		TestTrue(TEXT("link expected_fingerprint is required"), CortexCOHasParam(*Link, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("link replace_existing is optional"), CortexCOHasParam(*Link, TEXT("replace_existing"), false));
	}

	const FCortexCommandInfo* SetNodeProps = CortexCOFindCommand(Commands, TEXT("set_node_props"));
	if (TestNotNull(TEXT("set_node_props is declared"), SetNodeProps))
	{
		TestTrue(TEXT("set_node_props asset_path is required"), CortexCOHasParam(*SetNodeProps, TEXT("asset_path"), true));
		TestTrue(TEXT("set_node_props node is required"), CortexCOHasParam(*SetNodeProps, TEXT("node"), true));
		TestTrue(TEXT("set_node_props expected_fingerprint is required"), CortexCOHasParam(*SetNodeProps, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("set_node_props props is optional"), CortexCOHasParam(*SetNodeProps, TEXT("props"), false));
		TestTrue(TEXT("set_node_props pin_names is optional"), CortexCOHasParam(*SetNodeProps, TEXT("pin_names"), false));
	}

	const FCortexCommandInfo* Compile = CortexCOFindCommand(Commands, TEXT("compile"));
	if (TestNotNull(TEXT("compile is declared"), Compile))
	{
		TestTrue(TEXT("compile asset_path is required"), CortexCOHasParam(*Compile, TEXT("asset_path"), true));
	}

	const FCortexCommandInfo* GetJob = CortexCOFindCommand(Commands, TEXT("get_job"));
	if (TestNotNull(TEXT("get_job is declared"), GetJob))
	{
		TestTrue(TEXT("get_job job_id is required"), CortexCOHasParam(*GetJob, TEXT("job_id"), true));
		TestTrue(TEXT("get_job field is optional"), CortexCOHasParam(*GetJob, TEXT("field"), false));
		TestTrue(TEXT("get_job offset is optional"), CortexCOHasParam(*GetJob, TEXT("offset"), false));
		TestTrue(TEXT("get_job limit is optional"), CortexCOHasParam(*GetJob, TEXT("limit"), false));
	}
	return true;
}
