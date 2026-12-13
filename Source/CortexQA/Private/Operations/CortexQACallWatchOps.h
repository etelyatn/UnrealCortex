#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

/** qa.start_call_watch / qa.stop_call_watch: record calls of chosen UFunctions on live objects. */
class FCortexQACallWatchOps
{
public:
	static FCortexCommandResult StartCallWatch(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult StopCallWatch(const TSharedPtr<FJsonObject>& Params);
};
