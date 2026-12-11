#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

class FCortexBPTimelineOps
{
public:
	static FCortexCommandResult ConfigureTimeline(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetTimeline(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult ExtractTimelineCurve(const TSharedPtr<FJsonObject>& Params);
};
