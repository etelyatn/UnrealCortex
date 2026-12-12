#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

/**
 * Shader statistics for a material or material instance, read from the same exported engine
 * accessors the Material Editor Stats panel uses.
 */
class FCortexMaterialStatisticsOps
{
public:
	static FCortexCommandResult GetStatistics(const TSharedPtr<FJsonObject>& Params);
};
