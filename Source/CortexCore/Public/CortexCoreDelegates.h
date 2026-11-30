// Source/CortexCore/Public/CortexCoreDelegates.h
#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * Optional inspection bound by a domain module around core.reload_asset.
 *
 * Core cannot link UMG, so a domain that knows which loaded objects depend on the reloaded assets captures that
 * state before the packages are replaced and reports the objects left stale or null afterwards. The observer is
 * read-only: it must not load, dirty, or save anything.
 */
class CORTEXCORE_API FCortexAssetReloadObserver
{
public:
	virtual ~FCortexAssetReloadObserver() = default;

	/** Called before the reload with the resolved object paths of the assets whose packages will be reloaded. */
	virtual void CaptureBeforeReload(const TArray<FString>& AssetObjectPaths) = 0;

	/**
	 * Called after the reload. Returns { owners: [{reloaded_asset, asset_path, widget_name, null}], ... }, or null
	 * when nothing is affected. An owner entry names a loaded asset whose dependent object no longer resolves.
	 */
	virtual TSharedPtr<FJsonObject> BuildAfterReloadReport() = 0;
};

/** One per reload command: a factory so the report has no cross-command state. */
DECLARE_DELEGATE_RetVal(TSharedPtr<FCortexAssetReloadObserver>, FOnCortexCreateAssetReloadObserver);


/**
 * Generic domain progress notification.
 * Domains fire this with their name and a JSON payload.
 * UI modules subscribe and filter by domain name.
 */
DECLARE_MULTICAST_DELEGATE_TwoParams(
    FOnCortexDomainProgress,
    const FName& /* DomainName */,
    const TSharedPtr<FJsonObject>& /* ProgressData */
);
