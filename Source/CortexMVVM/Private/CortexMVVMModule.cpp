#include "CortexMVVMModule.h"

#include "CortexCoreModule.h"
#include "CortexMVVMCommandHandler.h"
#include "ICortexCommandRegistry.h"

DEFINE_LOG_CATEGORY(LogCortexMVVM);

void FCortexMVVMModule::StartupModule()
{
	UE_LOG(LogCortexMVVM, Log, TEXT("CortexMVVM module starting up"));

	ICortexCommandRegistry& Registry =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
		.GetCommandRegistry();

	Registry.RegisterDomain(
		TEXT("mvvm"),
		TEXT("Cortex MVVM"),
		TEXT("1.0.0"),
		MakeShared<FCortexMVVMCommandHandler>()
	);

	UE_LOG(LogCortexMVVM, Log, TEXT("CortexMVVM registered with CortexCore"));
}

void FCortexMVVMModule::ShutdownModule()
{
	UE_LOG(LogCortexMVVM, Log, TEXT("CortexMVVM module shutting down"));
}

IMPLEMENT_MODULE(FCortexMVVMModule, CortexMVVM)
