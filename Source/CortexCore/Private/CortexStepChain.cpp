#include "CortexStepChain.h"

#include "Containers/Ticker.h"
#include "CortexCommandRouter.h"
#include "CortexEngineCompat.h"
#include "CortexObserve.h"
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

	/** The request of the chain that is dispatching a step; a chain started by that step ends with it. */
	int32 GOuterChainDeferredId = 0;

	/** A successful reply can still say that the step did not do its job. */
	bool IsUnsatisfied(const TSharedPtr<FJsonObject>& Data, FString& OutCode, FString& OutMessage)
	{
		bool bValue = false;
		if (!Data.IsValid())
		{
			return false;
		}
		const TSharedPtr<FJsonObject>* Changes = nullptr;
		// An observed command whose wait was not met, or whose settle or wait never finished.
		const bool bObservedUnmet = Data->TryGetObjectField(TEXT("changes"), Changes)
			&& (((*Changes)->TryGetBoolField(TEXT("condition_met"), bValue) && !bValue)
				|| (*Changes)->HasField(TEXT("timed_out")));
		if (bObservedUnmet || (Data->TryGetBoolField(TEXT("condition_met"), bValue) && !bValue))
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

	/** The value at a dot-separated path of object keys and array indices, or null when it is not there. */
	TSharedPtr<FJsonValue> FindByPath(const TSharedPtr<FJsonObject>& Data, const FString& Path)
	{
		TArray<FString> Segments;
		Path.ParseIntoArray(Segments, TEXT("."), false);
		TSharedPtr<FJsonValue> Value = MakeShared<FJsonValueObject>(Data);
		for (const FString& Segment : Segments)
		{
			const TSharedPtr<FJsonObject>* Object = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
			if (Value->TryGetObject(Object))
			{
				Value = (*Object)->TryGetField(Segment);
			}
			else if (Value->TryGetArray(Array))
			{
				const int64 Element = FCString::Atoi64(*Segment);
				const bool bIsIndex = !Segment.IsEmpty() && FChar::IsDigit(Segment[0]) && Segment.IsNumeric();
				Value = bIsIndex && Element < Array->Num() ? (*Array)[static_cast<int32>(Element)] : nullptr;
			}
			else
			{
				Value = nullptr;
			}
			if (!Value.IsValid())
			{
				break;
			}
		}
		return Value;
	}

	/** Same JSON type and value; numbers within tolerance, as qa.wait_for compares them. */
	bool MatchesExpected(const TSharedPtr<FJsonValue>& Expected, const TSharedPtr<FJsonValue>& Actual)
	{
		if (!Expected.IsValid() || !Actual.IsValid() || Expected->Type != Actual->Type)
		{
			return false;
		}
		switch (Expected->Type)
		{
		case EJson::Number:
			return FMath::IsNearlyEqual(Expected->AsNumber(), Actual->AsNumber(), static_cast<double>(KINDA_SMALL_NUMBER));
		case EJson::String:
			return Expected->AsString().Equals(Actual->AsString(), ESearchCase::CaseSensitive);
		case EJson::Boolean:
			return Expected->AsBool() == Actual->AsBool();
		case EJson::Array:
		{
			const TArray<TSharedPtr<FJsonValue>>& Left = Expected->AsArray();
			const TArray<TSharedPtr<FJsonValue>>& Right = Actual->AsArray();
			if (Left.Num() != Right.Num())
			{
				return false;
			}
			for (int32 Element = 0; Element < Left.Num(); ++Element)
			{
				if (!MatchesExpected(Left[Element], Right[Element]))
				{
					return false;
				}
			}
			return true;
		}
		case EJson::Object:
		{
			const TSharedPtr<FJsonObject> Left = Expected->AsObject();
			const TSharedPtr<FJsonObject> Right = Actual->AsObject();
			if (Left->Values.Num() != Right->Values.Num())
			{
				return false;
			}
			for (const auto& Field : Left->Values)
			{
				if (!MatchesExpected(Field.Value, Right->TryGetField(CortexEngineCompat::JsonKeyToString(Field.Key))))
				{
					return false;
				}
			}
			return true;
		}
		default:
			return true;
		}
	}

	/** The first expectation the reply data does not meet, as error details; null when all are met. */
	TSharedPtr<FJsonObject> FindUnmetExpectation(
		const TSharedPtr<FJsonObject>& Expect, const TSharedPtr<FJsonObject>& Data)
	{
		for (const auto& Field : Expect->Values)
		{
			const FString Path = CortexEngineCompat::JsonKeyToString(Field.Key);
			const TSharedPtr<FJsonValue> Actual = Data.IsValid() ? FindByPath(Data, Path) : nullptr;
			if (!MatchesExpected(Field.Value, Actual))
			{
				const TSharedRef<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("path"), Path);
				Details->SetField(TEXT("expected"), Field.Value);
				if (Actual.IsValid())
				{
					Details->SetField(TEXT("actual"), Actual);
				}
				return Details;
			}
		}
		return nullptr;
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
			if (Name != TEXT("command") && Name != TEXT("params") && Name != TEXT("wait") && Name != TEXT("expect"))
			{
				return ShapeError(StepIndex, TEXT("a step is {command, params, expect} or {wait}"));
			}
		}
		const bool bHasCommand = (*StepObject)->HasField(TEXT("command"));
		const bool bHasWait = (*StepObject)->HasField(TEXT("wait"));
		if (bHasCommand == bHasWait
			|| (bHasWait && ((*StepObject)->HasField(TEXT("params")) || (*StepObject)->HasField(TEXT("expect")))))
		{
			return ShapeError(StepIndex, TEXT("a step is {command, params, expect} or {wait}"));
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
			const TSharedPtr<FJsonObject>* Expect = nullptr;
			if ((*StepObject)->HasField(TEXT("expect")))
			{
				if (!(*StepObject)->TryGetObjectField(TEXT("expect"), Expect) || (*Expect)->Values.IsEmpty())
				{
					return ShapeError(StepIndex, TEXT("expect is a non-empty object of reply path to value"));
				}
				Step.Expect = *Expect;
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

	return Launch(Chain, Router, MoveTemp(Callback), BudgetSeconds);
}

FCortexCommandResult FCortexStepChain::StartObserved(
	FCortexCommandRouter& Router,
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback Callback)
{
	FCortexObserveSpec Spec;
	FCortexCommandResult Refusal;
	if (!FCortexObserve::Parse(Params->TryGetField(TEXT("observe")), Spec, Refusal))
	{
		return Refusal;
	}
	if (!Callback)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("observe answers after the screen settles, so it cannot run inside a batch or on a route without a deferred answer"));
	}
	if (Spec.Wait.IsValid())
	{
		const FCortexCommandResult Check = FCortexObserve::CheckWait(Router, Spec.Wait);
		if (!Check.bSuccess)
		{
			return Check;
		}
	}

	const TSharedRef<FCortexStepChain> Chain = MakeShared<FCortexStepChain>();
	FStep& Action = Chain->Steps.AddDefaulted_GetRef();
	Action.Command = Command;
	Action.Params = MakeShared<FJsonObject>();
	Action.Params->Values = Params->Values;
	Action.Params->RemoveField(TEXT("observe"));

	// A key tap answers before its release, which lands duration_ms later; the settle or wait starts after it.
	double PressSeconds = 0.0;
	FString KeyAction = TEXT("tap");
	Params->TryGetStringField(TEXT("action"), KeyAction);
	if (Command == TEXT("editor.inject_key") && KeyAction == TEXT("tap"))
	{
		double PressMs = 100.0;
		Params->TryGetNumberField(TEXT("duration_ms"), PressMs);
		PressSeconds = FMath::Clamp(PressMs / 1000.0, 0.0, MaxChainSeconds / 2.0);
	}

	FStep& After = Chain->Steps.AddDefaulted_GetRef();
	if (Spec.Wait.IsValid())
	{
		After.Command = WaitCommand;
		After.Params = Spec.Wait;
		After.DelaySeconds = PressSeconds;
		Chain->bNeedsLogCursor = IsLogWaitWithoutCursor(After.Command, After.Params);
	}
	else
	{
		After.DelaySeconds = Spec.SettleSeconds + PressSeconds;
	}

	struct FBefore
	{
		FCortexCommandResult Screen;
		int64 LogCursor = -1;
	};
	const TSharedRef<FBefore> Before = MakeShared<FBefore>();
	// The chain owns both functions, so a raw pointer to it cannot dangle.
	FCortexStepChain* const Self = &Chain.Get();
	Chain->BeforeFirstStep = [Self, Before]()
	{
		Before->Screen = FCortexObserve::ReadScreen(*Self->Router);
		Before->LogCursor = Self->ReadLogCursor();
	};
	Chain->Compose = [Self, Before](const TArray<FCortexCommandResult>& Results)
	{
		return FCortexObserve::Compose(*Self->Router, Results, Before->Screen, Before->LogCursor);
	};

	// The action itself gets the run_steps default on top of the settle or wait.
	const double BudgetSeconds = DefaultChainSeconds + Spec.BudgetSeconds + PressSeconds;
	return Launch(Chain, Router, MoveTemp(Callback), BudgetSeconds);
}

