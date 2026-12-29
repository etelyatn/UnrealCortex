#include "CortexStepChain.h"

#include "Containers/Ticker.h"
#include "CortexCommandRouter.h"
#include "CortexEngineCompat.h"
#include "CortexTcpServer.h"

namespace
{
	constexpr double DefaultChainSeconds = 60.0;
	constexpr double MaxChainSeconds = 600.0;
	/** How much longer the server waits than the chain, so the chain's own partial answer arrives first. */
	constexpr double ResponseMarginSeconds = 5.0;

	const TCHAR* const WaitCommand = TEXT("qa.wait_for");

	bool IsLogWaitWithoutCursor(const FString& Command, const TSharedPtr<FJsonObject>& Params)
	{
		FString Type;
		return Command == WaitCommand
			&& Params->TryGetStringField(TEXT("type"), Type)
			&& Type == TEXT("log_contains")
			&& !Params->HasField(TEXT("since_cursor"));
	}

	/** A successful reply can still say that the step did not do its job. */
	bool IsUnsatisfied(const TSharedPtr<FJsonObject>& Data, FString& OutCode, FString& OutMessage)
	{
		bool bValue = false;
		if (!Data.IsValid())
		{
			return false;
		}
		if (Data->TryGetBoolField(TEXT("condition_met"), bValue) && !bValue)
		{
			OutCode = CortexErrorCodes::ConditionTimeout;
			OutMessage = TEXT("The wait condition was not met before its timeout");
			return true;
		}
		if (Data->TryGetBoolField(TEXT("passed"), bValue) && !bValue)
		{
			OutCode = CortexErrorCodes::AssertionFailed;
			OutMessage = TEXT("The assertion did not pass");
			return true;
		}
		if (Data->TryGetBoolField(TEXT("arrived"), bValue) && !bValue)
		{
			OutCode = CortexErrorCodes::NavigationFailed;
			OutMessage = TEXT("The pawn did not arrive");
			return true;
		}
		if (Data->TryGetBoolField(TEXT("refused"), bValue) && bValue)
		{
			OutCode = CortexErrorCodes::InteractionFailed;
			OutMessage = TEXT("The interaction was refused");
			return true;
		}
		return false;
	}

	/** One-shot operations that generic batches refuse, refused as steps for the same reason. */
	bool MustBeDispatchedDirectly(const FString& Command, const TSharedPtr<FJsonObject>& Params)
	{
		if (Command == TEXT("replay.start_replay") || Command == TEXT("automation.run_tests"))
		{
			return true;
		}
		bool bFix = false;
		bool bDryRun = false;
		Params->TryGetBoolField(TEXT("fix"), bFix);
		Params->TryGetBoolField(TEXT("dry_run"), bDryRun);
		return Command == TEXT("core.validate_assets") && bFix && !bDryRun;
	}

	FCortexCommandResult ShapeError(int32 StepIndex, const TCHAR* Problem)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("steps[%d]: %s"), StepIndex, Problem));
	}
}

