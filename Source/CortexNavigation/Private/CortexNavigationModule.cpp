#include "CortexNavigationModule.h"

#include "CortexCoreModule.h"
#include "CortexNavigationCommandHandler.h"
#include "ICortexCommandRegistry.h"

DEFINE_LOG_CATEGORY(LogCortexNavigation);

void FCortexNavigationModule::StartupModule()
{
	UE_LOG(LogCortexNavigation, Log, TEXT("CortexNavigation module starting up"));

	ICortexCommandRegistry& Registry =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
		.GetCommandRegistry();

	Registry.RegisterDomain(
		TEXT("nav"),
		TEXT("Cortex Navigation"),
		TEXT("1.0.0"),
		MakeShared<FCortexNavigationCommandHandler>()
	);

	UE_LOG(LogCortexNavigation, Log, TEXT("CortexNavigation registered with CortexCore"));
}

void FCortexNavigationModule::ShutdownModule()
{
	UE_LOG(LogCortexNavigation, Log, TEXT("CortexNavigation module shutting down"));
}

IMPLEMENT_MODULE(FCortexNavigationModule, CortexNavigation)
