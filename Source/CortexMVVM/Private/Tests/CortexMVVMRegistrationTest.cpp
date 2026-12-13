#include "CortexMVVMCommandHandler.h"
#include "Misc/AutomationTest.h"
#include "Modules/ModuleManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMVVMSurfaceTest,
	"Cortex.MVVM.Surface",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMVVMSurfaceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	TestTrue(TEXT("CortexMVVM module is loaded"), FModuleManager::Get().IsModuleLoaded(TEXT("CortexMVVM")));

	const FCortexMVVMCommandHandler Handler;
	const TArray<FCortexCommandInfo> Commands = Handler.GetSupportedCommands();
	TestEqual(TEXT("the mvvm domain exposes nine commands"), Commands.Num(), 9);

	for (const TCHAR* Name : {TEXT("create_viewmodel"), TEXT("add_property"), TEXT("attach"), TEXT("bind_property"),
			 TEXT("bind_event"), TEXT("add_list_extension"), TEXT("add_condition"), TEXT("repair"), TEXT("list_bindings")})
	{
		const bool bFound = Commands.ContainsByPredicate([Name](const FCortexCommandInfo& Info) { return Info.Name == Name; });
		TestTrue(FString::Printf(TEXT("%s is declared"), Name), bFound);
	}

	const FCortexCommandInfo* BindProperty = Commands.FindByPredicate(
		[](const FCortexCommandInfo& Info) { return Info.Name == TEXT("bind_property"); });
	if (TestNotNull(TEXT("bind_property is declared"), BindProperty))
	{
		const FCortexParamInfo* Conversion = BindProperty->Params.FindByPredicate(
			[](const FCortexParamInfo& Param) { return Param.Name == TEXT("conversion"); });
		if (TestNotNull(TEXT("bind_property takes conversion"), Conversion))
		{
			TestFalse(TEXT("conversion is optional"), Conversion->bRequired);
		}
	}
	return true;
}