FCortexCommandResult FCortexStepChain::Start(
	FCortexCommandRouter& Router,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback Callback)
{
	const TArray<TSharedPtr<FJsonValue>>* StepsArray = nullptr;
	if (!Params.IsValid() || !Params->TryGetArrayField(TEXT("steps"), StepsArray))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required param: steps (array)"));
	}
	for (const auto& Field : Params->Values)
	{
		const FString Name = CortexEngineCompat::JsonKeyToString(Field.Key);
		if (Name != TEXT("steps") && Name != TEXT("stop_on_error") && Name != TEXT("timeout_seconds"))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("run_steps does not accept param '%s'; it takes steps, stop_on_error and timeout_seconds"), *Name));
		}
	}
	if (StepsArray->IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidInvocationShape, TEXT("run_steps requires at least one step"));
	}
	if (StepsArray->Num() > FCortexCommandRouter::MaxBatchSize)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::BatchLimitExceeded,
			FString::Printf(TEXT("%d steps exceed the maximum of %d"), StepsArray->Num(), FCortexCommandRouter::MaxBatchSize));
	}

	double BudgetSeconds = DefaultChainSeconds;
	if (Params->HasField(TEXT("timeout_seconds"))
		&& (!Params->TryGetNumberField(TEXT("timeout_seconds"), BudgetSeconds)
			|| !(BudgetSeconds > 0.0 && BudgetSeconds <= MaxChainSeconds)))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidValue,
			FString::Printf(TEXT("timeout_seconds must be above 0 and at most %.0f"), MaxChainSeconds));
	}

	const TSharedRef<FCortexStepChain> Chain = MakeShared<FCortexStepChain>();
	const TSharedPtr<FJsonValue> StopOnError = Params->TryGetField(TEXT("stop_on_error"));
	if (StopOnError.IsValid())
	{
		if (StopOnError->Type != EJson::Boolean)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue, TEXT("stop_on_error is a boolean"));
		}
		Chain->bStopOnError = StopOnError->AsBool();
	}

	for (int32 StepIndex = 0; StepIndex < StepsArray->Num(); ++StepIndex)
	{
		const TSharedPtr<FJsonObject>* StepObject = nullptr;
		if (!(*StepsArray)[StepIndex].IsValid() || !(*StepsArray)[StepIndex]->TryGetObject(StepObject))
		{
			return ShapeError(StepIndex, TEXT("a step is an object"));
		}
		for (const auto& Field : (*StepObject)->Values)
		{
			const FString Name = CortexEngineCompat::JsonKeyToString(Field.Key);
			if (Name != TEXT("command") && Name != TEXT("params") && Name != TEXT("wait"))
			{
				return ShapeError(StepIndex, TEXT("a step is {command, params} or {wait}"));
			}
		}
		const bool bHasCommand = (*StepObject)->HasField(TEXT("command"));
		const bool bHasWait = (*StepObject)->HasField(TEXT("wait"));
		if (bHasCommand == bHasWait || (bHasWait && (*StepObject)->HasField(TEXT("params"))))
		{
			return ShapeError(StepIndex, TEXT("a step is {command, params} or {wait}"));
		}

		FStep& Step = Chain->Steps.AddDefaulted_GetRef();
		const TSharedPtr<FJsonObject>* StepParams = nullptr;
		if (bHasWait)
		{
			Step.Command = WaitCommand;
			if (!(*StepObject)->TryGetObjectField(TEXT("wait"), StepParams))
			{
				return ShapeError(StepIndex, TEXT("wait is an object of qa.wait_for params"));
			}
		}
		else
		{
			if (!(*StepObject)->TryGetStringField(TEXT("command"), Step.Command) || Step.Command.IsEmpty())
			{
				return ShapeError(StepIndex, TEXT("command is a non-empty string"));
			}
			if ((*StepObject)->HasField(TEXT("params")) && !(*StepObject)->TryGetObjectField(TEXT("params"), StepParams))
			{
				return ShapeError(StepIndex, TEXT("params is an object"));
			}
		}

		FString Name = Step.Command;
		Name.RemoveFromStart(TEXT("core."));
		if (Name == TEXT("batch") || Name == TEXT("batch_query") || Name == TEXT("run_steps"))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::BatchRecursionBlocked,
				FString::Printf(TEXT("steps[%d]: %s cannot be a step"), StepIndex, *Step.Command));
		}
		Step.Params = StepParams != nullptr ? *StepParams : MakeShared<FJsonObject>();
		if (MustBeDispatchedDirectly(Step.Command, Step.Params))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("steps[%d]: %s is a one-shot operation; dispatch it directly, not inside run_steps"),
					StepIndex, *Step.Command));
		}
		Chain->bNeedsLogCursor |= IsLogWaitWithoutCursor(Step.Command, Step.Params);
	}

	if (!Callback)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("run_steps answers after its steps have run, so it cannot run inside a batch or on a route without a deferred answer"));
	}

	Chain->Router = &Router;
	Chain->RouterAlive = Router.AliveToken;
	Chain->Callback = MoveTemp(Callback);
	Chain->StartTime = FPlatformTime::Seconds();
	Chain->Deadline = Chain->StartTime + BudgetSeconds;
	if (Router.TcpServer != nullptr)
	{
		Chain->DeferredId = Router.TcpServer->GetDispatchingDeferredId();
		Chain->ClientId = Router.TcpServer->GetDispatchingClientId();
	}

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
		[Chain](float DeltaTime)
		{
			return Chain->Tick(DeltaTime);
		}));

	FCortexCommandResult Accepted;
	Accepted.bSuccess = true;
	Accepted.bIsDeferred = true;
	Accepted.DeferredTimeoutSeconds = BudgetSeconds + ResponseMarginSeconds;
	return Accepted;
}

bool FCortexStepChain::Tick(float DeltaTime)
{
	// A step that pumps the ticker itself must not start the next one underneath it.
	if (bDispatching)
	{
		return true;
	}
	if (bDone || !RouterAlive.IsValid() || IsRequestRetired())
	{
		bDone = true;
		return false;
	}
	if (bArrived)
	{
		// The next step starts on a later tick, so a frame passes after an input before it is checked.
		bArrived = false;
		Record(Arrived);
		return !bDone;
	}

	if (FPlatformTime::Seconds() >= Deadline)
	{
		bTimedOut = true;
		if (bInFlight)
		{
			bInFlight = false;
			bStopOnError = true;
			Record(FCortexCommandRouter::Error(
				CortexErrorCodes::Timeout, TEXT("The run_steps timeout_seconds elapsed while this step was running")));
		}
		if (!bDone)
		{
			Finish();
		}
		return false;
	}

	if (!bInFlight)
	{
		Dispatch();
	}
	return !bDone;
}

