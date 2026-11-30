#pragma once

#include "CoreMinimal.h"
#include "CortexCoreDelegates.h"

/**
 * core.reload_asset inspection for embedded Widget Blueprint templates.
 *
 * Before the reload, records every loaded template of each reloaded Widget Blueprint's class (outer asset path +
 * widget name) through FCortexBPEmbeddedTemplates::Capture. After the reload, a template that no longer resolves
 * to a loaded widget is reported as null: the outer's panel slot kept its position but lost its content, and
 * compiling or saving that outer in this session would persist the loss. Read-only: never loads, dirties, or saves.
 */
class FCortexBPEmbeddedReloadObserver : public FCortexAssetReloadObserver
{
public:
	static TSharedPtr<FCortexAssetReloadObserver> Create();

	virtual void CaptureBeforeReload(const TArray<FString>& AssetObjectPaths) override;
	virtual TSharedPtr<FJsonObject> BuildAfterReloadReport() override;

private:
	struct FWatch
	{
		FString ReloadedAsset;
		FString OuterAsset;
		FString WidgetName;
	};

	TArray<FWatch> Watches;
};
