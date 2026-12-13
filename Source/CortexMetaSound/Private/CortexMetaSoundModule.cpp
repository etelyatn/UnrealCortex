#include "CortexMetaSoundModule.h"

#include "CortexCoreModule.h"
#include "CortexMetaSoundCommandHandler.h"
#include "ICortexCommandRegistry.h"

DEFINE_LOG_CATEGORY(LogCortexMetaSound);

void FCortexMetaSoundModule::StartupModule()
{
	UE_LOG(LogCortexMetaSound, Log, TEXT("CortexMetaSound module starting up"));

	ICortexCommandRegistry& Registry =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
		.GetCommandRegistry();

	Registry.RegisterDomain(
		TEXT("metasound"),
		TEXT("Cortex MetaSound"),
		TEXT("1.0.0"),
		MakeShared<FCortexMetaSoundCommandHandler>()
	);

	UE_LOG(LogCortexMetaSound, Log, TEXT("CortexMetaSound registered with CortexCore"));
}

void FCortexMetaSoundModule::ShutdownModule()
{
	UE_LOG(LogCortexMetaSound, Log, TEXT("CortexMetaSound module shutting down"));
}

IMPLEMENT_MODULE(FCortexMetaSoundModule, CortexMetaSound)