void FCortexStepChain::Dispatch()
{
	const FStep& Step = Steps[Index];
	StepStartTime = FPlatformTime::Seconds();
	TGuardValue<bool> DispatchingGuard(bDispatching, true);

	// The step runs for the connection that asked, so input it injects is released if that client leaves.
	TOptional<FCortexTcpServer::FDispatchClientScope> ClientScope;
	if (Router->TcpServer != nullptr)
	{
		ClientScope.Emplace(*Router->TcpServer, ClientId);
	}

	if (bNeedsLogCursor && (LogCursor < 0 || Step.Command != WaitCommand))
	{
		LogCursor = ReadLogCursor();
	}

	TSharedPtr<FJsonObject> Params = FCortexCommandRouter::DeepCopyJsonObject(Step.Params);
	FString RefError;
	if (!FCortexCommandRouter::ResolveObjectRefs(Params, Results, Index, RefError))
	{
		Record(FCortexCommandRouter::Error(CortexErrorCodes::BatchRefResolutionFailed, RefError));
		return;
	}
	if (LogCursor >= 0 && IsLogWaitWithoutCursor(Step.Command, Params))
	{
		Params->SetNumberField(TEXT("since_cursor"), static_cast<double>(LogCursor));
	}

	// Set before the call: a handler may invoke the callback before it returns.
	bInFlight = true;
	const FCortexCommandResult Result = Router->Execute(Step.Command, Params,
		[WeakChain = AsWeak(), StepIndex = Index](FCortexCommandResult StepResult)
		{
			if (const TSharedPtr<FCortexStepChain> Chain = WeakChain.Pin())
			{
				Chain->OnStepResult(StepIndex, MoveTemp(StepResult));
			}
		});

	if (!Result.bIsDeferred)
	{
		bInFlight = false;
		bArrived = false;
		Record(Result);
	}
}

void FCortexStepChain::OnStepResult(int32 StepIndex, FCortexCommandResult Result)
{
	if (bDone || !bInFlight || StepIndex != Index)
	{
		return;
	}
	bInFlight = false;
	bArrived = true;
	Arrived = MoveTemp(Result);
}

void FCortexStepChain::Record(const FCortexCommandResult& Result)
{
	const TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
	Entry->SetNumberField(TEXT("index"), Index);
	Entry->SetStringField(TEXT("command"), Steps[Index].Command);
	Entry->SetNumberField(TEXT("timing_ms"), (FPlatformTime::Seconds() - StepStartTime) * 1000.0);

	FString ErrorCode = Result.ErrorCode;
	FString ErrorMessage = Result.ErrorMessage;
	const bool bSucceeded = Result.bSuccess && !IsUnsatisfied(Result.Data, ErrorCode, ErrorMessage);
	Entry->SetBoolField(TEXT("success"), bSucceeded);
	if (Result.bSuccess && Result.Data.IsValid())
	{
		Entry->SetObjectField(TEXT("data"), Result.Data);
	}
	if (!Result.Warnings.IsEmpty())
	{
		TArray<TSharedPtr<FJsonValue>> Warnings;
		for (const FString& Warning : Result.Warnings)
		{
			Warnings.Add(MakeShared<FJsonValueString>(Warning));
		}
		Entry->SetArrayField(TEXT("warnings"), Warnings);
	}
	if (!bSucceeded)
	{
		Entry->SetStringField(TEXT("error_code"), ErrorCode);
		Entry->SetStringField(TEXT("error_message"), ErrorMessage);
		if (Result.ErrorDetails.IsValid())
		{
			Entry->SetObjectField(TEXT("details"), Result.ErrorDetails);
		}
		if (FailedIndex == INDEX_NONE)
		{
			FailedIndex = Index;
		}
	}
	Results.Add(MakeShared<FJsonValueObject>(Entry));
	++Index;

	if (Index >= Steps.Num() || (!bSucceeded && bStopOnError))
	{
		Finish();
	}
}

void FCortexStepChain::Finish()
{
	bDone = true;

	const TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("results"), Results);
	Data->SetNumberField(TEXT("count"), Results.Num());
	Data->SetNumberField(TEXT("total_steps"), Steps.Num());
	Data->SetBoolField(TEXT("succeeded"), !bTimedOut && FailedIndex == INDEX_NONE && Results.Num() == Steps.Num());
	if (FailedIndex != INDEX_NONE)
	{
		Data->SetNumberField(TEXT("failed_index"), FailedIndex);
	}
	Data->SetBoolField(TEXT("timed_out"), bTimedOut);
	Data->SetNumberField(TEXT("total_timing_ms"), (FPlatformTime::Seconds() - StartTime) * 1000.0);

	const FDeferredResponseCallback Answer = MoveTemp(Callback);
	Answer(FCortexCommandRouter::Success(Data));
}

bool FCortexStepChain::IsRequestRetired() const
{
	return DeferredId != 0
		&& (Router->TcpServer == nullptr || !Router->TcpServer->IsDeferredPending(DeferredId));
}

int64 FCortexStepChain::ReadLogCursor() const
{
	const TSharedRef<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetBoolField(TEXT("count_only"), true);
	Params->SetNumberField(TEXT("since_seconds"), -1);
	const FCortexCommandResult Result = Router->Execute(TEXT("editor.get_recent_logs"), Params);

	double Cursor = -1.0;
	if (Result.bSuccess && Result.Data.IsValid())
	{
		Result.Data->TryGetNumberField(TEXT("latest_cursor"), Cursor);
	}
	return static_cast<int64>(Cursor);
}
