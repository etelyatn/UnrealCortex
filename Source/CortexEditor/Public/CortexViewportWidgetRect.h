#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

/**
 * Lets editor.capture_screenshot crop to a live widget ref without CortexEditor depending on the module
 * that owns the refs (CortexUMG registers the resolver).
 */
using FCortexViewportWidgetRectResolver =
	TFunction<bool(const FString& Ref, FIntRect& OutViewportRect, FCortexCommandResult& OutError)>;

struct CORTEXEDITOR_API FCortexViewportWidgetRect
{
	static void SetResolver(FCortexViewportWidgetRectResolver InResolver);
	/** Fills the widget's rectangle in PIE viewport pixels, or the refusal. Requires PIE. */
	static bool Resolve(const FString& Ref, FIntRect& OutViewportRect, FCortexCommandResult& OutError);
};
