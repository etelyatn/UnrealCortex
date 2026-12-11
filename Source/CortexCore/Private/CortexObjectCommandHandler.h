#pragma once

#include "CoreMinimal.h"
#include "ICortexDomainHandler.h"

/**
 * Command handler for the generic `object` domain.
 */
class CORTEXCORE_API FCortexObjectCommandHandler : public ICortexDomainHandler
{
public:
	virtual FCortexCommandResult Execute(
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback = nullptr) override;

	virtual TArray<FCortexCommandInfo> GetSupportedCommands() const override;
};
