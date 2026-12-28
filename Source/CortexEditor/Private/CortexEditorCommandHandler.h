#pragma once

#include "CoreMinimal.h"
#include "ICortexDomainHandler.h"

class FCortexEditorPIEState;
class FCortexEditorLogCapture;

class FCortexEditorCommandHandler : public ICortexDomainHandler
{
public:
	FCortexEditorCommandHandler();
	virtual ~FCortexEditorCommandHandler() override;

	virtual FCortexCommandResult Execute(
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback = nullptr
	) override;

	virtual TArray<FCortexCommandInfo> GetSupportedCommands() const override;

	/** Names the connection whose command runs, so that its pending input ends with it and no other's does. */
	void SetClientIdProvider(TFunction<uint32()> Provider);
	void OnTcpClientDisconnected(uint32 ClientId);

private:
	TSharedPtr<FCortexEditorPIEState> PIEState;
	TUniquePtr<FCortexEditorLogCapture> LogCapture;
	TFunction<uint32()> ClientIdProvider;
};
