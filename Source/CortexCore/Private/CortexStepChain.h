#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

class FCortexCommandRouter;

/**
 * core.run_steps: dispatches a list of commands and waits one after another on the core ticker and answers once.
 * Every step goes through the router like a command of its own, so deferred commands work and each keeps its
 * own undo entry. The ticker owns the chain; a step's deferred callback only holds it weakly.
 */
class FCortexStepChain : public TSharedFromThis<FCortexStepChain>
{
public:
	/** Checks the shape of every step, then answers deferred and runs the first step on the next tick. */
	static FCortexCommandResult Start(
		FCortexCommandRouter& Router,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback Callback);

	/**
	 * A command sent with `observe`: the command, then a settle or wait, answered as the command's reply
	 * plus what changed. Params still hold observe.
	 */
	static FCortexCommandResult StartObserved(
		FCortexCommandRouter& Router,
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback Callback);

private:
	struct FStep
	{
		FString Command;
		TSharedPtr<FJsonObject> Params;
		/** Reply path to the value the step must answer with; null when the step states none. */
		TSharedPtr<FJsonObject> Expect;
		/** Real seconds that pass before the step, also while the game is paused. A step without a command only does that. */
		double DelaySeconds = 0.0;
	};

	/** Ties the chain to the request that asked and starts ticking it. */
	static FCortexCommandResult Launch(
		const TSharedRef<FCortexStepChain>& Chain,
		FCortexCommandRouter& Router,
		FDeferredResponseCallback Callback,
		double BudgetSeconds);

	bool Tick(float DeltaTime);
	void Dispatch();
	void OnStepResult(int32 StepIndex, FCortexCommandResult Result);
	/** Appends the entry of the current step, moves to the next one and finishes the chain when it was the last. */
	void Record(const FCortexCommandResult& Result);
	void Finish();
	/** True once the server has answered or dropped the request: disconnect, transport timeout, pause or stop. */
	bool IsRequestRetired() const;
	/** The editor log's newest cursor, or -1 when no log reader is registered. */
	int64 ReadLogCursor() const;

	FCortexCommandRouter* Router = nullptr;
	TWeakPtr<bool> RouterAlive;
	TArray<FStep> Steps;
	TArray<TSharedPtr<FJsonValue>> Results;
	FDeferredResponseCallback Callback;
	FCortexCommandResult Arrived;
	/** The current step's Expect with its $steps references resolved. */
	TSharedPtr<FJsonObject> ResolvedExpect;
	TArray<FCortexCommandResult> StepResults;
	/** Set for an observed command: runs right before the first step, in the same frame. */
	TFunction<void()> BeforeFirstStep;
	/** Set for an observed command: builds the answer instead of the run_steps result list. */
	TFunction<FCortexCommandResult(const TArray<FCortexCommandResult>&)> Compose;

	/** Server ids of the request that started the chain; both 0 when no server dispatched it. */
	int32 DeferredId = 0;
	uint32 ClientId = 0;

	double StartTime = 0.0;
	double Deadline = 0.0;
	double StepStartTime = 0.0;
	double DelayUntil = 0.0;
	/** Log position before the latest command step, where a following log_contains wait starts reading. */
	int64 LogCursor = -1;
	int32 Index = 0;
	int32 FailedIndex = INDEX_NONE;
	bool bStopOnError = true;
	bool bNeedsLogCursor = false;
	bool bInFlight = false;
	bool bArrived = false;
	bool bDispatching = false;
	bool bTimedOut = false;
	bool bDone = false;
};
