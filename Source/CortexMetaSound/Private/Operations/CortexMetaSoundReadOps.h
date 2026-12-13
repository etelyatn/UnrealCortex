#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Operations/CortexMetaSoundTypes.h"

class UObject;

namespace CortexMetaSound
{
	/** Pages array shared by reads, creates and page refusals. */
	TArray<TSharedPtr<FJsonValue>> MakePagesJson(const TArray<FPageRef>& Pages);

	/**
	 * Canonical page document: nodes with pins/defaults, edges, graph inputs/outputs, pages,
	 * source format/one-shot and the write fingerprint. Document order is preserved.
	 */
	TSharedPtr<FJsonObject> BuildGraphDocument(UObject* Asset, const FPageRef& Page);

	FCortexCommandResult GetGraph(const TSharedPtr<FJsonObject>& Params);
} // namespace CortexMetaSound
