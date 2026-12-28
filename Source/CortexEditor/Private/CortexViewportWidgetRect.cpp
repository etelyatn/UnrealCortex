#include "CortexViewportWidgetRect.h"
#include "CortexTypes.h"

namespace
{
FCortexViewportWidgetRectResolver GCortexViewportWidgetRectResolver;
}

void FCortexViewportWidgetRect::SetResolver(FCortexViewportWidgetRectResolver InResolver)
{
	GCortexViewportWidgetRectResolver = MoveTemp(InResolver);
}

bool FCortexViewportWidgetRect::Resolve(const FString& Ref, FIntRect& OutViewportRect, FCortexCommandResult& OutError)
{
	if (!GCortexViewportWidgetRectResolver)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			TEXT("Cropping to a widget needs the CortexUMG module"));
		return false;
	}
	return GCortexViewportWidgetRectResolver(Ref, OutViewportRect, OutError);
}
