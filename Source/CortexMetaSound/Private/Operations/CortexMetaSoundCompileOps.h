#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Operations/CortexMetaSoundTypes.h"

class UObject;

namespace CortexMetaSound
{
	/** Structural compile report for one page, capped by DiagnosticLimit. Null when the page is missing. */
	TSharedPtr<FJsonObject> BuildCompileReport(
		UObject* Asset,
		const FPageRef& Page,
		int32 DiagnosticLimit);

	FCortexCommandResult Compile(const TSharedPtr<FJsonObject>& Params);
} // namespace CortexMetaSound
