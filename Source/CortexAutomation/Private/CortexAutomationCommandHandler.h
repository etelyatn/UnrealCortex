#pragma once

#include "CoreMinimal.h"
#include "ICortexDomainHandler.h"

namespace CortexAutomation
{
	class ICortexAutomationBackend;
	class FCortexAutomationJobManager;
}

class FCortexAutomationCommandHandler : public ICortexDomainHandler
{
public:
	FCortexAutomationCommandHandler();
	FCortexAutomationCommandHandler(
		TSharedPtr<CortexAutomation::ICortexAutomationBackend> InBackend,
		TFunction<double()> InClock);
	virtual ~FCortexAutomationCommandHandler();

	virtual FCortexCommandResult Execute(
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback = nullptr) override;

	virtual TArray<FCortexCommandInfo> GetSupportedCommands() const override;

	void Shutdown();

private:
	TSharedPtr<CortexAutomation::FCortexAutomationJobManager> JobManager;
};
