#include "CortexCustomizableObjectModule.h"

#include "CortexCoreModule.h"
#include "CortexCustomizableObjectCommandHandler.h"
#include "ICortexCommandRegistry.h"

DEFINE_LOG_CATEGORY(LogCortexCustomizableObject);

void FCortexCustomizableObjectModule::StartupModule()
{
	UE_LOG(LogCortexCustomizableObject, Log, TEXT("CortexCustomizableObject module starting up"));

	ICortexCommandRegistry& Registry =
		FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
		.GetCommandRegistry();

	Registry.RegisterDomain(
		TEXT("customizable_object"),
		TEXT("Cortex CustomizableObject"),
		TEXT("1.0.0"),
		MakeShared<FCortexCustomizableObjectCommandHandler>()
	);

	UE_LOG(LogCortexCustomizableObject, Log, TEXT("CortexCustomizableObject registered with CortexCore"));
}

void FCortexCustomizableObjectModule::ShutdownModule()
{
	UE_LOG(LogCortexCustomizableObject, Log, TEXT("CortexCustomizableObject module shutting down"));
}

IMPLEMENT_MODULE(FCortexCustomizableObjectModule, CortexCustomizableObject)
