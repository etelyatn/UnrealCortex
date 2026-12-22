#include "CortexAIModule.h"

#include "BehaviorTree/BlackboardData.h"
#include "CortexAICommandHandler.h"
#include "CortexCoreModule.h"
#include "ICortexCommandRegistry.h"

DEFINE_LOG_CATEGORY(LogCortexAI);

void FCortexAIModule::StartupModule()
{
	UE_LOG(LogCortexAI, Log, TEXT("CortexAI module starting up"));

	ICortexCommandRegistry& Registry =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
		.GetCommandRegistry();

	Registry.RegisterDomain(
		TEXT("ai"),
		TEXT("Cortex AI"),
		TEXT("1.0.0"),
		MakeShared<FCortexAICommandHandler>()
	);

	// Undo restores a blackboard without telling its loaded children, whose key ids would then collide.
	BlackboardChangedHandle = UBlackboardData::OnBlackboardDataChanged.AddLambda([](UBlackboardData* Blackboard)
	{
		Blackboard->PropagateKeyChangesToDerivedBlackboardAssets();
	});

	UE_LOG(LogCortexAI, Log, TEXT("CortexAI registered with CortexCore"));
}

void FCortexAIModule::ShutdownModule()
{
	UE_LOG(LogCortexAI, Log, TEXT("CortexAI module shutting down"));
	UBlackboardData::OnBlackboardDataChanged.Remove(BlackboardChangedHandle);
}

IMPLEMENT_MODULE(FCortexAIModule, CortexAI)