FCortexCommandResult FCortexStepChain::Launch(
	const TSharedRef<FCortexStepChain>& Chain,
	FCortexCommandRouter& Router,
	FDeferredResponseCallback Callback,
	const double BudgetSeconds)
{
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
	if (Chain->DeferredId == 0)
	{
		Chain->DeferredId = GOuterChainDeferredId;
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
			// An observed chain reports an unfinished settle or wait as timed_out, from its missing result.
			if (!Compose || Index == 0)
			{
				Record(FCortexCommandRouter::Error(CortexErrorCodes::Timeout, Compose
					? TEXT("The observed command did not answer in time")
					: TEXT("The run_steps timeout_seconds elapsed while this step was running")));
			}
		}
		if (!bDone)
		{
			Finish();
		}
		return false;
	}

	if (!bInFlight)
	{
		const FStep& Step = Steps[Index];
		if (DelayUntil <= 0.0 && Step.DelaySeconds > 0.0)
		{
			StepStartTime = FPlatformTime::Seconds();
			DelayUntil = StepStartTime + Step.DelaySeconds;
		}
		else if (FPlatformTime::Seconds() >= DelayUntil)
		{
			DelayUntil = 0.0;
			if (Step.Command.IsEmpty())
			{
				Record(FCortexCommandRouter::Success(MakeShared<FJsonObject>()));
			}
			else
			{
				Dispatch();
			}
		}
	}
	return !bDone;
}

