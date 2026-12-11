#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

/** Standalone UCurveFloat/UCurveVector/UCurveLinearColor reads and key writes (issue 356). */
class FCortexDataCurveAssetOps
{
public:
	static FCortexCommandResult GetCurve(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SetCurveKeys(const TSharedPtr<FJsonObject>& Params);
};
