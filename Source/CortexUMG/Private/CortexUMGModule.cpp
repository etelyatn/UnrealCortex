#include "CortexUMGModule.h"
#include "CortexCoreModule.h"
#include "ICortexCommandRegistry.h"
#include "CortexUMGCommandHandler.h"
#include "Operations/CortexUMGLiveWidgetOps.h"
#include "CortexViewportWidgetRect.h"

DEFINE_LOG_CATEGORY(LogCortexUMG);

void FCortexUMGModule::StartupModule()
{
    UE_LOG(LogCortexUMG, Log, TEXT("CortexUMG module starting up"));

    ICortexCommandRegistry& Registry =
        FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
        .GetCommandRegistry();

    Registry.RegisterDomain(
        TEXT("umg"),
        TEXT("Cortex UMG"),
        TEXT("1.0.1"),
        MakeShared<FCortexUMGCommandHandler>()
    );

    FCortexViewportWidgetRect::SetResolver(&FCortexUMGLiveWidgetOps::ResolveViewportRect);

    UE_LOG(LogCortexUMG, Log, TEXT("CortexUMG registered with CortexCore"));
}

void FCortexUMGModule::ShutdownModule()
{
    FCortexViewportWidgetRect::SetResolver(nullptr);
    FCortexUMGLiveWidgetOps::Shutdown();
    UE_LOG(LogCortexUMG, Log, TEXT("CortexUMG module shutting down"));
}

IMPLEMENT_MODULE(FCortexUMGModule, CortexUMG)