void FCortexStepChain::Dispatch()
{
	const FStep& Step = Steps[Index];
	StepStartTime = FPlatformTime::Seconds();
	TGuardValue<bool> DispatchingGuard(bDispatching, true);
	TGuardValue<int32> ChainRequestGuard(GOuterChainDeferredId, DeferredId);

	// The step runs for the connection that asked, so input it injects is released if that client leaves.
	TOptional<FCortexTcpServer::FDispatchClientScope> ClientScope;
	if (Router->TcpServer != nullptr)
	{
		ClientScope.Emplace(*Router->TcpServer, ClientId);
	}

	if (Index == 0 && BeforeFirstStep)
	{
		BeforeFirstStep();
	}

	if (bNeedsLogCursor && (LogCursor < 0 || Step.Command != WaitCommand))
	{
		LogCursor = ReadLogCursor();
	}

	TSharedPtr<FJsonObject> Params = FCortexCommandRouter::DeepCopyJsonObject(Step.Params);
	FString RefError;
	TSharedPtr<FJsonObject> Expect = Step.Expect.IsValid()
		? FCortexCommandRouter::DeepCopyJsonObject(Step.Expect)
		: nullptr;
	if (!FCortexCommandRouter::ResolveObjectRefs(Params, Results, Index, RefError)
		|| (Expect.IsValid() && !FCortexCommandRouter::ResolveObjectRefs(Expect, Results, Index, RefError)))
	{
		Record(FCortexCommandRouter::Error(CortexErrorCodes::BatchRefResolutionFailed, RefError));
		return;
	}
	if (LogCursor >= 0 && IsLogWaitWithoutCursor(Step.Command, Params))
	{
		Params->SetNumberField(TEXT("since_cursor"), static_cast<double>(LogCursor));
	}

	ResolvedExpect = MoveTemp(Expect);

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
	TSharedPtr<FJsonObject> Details = Result.ErrorDetails;
	bool bSucceeded = Result.bSuccess && !IsUnsatisfied(Result.Data, ErrorCode, ErrorMessage);
	if (bSucceeded && ResolvedExpect.IsValid())
	{
		if (const TSharedPtr<FJsonObject> Unmet = FindUnmetExpectation(ResolvedExpect, Result.Data))
		{
			bSucceeded = false;
			ErrorCode = CortexErrorCodes::AssertionFailed;
			ErrorMessage = FString::Printf(
				TEXT("The reply does not hold the expected value at '%s'"), *Unmet->GetStringField(TEXT("path")));
			Details = Unmet;
		}
	}
	ResolvedExpect.Reset();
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
		if (Details.IsValid())
		{
			Entry->SetObjectField(TEXT("details"), Details);
		}
		if (FailedIndex == INDEX_NONE)
		{
			FailedIndex = Index;
		}
	}
	Results.Add(MakeShared<FJsonValueObject>(Entry));
	StepResults.Add(Result);
	++Index;

	if (Index >= Steps.Num() || (!bSucceeded && bStopOnError))
	{
		Finish();
	}
}

void FCortexStepChain::Finish()
{
	bDone = true;

	if (Compose)
	{
		const FDeferredResponseCallback ObservedAnswer = MoveTemp(Callback);
		ObservedAnswer(Compose(StepResults));
		return;
	}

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
