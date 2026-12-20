#pragma once

#include "CoreMinimal.h"

/** Automation-domain error codes that have no semantically exact CortexCore equivalent. */
namespace CortexAutomationErrorCodes
{
	static const FString AutomationBusy = TEXT("AUTOMATION_BUSY");
	static const FString JobAlreadyExists = TEXT("JOB_ALREADY_EXISTS");
	static const FString InvalidCursor = TEXT("INVALID_CURSOR");
}
