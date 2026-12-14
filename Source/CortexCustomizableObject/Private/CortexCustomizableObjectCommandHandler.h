#pragma once

#include "CoreMinimal.h"
#include "ICortexDomainHandler.h"

namespace CortexCO
{
	class FCortexCOJobRegistry;
}

class FCortexCustomizableObjectCommandHandler : public ICortexDomainHandler
{
public:
	FCortexCustomizableObjectCommandHandler();
	virtual ~FCortexCustomizableObjectCommandHandler();

	virtual FCortexCommandResult Execute(
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback = nullptr) override;

	virtual TArray<FCortexCommandInfo> GetSupportedCommands() const override;

	void Shutdown();

private:
	TSharedPtr<CortexCO::FCortexCOJobRegistry> JobRegistry;
};
