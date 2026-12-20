#include "CortexAutomationModule.h"

#include "CortexAutomationCommandHandler.h"
#include "CortexCoreModule.h"
#include "ICortexCommandRegistry.h"

DEFINE_LOG_CATEGORY(LogCortexAutomation);

void FCortexAutomationModule::StartupModule()
{
	UE_LOG(LogCortexAutomation, Log, TEXT("CortexAutomation module starting up"));

	ICortexCommandRegistry& Registry =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
		.GetCommandRegistry();

	Registry.RegisterDomain(
		TEXT("automation"),
		TEXT("Cortex Automation"),
		TEXT("1.0.0"),
		MakeShared<FCortexAutomationCommandHandler>()
	);

	UE_LOG(LogCortexAutomation, Log, TEXT("CortexAutomation registered with CortexCore"));
}

void FCortexAutomationModule::ShutdownModule()
{
	UE_LOG(LogCortexAutomation, Log, TEXT("CortexAutomation module shutting down"));
}

IMPLEMENT_MODULE(FCortexAutomationModule, CortexAutomation)
