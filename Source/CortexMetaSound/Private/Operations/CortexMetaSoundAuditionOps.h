#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

namespace CortexMetaSound
{
	/** Plays a source for a bounded window and answers deferred after cleanup. */
	FCortexCommandResult Audition(
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback);
} // namespace CortexMetaSound
