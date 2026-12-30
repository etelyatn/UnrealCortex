#include "CortexEditorModule.h"
#include "CortexCoreModule.h"
#include "CortexEditorCommandHandler.h"
#include "CortexPlaytestSaves.h"
#include "Operations/CortexEditorBlueprintDebuggerOps.h"
#include "Operations/CortexEditorCursorOps.h"
#include "Operations/CortexEditorStatsOps.h"
#include "Operations/CortexEditorPerfOps.h"

DEFINE_LOG_CATEGORY(LogCortexEditor);

void FCortexEditorModule::StartupModule()
{
	UE_LOG(LogCortexEditor, Log, TEXT("CortexEditor module starting up"));

	FCortexCoreModule& CoreModule =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"));

	ICortexCommandRegistry& Registry = CoreModule.GetCommandRegistry();

	auto Handler = MakeShared<FCortexEditorCommandHandler>();
	Registry.RegisterDomain(
		TEXT("editor"),
		TEXT("Cortex Editor"),
		TEXT("1.0.1"),
		Handler);

	Handler->SetClientIdProvider([&CoreModule]()
	{
		return CoreModule.GetDispatchingClientId();
	});
	CoreModule.SetClientDisconnectCallback([Handler](const uint32 ClientId)
	{
		Handler->OnTcpClientDisconnected(ClientId);
	});

	// BLUEPRINT_BREAKPOINT_HIT refusals name the Blueprint and node the debugger is stopped at.
	CoreModule.SetBlueprintPauseLocationProvider([]()
	{
		return FCortexEditorBlueprintDebuggerOps::DescribePauseLocation();
	});

	UE_LOG(LogCortexEditor, Log, TEXT("CortexEditor registered with CortexCore"));
}

void FCortexEditorModule::ShutdownModule()
{
	UE_LOG(LogCortexEditor, Log, TEXT("CortexEditor module shutting down"));

	if (FCortexCoreModule* CoreModule = FModuleManager::GetModulePtr<FCortexCoreModule>(TEXT("CortexCore")))
	{
		CoreModule->ClearBlueprintPauseLocationProvider();
	}
	FCortexEditorStatsOps::Shutdown();
	FCortexEditorPerfOps::Shutdown();
	FCortexEditorCursorOps::Shutdown();
	FCortexPlaytestSaves::Shutdown();
}

IMPLEMENT_MODULE(FCortexEditorModule, CortexEditor)
