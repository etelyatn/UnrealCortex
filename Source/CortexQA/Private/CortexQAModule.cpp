#include "CortexQAModule.h"
#include "CortexCoreModule.h"
#include "ICortexCommandRegistry.h"
#include "CortexQACommandHandler.h"
#include "Calls/CortexQACallWatcher.h"
#include "Operations/CortexQASnapshotOps.h"
#include "Operations/CortexQAWidgetOps.h"

DEFINE_LOG_CATEGORY(LogCortexQA);

void FCortexQAModule::StartupModule()
{
    UE_LOG(LogCortexQA, Log, TEXT("CortexQA module starting up"));

    ICortexCommandRegistry& Registry =
        FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
        .GetCommandRegistry();

    Registry.RegisterDomain(
        TEXT("qa"),
        TEXT("Cortex QA"),
        TEXT("1.0.1"),
        MakeShared<FCortexQACommandHandler>());

    FCortexQASnapshotOps::Startup();

    UE_LOG(LogCortexQA, Log, TEXT("CortexQA registered with CortexCore"));
}

void FCortexQAModule::ShutdownModule()
{
    FCortexQACallWatcher::Get().Shutdown();
    FCortexQAWidgetOps::Shutdown();
    FCortexQASnapshotOps::Shutdown();
    UE_LOG(LogCortexQA, Log, TEXT("CortexQA module shutting down"));
}

IMPLEMENT_MODULE(FCortexQAModule, CortexQA)
