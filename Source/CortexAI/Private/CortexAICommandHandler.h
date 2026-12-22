#pragma once

#include "CoreMinimal.h"
#include "ICortexDomainHandler.h"

/** `ai` domain: Behavior Tree, Blackboard and Environment Query assets. */
class FCortexAICommandHandler : public ICortexDomainHandler
{
public:
	virtual FCortexCommandResult Execute(
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback = nullptr) override;

	virtual TArray<FCortexCommandInfo> GetSupportedCommands() const override;
};
