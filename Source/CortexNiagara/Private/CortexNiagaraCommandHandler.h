#pragma once

#include "CoreMinimal.h"
#include "ICortexDomainHandler.h"

/** Routes niagara.* commands to the read and author operation families. */
class FCortexNiagaraCommandHandler : public ICortexDomainHandler
{
public:
	virtual FCortexCommandResult Execute(
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback = nullptr) override;

	virtual TArray<FCortexCommandInfo> GetSupportedCommands() const override;
};
