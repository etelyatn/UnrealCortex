#include "CortexSequencerModule.h"

#include "CortexCoreModule.h"
#include "CortexSequencerCommandHandler.h"
#include "ICortexCommandRegistry.h"

DEFINE_LOG_CATEGORY(LogCortexSequencer);

void FCortexSequencerModule::StartupModule()
{
	UE_LOG(LogCortexSequencer, Log, TEXT("CortexSequencer module starting up"));

	ICortexCommandRegistry& Registry =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
		.GetCommandRegistry();

	Registry.RegisterDomain(
		TEXT("sequencer"),
		TEXT("Cortex Sequencer"),
		TEXT("1.0.0"),
		MakeShared<FCortexSequencerCommandHandler>()
	);

	UE_LOG(LogCortexSequencer, Log, TEXT("CortexSequencer registered with CortexCore"));
}

void FCortexSequencerModule::ShutdownModule()
{
	UE_LOG(LogCortexSequencer, Log, TEXT("CortexSequencer module shutting down"));
}

IMPLEMENT_MODULE(FCortexSequencerModule, CortexSequencer)
