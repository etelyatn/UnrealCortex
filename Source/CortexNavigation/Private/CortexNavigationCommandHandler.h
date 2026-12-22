#pragma once

#include "CoreMinimal.h"
#include "ICortexDomainHandler.h"

/** `nav` domain: read-only navigation queries against the editor or PIE world. */
class FCortexNavigationCommandHandler : public ICortexDomainHandler
{
public:
	virtual FCortexCommandResult Execute(
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback = nullptr) override;

	virtual TArray<FCortexCommandInfo> GetSupportedCommands() const override;
};
