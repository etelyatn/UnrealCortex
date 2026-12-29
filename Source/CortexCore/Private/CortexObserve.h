#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

class FCortexCommandRouter;

/** The `observe` request of an input or UI action. */
struct FCortexObserveSpec
{
	/** Real seconds after the action; used when there is no Wait. */
	double SettleSeconds = 0.3;
	/** qa.wait_for params, instead of the settle. */
	TSharedPtr<FJsonObject> Wait;
	/** How long the wait or settle may take. */
	double BudgetSeconds = 0.3;
};

/**
 * What `observe` adds to an action: the difference between two compact live trees and the errors and
 * warnings logged in between. Screen, log and condition are read by command name, so CortexCore depends
 * on no domain module.
 */
class FCortexObserve
{
public:
	/** Refuses anything but {settle} or {wait}, before the action runs. */
	static bool Parse(const TSharedPtr<FJsonValue>& Value, FCortexObserveSpec& OutSpec, FCortexCommandResult& OutError);

	/** The refusal of a wait condition that can never be evaluated; a success otherwise. */
	static FCortexCommandResult CheckWait(FCortexCommandRouter& Router, const TSharedPtr<FJsonObject>& Wait);

	static FCortexCommandResult ReadScreen(FCortexCommandRouter& Router);

	/**
	 * The reply of the observed action: StepResults are the action and, when it got that far, the wait or
	 * settle. A failed or refused action answers as it did on its own.
	 */
	static FCortexCommandResult Compose(
		FCortexCommandRouter& Router,
		const TArray<FCortexCommandResult>& StepResults,
		const FCortexCommandResult& ScreenBefore,
		int64 LogCursor);
};
