#include "CortexNiagaraModule.h"

#include "CortexCoreModule.h"
#include "CortexNiagaraCommandHandler.h"
#include "ICortexCommandRegistry.h"

DEFINE_LOG_CATEGORY(LogCortexNiagara);

void FCortexNiagaraModule::StartupModule()
{
	UE_LOG(LogCortexNiagara, Log, TEXT("CortexNiagara module starting up"));

	ICortexCommandRegistry& Registry =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
		.GetCommandRegistry();

	Registry.RegisterDomain(
		TEXT("niagara"),
		TEXT("Cortex Niagara"),
		TEXT("1.0.0"),
		MakeShared<FCortexNiagaraCommandHandler>()
	);

	UE_LOG(LogCortexNiagara, Log, TEXT("CortexNiagara registered with CortexCore"));
}

void FCortexNiagaraModule::ShutdownModule()
{
	UE_LOG(LogCortexNiagara, Log, TEXT("CortexNiagara module shutting down"));
}

IMPLEMENT_MODULE(FCortexNiagaraModule, CortexNiagara)
