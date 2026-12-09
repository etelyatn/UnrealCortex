#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

/**
 * PIE world-space UWidgetComponent pointer interaction operations.
 */
class FCortexQAWidgetOps
{
public:
	static FCortexCommandResult InteractWidget(const TSharedPtr<FJsonObject>& Params);
	static void Shutdown();
};
