#include "Misc/AutomationTest.h"

#include "CortexNiagaraCommandHandler.h"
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

	bool HasParam(const FCortexCommandInfo& Command, const TCHAR* Name, const bool bRequired)
	{
		const FCortexParamInfo* Param = Command.Params.FindByPredicate([Name](const FCortexParamInfo& Candidate)
		{
			return Candidate.Name == Name;
		});
		return Param != nullptr && Param->bRequired == bRequired;
	}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraModuleLoadTest,
	"Cortex.Niagara.ModuleLoad",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraModuleLoadTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	TestTrue(TEXT("CortexNiagara module exists"), FModuleManager::Get().ModuleExists(TEXT("CortexNiagara")));
	FModuleManager::LoadModuleChecked<IModuleInterface>(TEXT("CortexNiagara"));
	TestTrue(TEXT("CortexNiagara module is loaded"), FModuleManager::Get().IsModuleLoaded(TEXT("CortexNiagara")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNiagaraCapabilitiesTest,
	"Cortex.Niagara.Capabilities.Surface",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNiagaraCapabilitiesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FCortexNiagaraCommandHandler Handler;
	const TArray<FCortexCommandInfo> Commands = Handler.GetSupportedCommands();

	TestEqual(TEXT("the niagara domain exposes twelve commands"), Commands.Num(), 12);

	const FCortexCommandInfo* GetSystem = FindCommand(Commands, TEXT("get_system"));
	if (TestNotNull(TEXT("get_system is declared"), GetSystem))
	{
		TestTrue(TEXT("get_system asset_path is required"), HasParam(*GetSystem, TEXT("asset_path"), true));
		TestTrue(TEXT("get_system include is optional"), HasParam(*GetSystem, TEXT("include"), false));
		TestTrue(TEXT("get_system emitter_limit is optional"), HasParam(*GetSystem, TEXT("emitter_limit"), false));
	}

	const FCortexCommandInfo* GetEmitter = FindCommand(Commands, TEXT("get_emitter"));
	if (TestNotNull(TEXT("get_emitter is declared"), GetEmitter))
	{
		TestTrue(TEXT("get_emitter emitter is required"), HasParam(*GetEmitter, TEXT("emitter"), true));
		TestTrue(TEXT("get_emitter usage is optional"), HasParam(*GetEmitter, TEXT("usage"), false));
	}

	const FCortexCommandInfo* AddEmitter = FindCommand(Commands, TEXT("add_emitter"));
	if (TestNotNull(TEXT("add_emitter is declared"), AddEmitter))
	{
		TestTrue(TEXT("add_emitter template is optional"), HasParam(*AddEmitter, TEXT("template"), false));
		TestTrue(TEXT("add_emitter expected_fingerprint is required"), HasParam(*AddEmitter, TEXT("expected_fingerprint"), true));
		TestTrue(TEXT("add_emitter dry_run is optional"), HasParam(*AddEmitter, TEXT("dry_run"), false));
		TestFalse(TEXT("add_emitter has no compile flag"), HasParam(*AddEmitter, TEXT("compile"), false));
	}

	const FCortexCommandInfo* AddModule = FindCommand(Commands, TEXT("add_module"));
	if (TestNotNull(TEXT("add_module is declared"), AddModule))
	{
		TestTrue(TEXT("add_module source is required"), HasParam(*AddModule, TEXT("source"), true));
		TestTrue(TEXT("add_module after is optional"), HasParam(*AddModule, TEXT("after"), false));
		TestTrue(TEXT("add_module inputs is optional"), HasParam(*AddModule, TEXT("inputs"), false));
		TestFalse(TEXT("add_module has no index param"), HasParam(*AddModule, TEXT("index"), false));
	}

	const FCortexCommandInfo* SetModuleInput = FindCommand(Commands, TEXT("set_module_input"));
	if (TestNotNull(TEXT("set_module_input is declared"), SetModuleInput))
	{
		TestTrue(TEXT("set_module_input module is required"), HasParam(*SetModuleInput, TEXT("module"), true));
		TestTrue(TEXT("set_module_input input is required"), HasParam(*SetModuleInput, TEXT("input"), true));
		TestTrue(TEXT("set_module_input value is required"), HasParam(*SetModuleInput, TEXT("value"), true));
	}

	const FCortexCommandInfo* SetUserParameter = FindCommand(Commands, TEXT("set_user_parameter"));
	if (TestNotNull(TEXT("set_user_parameter is declared"), SetUserParameter))
	{
		TestTrue(TEXT("set_user_parameter name is required"), HasParam(*SetUserParameter, TEXT("name"), true));
		TestTrue(TEXT("set_user_parameter expected_fingerprint is required"), HasParam(*SetUserParameter, TEXT("expected_fingerprint"), true));
	}

	const FCortexCommandInfo* Compile = FindCommand(Commands, TEXT("compile"));
	if (TestNotNull(TEXT("compile is declared"), Compile))
	{
		TestTrue(TEXT("compile wait is optional"), HasParam(*Compile, TEXT("wait"), false));
		TestTrue(TEXT("compile timeout_seconds is optional"), HasParam(*Compile, TEXT("timeout_seconds"), false));
	}

	const FCortexCommandInfo* SetComponentVar = FindCommand(Commands, TEXT("set_component_var"));
	if (TestNotNull(TEXT("set_component_var is declared"), SetComponentVar))
	{
		TestTrue(TEXT("set_component_var actor is required"), HasParam(*SetComponentVar, TEXT("actor"), true));
		TestTrue(TEXT("set_component_var restart is optional"), HasParam(*SetComponentVar, TEXT("restart"), false));
	}

	return true;
}
