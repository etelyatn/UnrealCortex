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
	TestEqual(TEXT("the customizable_object domain exposes eighteen commands"), Commands.Num(), 18);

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
		TestTrue(TEXT("bake options is optional"), CortexCOHasParam(*Bake, TEXT("options"), false));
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
		TestTrue(TEXT("add_node class is optional (exactly one of class/node_type)"), CortexCOHasParam(*AddNode, TEXT("class"), false));
		TestTrue(TEXT("add_node node_type is optional"), CortexCOHasParam(*AddNode, TEXT("node_type"), false));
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
		TestTrue(TEXT("compile options is optional"), CortexCOHasParam(*Compile, TEXT("options"), false));
	}

	const FCortexCommandInfo* CreateObject = CortexCOFindCommand(Commands, TEXT("create_object"));
	if (TestNotNull(TEXT("create_object is declared"), CreateObject))
	{
		TestTrue(TEXT("create_object asset_path is required"), CortexCOHasParam(*CreateObject, TEXT("asset_path"), true));
		TestTrue(TEXT("create_object root_object_name is optional"), CortexCOHasParam(*CreateObject, TEXT("root_object_name"), false));
		TestTrue(TEXT("create_object save is optional"), CortexCOHasParam(*CreateObject, TEXT("save"), false));
	}

	const FCortexCommandInfo* CreateInstance = CortexCOFindCommand(Commands, TEXT("create_instance"));
	if (TestNotNull(TEXT("create_instance is declared"), CreateInstance))
	{
		TestTrue(TEXT("create_instance asset_path is required"), CortexCOHasParam(*CreateInstance, TEXT("asset_path"), true));
		TestTrue(TEXT("create_instance customizable_object is required"), CortexCOHasParam(*CreateInstance, TEXT("customizable_object"), true));
		TestTrue(TEXT("create_instance save is optional"), CortexCOHasParam(*CreateInstance, TEXT("save"), false));
	}

	const FCortexCommandInfo* ListNodeTypes = CortexCOFindCommand(Commands, TEXT("list_node_types"));
	if (TestNotNull(TEXT("list_node_types is declared"), ListNodeTypes))
	{
		TestTrue(TEXT("list_node_types asset_path is required"), CortexCOHasParam(*ListNodeTypes, TEXT("asset_path"), true));
		TestTrue(TEXT("list_node_types recommended_only is optional"), CortexCOHasParam(*ListNodeTypes, TEXT("recommended_only"), false));
		TestTrue(TEXT("list_node_types search is optional"), CortexCOHasParam(*ListNodeTypes, TEXT("search"), false));
		TestTrue(TEXT("list_node_types limit is optional"), CortexCOHasParam(*ListNodeTypes, TEXT("limit"), false));
		TestTrue(TEXT("list_node_types offset is optional"), CortexCOHasParam(*ListNodeTypes, TEXT("offset"), false));
	}

	const FCortexCommandInfo* RemoveNode = CortexCOFindCommand(Commands, TEXT("remove_node"));
	if (TestNotNull(TEXT("remove_node is declared"), RemoveNode))
	{
		TestTrue(TEXT("remove_node asset_path is required"), CortexCOHasParam(*RemoveNode, TEXT("asset_path"), true));
		TestTrue(TEXT("remove_node node is required"), CortexCOHasParam(*RemoveNode, TEXT("node"), true));
		TestTrue(TEXT("remove_node expected_fingerprint is required"), CortexCOHasParam(*RemoveNode, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("remove_node dry_run is optional"), CortexCOHasParam(*RemoveNode, TEXT("dry_run"), false));
		TestTrue(TEXT("remove_node save is optional"), CortexCOHasParam(*RemoveNode, TEXT("save"), false));
	}

	const FCortexCommandInfo* MoveNode = CortexCOFindCommand(Commands, TEXT("move_node"));
	if (TestNotNull(TEXT("move_node is declared"), MoveNode))
	{
		TestTrue(TEXT("move_node asset_path is required"), CortexCOHasParam(*MoveNode, TEXT("asset_path"), true));
		TestTrue(TEXT("move_node node is required"), CortexCOHasParam(*MoveNode, TEXT("node"), true));
		TestTrue(TEXT("move_node expected_fingerprint is required"), CortexCOHasParam(*MoveNode, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("move_node position is optional"), CortexCOHasParam(*MoveNode, TEXT("position"), false));
		TestTrue(TEXT("move_node parent is optional"), CortexCOHasParam(*MoveNode, TEXT("parent"), false));
	}

	const FCortexCommandInfo* ListParameters = CortexCOFindCommand(Commands, TEXT("list_parameters"));
	if (TestNotNull(TEXT("list_parameters is declared"), ListParameters))
	{
		TestTrue(TEXT("list_parameters asset_path is required"), CortexCOHasParam(*ListParameters, TEXT("asset_path"), true));
		TestTrue(TEXT("list_parameters limit is optional"), CortexCOHasParam(*ListParameters, TEXT("limit"), false));
		TestTrue(TEXT("list_parameters parameter is optional"), CortexCOHasParam(*ListParameters, TEXT("parameter"), false));
	}

	const FCortexCommandInfo* SetInstanceState = CortexCOFindCommand(Commands, TEXT("set_instance_state"));
	if (TestNotNull(TEXT("set_instance_state is declared"), SetInstanceState))
	{
		TestTrue(TEXT("set_instance_state instance is required"), CortexCOHasParam(*SetInstanceState, TEXT("instance"), true));
		TestTrue(TEXT("set_instance_state state is required"), CortexCOHasParam(*SetInstanceState, TEXT("state"), true));
		TestTrue(TEXT("set_instance_state save is optional"), CortexCOHasParam(*SetInstanceState, TEXT("save"), false));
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
