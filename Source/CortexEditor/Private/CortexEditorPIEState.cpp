#include "CortexEditorPIEState.h"
#include "CortexEditorModule.h"
#include "Containers/Ticker.h"
#include "Editor.h"
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "RenderingThread.h"

namespace
{
FCortexCommandResult MakeContinuousInputCancellationResult()
{
	FCortexCommandResult Result;
	Result.bSuccess = false;
	Result.ErrorCode = TEXT("OperationCancelled");
	Result.ErrorMessage = TEXT("Continuous input injection cancelled");
	return Result;
}
}

FCortexEditorPIEState::FCortexEditorPIEState()
{
}

FCortexEditorPIEState::~FCortexEditorPIEState()
{
	CancelAllInputTickers();

	// If HandleCancelPIE deferred OnPIEEnded() but the ticker hasn't fired yet,
	// run cleanup now so pending callbacks are completed and state is consistent.
	if (CancelDeferHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(CancelDeferHandle);
		CancelDeferHandle.Reset();
		OnPIEEnded();
	}
	UnbindDelegates();
}

void FCortexEditorPIEState::BindDelegates()
{
	FEditorDelegates::PreBeginPIE.AddRaw(this, &FCortexEditorPIEState::HandlePrePIEStarted);
	FEditorDelegates::PostPIEStarted.AddRaw(this, &FCortexEditorPIEState::HandlePostPIEStarted);
	FEditorDelegates::PausePIE.AddRaw(this, &FCortexEditorPIEState::HandlePausePIE);
	FEditorDelegates::ResumePIE.AddRaw(this, &FCortexEditorPIEState::HandleResumePIE);
	FEditorDelegates::PrePIEEnded.AddRaw(this, &FCortexEditorPIEState::HandlePrePIEEnded);
	FEditorDelegates::EndPIE.AddRaw(this, &FCortexEditorPIEState::HandleEndPIE);
	FEditorDelegates::CancelPIE.AddRaw(this, &FCortexEditorPIEState::HandleCancelPIE);

	// Scoped owned ends are target-identifying: observe them so the owned input resources are retired
	// without touching a surviving foreign instance. Repository engines without the capability return
	// an invalid handle and register nothing, so the global path above remains authoritative there.
	ScopedLifecycleDelegateHandle = CortexEngineCompat::ObserveScopedPIELifecycle(
		[this](const FCortexScopedPIESnapshot& Snapshot)
		{
			HandleScopedPIELifecycle(Snapshot);
		});
}

void FCortexEditorPIEState::UnbindDelegates()
{
	FEditorDelegates::PreBeginPIE.RemoveAll(this);
	FEditorDelegates::PostPIEStarted.RemoveAll(this);
	FEditorDelegates::PausePIE.RemoveAll(this);
	FEditorDelegates::ResumePIE.RemoveAll(this);
	FEditorDelegates::PrePIEEnded.RemoveAll(this);
	FEditorDelegates::EndPIE.RemoveAll(this);
	FEditorDelegates::CancelPIE.RemoveAll(this);
	CortexEngineCompat::RemoveScopedPIELifecycleObserver(ScopedLifecycleDelegateHandle);
	ScopedLifecycleDelegateHandle.Reset();
}

void FCortexEditorPIEState::SetState(ECortexPIEState NewState)
{
	// Starting from any other state is a new play request: either this tracker's own
	// start_pie/restart_pie, or an engine-initiated PreBeginPIE.  Repeated Starting notifications for
	// the same request (PreBeginPIE arriving after start_pie already moved us to Starting) must not
	// advance the generation, otherwise a legitimate CancelPIE cleanup armed for the request just
	// begun would be discarded as superseded.
	if (NewState == ECortexPIEState::Starting && State != ECortexPIEState::Starting)
	{
		++PlayRequestGeneration;
	}

	UE_LOG(LogCortexEditor, Log, TEXT("PIE state: %s -> %s"),
		*StateToString(State), *StateToString(NewState));
	State = NewState;
	if (State == ECortexPIEState::Stopped)
	{
		CPUThrottleBypass.Reset();
	}
}

void FCortexEditorPIEState::HoldCPUThrottleBypass()
{
	if (!CPUThrottleBypass.IsValid())
	{
		CPUThrottleBypass = MakeUnique<FCortexEditorCPUThrottleBypassLease>();
	}
}

bool FCortexEditorPIEState::IsInTransition() const
{
	return State == ECortexPIEState::Starting || State == ECortexPIEState::Stopping;
}

bool FCortexEditorPIEState::IsActive() const
{
	return State == ECortexPIEState::Playing || State == ECortexPIEState::Paused;
}

FString FCortexEditorPIEState::StateToString(ECortexPIEState InState)
{
	switch (InState)
	{
	case ECortexPIEState::Stopped:
		return TEXT("stopped");
	case ECortexPIEState::Starting:
		return TEXT("starting");
	case ECortexPIEState::Playing:
		return TEXT("playing");
	case ECortexPIEState::Paused:
		return TEXT("paused");
	case ECortexPIEState::Stopping:
		return TEXT("stopping");
	default:
		return TEXT("unknown");
	}
}

uint32 FCortexEditorPIEState::RegisterPendingCallback(FDeferredResponseCallback&& Callback)
{
	const uint32 Id = ++NextCallbackId;
	PendingCallbacks.Add(Id, MoveTemp(Callback));
	return Id;
}

void FCortexEditorPIEState::CompletePendingCallback(uint32 CallbackId, const FCortexCommandResult& Result)
{
	FDeferredResponseCallback Callback;
	if (PendingCallbacks.RemoveAndCopyValue(CallbackId, Callback))
	{
		Callback(Result);
	}
}

void FCortexEditorPIEState::CompletePendingCallbacks(const FCortexCommandResult& Result)
{
	TMap<uint32, FDeferredResponseCallback> CallbacksCopy = MoveTemp(PendingCallbacks);
	for (TPair<uint32, FDeferredResponseCallback>& Pair : CallbacksCopy)
	{
		Pair.Value(Result);
	}
}

uint32 FCortexEditorPIEState::RegisterPendingInputCallback(FDeferredResponseCallback&& Callback)
{
	const uint32 Id = ++NextInputCallbackId;
	PendingInputCallbacks.Add(Id, FPendingInputCallback{ InputClientId, MoveTemp(Callback) });
	return Id;
}

void FCortexEditorPIEState::CompletePendingInputCallback(uint32 CallbackId, const FCortexCommandResult& Result)
{
	FPendingInputCallback Pending;
	if (PendingInputCallbacks.RemoveAndCopyValue(CallbackId, Pending))
	{
		Pending.Callback(Result);
	}
}

void FCortexEditorPIEState::RegisterInputTickerHandle(FTSTicker::FDelegateHandle Handle)
{
	if (Handle.IsValid())
	{
		InputTickers.Add(FInputTicker{ InputClientId, Handle });
	}
}

FTSTicker::FDelegateHandle FCortexEditorPIEState::AddInputDelayTicker(FTickerDelegate&& Delegate, float DelaySeconds)
{
	if (DelaySeconds <= 0.0f)
	{
		return FTSTicker::GetCoreTicker().AddTicker(MoveTemp(Delegate), 0.0f);
	}

	return FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
		[Delegate = MoveTemp(Delegate), DelaySeconds, Elapsed = 0.0f, bFirstTick = true](float DeltaTime) mutable -> bool
		{
			if (bFirstTick)
			{
				bFirstTick = false;
				return true;
			}
			Elapsed += DeltaTime;
			return Elapsed < DelaySeconds ? true : Delegate.Execute(DeltaTime);
		}),
		0.0f);
}

void FCortexEditorPIEState::ForgetInputTicker(const FTSTicker::FDelegateHandle& Handle)
{
	InputTickers.RemoveAll([&Handle](const FInputTicker& Ticker) { return Ticker.Handle == Handle; });
}

TSharedRef<FThreadSafeBool> FCortexEditorPIEState::GetInputCancelToken()
{
	if (const TSharedRef<FThreadSafeBool>* const Existing = InputCancelTokens.Find(InputClientId))
	{
		return *Existing;
	}
	return InputCancelTokens.Add(InputClientId, MakeShared<FThreadSafeBool>(false));
}

uint32 FCortexEditorPIEState::AddPendingInputRelease(const FKey& Key, TFunction<void()>&& Release)
{
	const uint32 ReleaseId = NextInputReleaseId++;
	PendingInputReleases.Add(ReleaseId, FPendingInputRelease{ InputClientId, Key, MoveTemp(Release) });
	return ReleaseId;
}

void FCortexEditorPIEState::ForgetPendingInputRelease(const uint32 ReleaseId)
{
	PendingInputReleases.Remove(ReleaseId);
}

void FCortexEditorPIEState::ForgetPendingInputReleasesOfKey(const FKey& Key)
{
	for (auto It = PendingInputReleases.CreateIterator(); It; ++It)
	{
		if (It.Value().Key == Key)
		{
			It.RemoveCurrent();
		}
	}
}

void FCortexEditorPIEState::SchedulePendingInputReleases(const uint32 ClientId)
{
	const FInputClientScope ClientScope(*this, ClientId);
	for (const TPair<uint32, FPendingInputRelease>& Pending : PendingInputReleases)
	{
		if (Pending.Value.ClientId != ClientId)
		{
			continue;
		}
		RegisterInputTickerHandle(FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateLambda([this, ReleaseId = Pending.Key](float) -> bool
			{
				FPendingInputRelease Release;
				if (PendingInputReleases.RemoveAndCopyValue(ReleaseId, Release) && IsActive())
				{
					Release.Release();
				}
				return false;
			}),
			0.0f));
	}
}

void FCortexEditorPIEState::HoldMouseButton(const FKey& Button, FHeldMouseButton&& Held)
{
	HeldMouseButtons.Add(Button, MoveTemp(Held));
}

void FCortexEditorPIEState::MoveHeldMouseButtons(const FVector2D& ScreenPos)
{
	for (TPair<FKey, FHeldMouseButton>& Held : HeldMouseButtons)
	{
		Held.Value.ScreenPos = ScreenPos;
	}
}

void FCortexEditorPIEState::ForgetHeldMouseButton(const FKey& Button)
{
	FHeldMouseButton Held;
	if (HeldMouseButtons.RemoveAndCopyValue(Button, Held))
	{
		ForgetPendingInputRelease(Held.ReleaseId);
	}
}

void FCortexEditorPIEState::AbortHeldMouseButtons()
{
	// Moved out first: letting go runs widget code.
	const TMap<FKey, FHeldMouseButton> Aborted = MoveTemp(HeldMouseButtons);
	HeldMouseButtons.Reset();
	for (const TPair<FKey, FHeldMouseButton>& Held : Aborted)
	{
		ForgetPendingInputRelease(Held.Value.ReleaseId);
		Held.Value.Abort();
	}
}

void FCortexEditorPIEState::CancelAllInputTickers()
{
	CancelInput(TOptional<uint32>());
}

void FCortexEditorPIEState::CancelInputForClosedConnection(const uint32 ClientId)
{
	CancelInput(ClientId);
}

void FCortexEditorPIEState::CancelInput(const TOptional<uint32> ClosedClientId)
{
	// A cancellation callback must not be able to install a successor run that this cleanup would
	// not own; block all new input admission for the duration of the teardown.
	TGuardValue<bool> AdmissionBlock(bInputAdmissionBlocked, true);

	const auto IsCancelled = [&ClosedClientId](const uint32 ClientId)
	{
		return !ClosedClientId.IsSet() || ClosedClientId.GetValue() == ClientId;
	};

	for (auto It = InputCancelTokens.CreateIterator(); It; ++It)
	{
		if (IsCancelled(It.Key()))
		{
			*It.Value() = true;
			It.RemoveCurrent();
		}
	}

	// Owned native injections must be stopped synchronously before their tickers are removed,
	// otherwise a timed or indefinite Cortex injection would outlive its owner.
	TArray<FContinuousInputRun> RunsToStop;
	for (auto It = ContinuousInputRuns.CreateIterator(); It; ++It)
	{
		if (IsCancelled(It.Value().ClientId))
		{
			RunsToStop.Add(MoveTemp(It.Value()));
			It.RemoveCurrent();
		}
	}
	for (const FContinuousInputRun& Run : RunsToStop)
	{
		StopNativeContinuousInjection(Run);
	}

	InputTickers.RemoveAll([&IsCancelled](const FInputTicker& Ticker)
	{
		if (!IsCancelled(Ticker.ClientId))
		{
			return false;
		}
		FTSTicker::GetCoreTicker().RemoveTicker(Ticker.Handle);
		return true;
	});

	// Scheduled before the replies, so that a reply that ends the session drops the releases as well.
	if (ClosedClientId.IsSet())
	{
		SchedulePendingInputReleases(ClosedClientId.GetValue());
	}
	else
	{
		AbortHeldMouseButtons();
		PendingInputReleases.Reset();
	}

	// Any still-pending input callback belongs to input that is being cancelled: complete it exactly
	// once, even when its owned tickers/runs were already retired by an earlier scoped end. The callbacks
	// are moved out first, because completing one may re-enter the session and change the map.
	TArray<FDeferredResponseCallback> CallbacksToAnswer;
	for (auto It = PendingInputCallbacks.CreateIterator(); It; ++It)
	{
		if (IsCancelled(It.Value().ClientId))
		{
			CallbacksToAnswer.Add(MoveTemp(It.Value().Callback));
			It.RemoveCurrent();
		}
	}
	const FCortexCommandResult Cancellation = MakeContinuousInputCancellationResult();
	for (const FDeferredResponseCallback& Callback : CallbacksToAnswer)
	{
		Callback(Cancellation);
	}
}

void FCortexEditorPIEState::StopNativeContinuousInjection(const FContinuousInputRun& Run)
{
	UEnhancedInputLocalPlayerSubsystem* Subsystem = Run.Subsystem.Get();
	const UInputAction* Action = Run.Action.Get();
	if (Subsystem != nullptr && Action != nullptr)
	{
		Subsystem->StopContinuousInputInjectionForAction(Action);
	}
}

void FCortexEditorPIEState::InvalidateContinuousInputRun(const UInputAction* Action)
{
	if (Action == nullptr)
	{
		return;
	}

	const TWeakObjectPtr<const UInputAction> Key(Action);
	FContinuousInputRun* Existing = ContinuousInputRuns.Find(Key);
	if (Existing == nullptr)
	{
		return;
	}

	FContinuousInputRun Run = MoveTemp(*Existing);
	ContinuousInputRuns.Remove(Key);

	// Native resources are released before their stop timer, matching CancelAllInputTickers.
	StopNativeContinuousInjection(Run);

	if (Run.TimerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(Run.TimerHandle);
		ForgetInputTicker(Run.TimerHandle);
	}
}

bool FCortexEditorPIEState::OwnsContinuousInputRunForSubsystem(
	const UInputAction* Action,
	const UEnhancedInputLocalPlayerSubsystem* Subsystem) const
{
	if (Action == nullptr || Subsystem == nullptr)
	{
		return false;
	}

	const FContinuousInputRun* Run = ContinuousInputRuns.Find(TWeakObjectPtr<const UInputAction>(Action));
	return Run != nullptr && Run->Subsystem.Get() == Subsystem;
}

bool FCortexEditorPIEState::StopOwnedContinuousInputRun(const UInputAction* Action)
{
	if (Action == nullptr || !ContinuousInputRuns.Contains(TWeakObjectPtr<const UInputAction>(Action)))
	{
		return false;
	}

	InvalidateContinuousInputRun(Action);
	return true;
}

uint32 FCortexEditorPIEState::TrackContinuousInputRun(
	UEnhancedInputLocalPlayerSubsystem* Subsystem,
	const UInputAction* Action,
	bool bTimed,
	float DelaySeconds)
{
	const TWeakObjectPtr<const UInputAction> Key(Action);
	FContinuousInputRun& Run = ContinuousInputRuns.FindOrAdd(Key);
	Run.Subsystem = Subsystem;
	Run.Action = Action;
	Run.Generation = ++ContinuousInputRunGeneration;
	Run.ClientId = InputClientId;
	Run.TimerHandle.Reset();

	if (bTimed)
	{
		const uint32 Generation = Run.Generation;
		const FTSTicker::FDelegateHandle Handle = AddInputDelayTicker(
			FTickerDelegate::CreateLambda([this, Key, Generation](float) -> bool
			{
				HandleContinuousInputTimerElapsed(Key, Generation);
				return false;
			}),
			DelaySeconds);
		Run.TimerHandle = Handle;
		RegisterInputTickerHandle(Handle);
	}

	return Run.Generation;
}

void FCortexEditorPIEState::HandleContinuousInputTimerElapsed(
	const TWeakObjectPtr<const UInputAction>& ActionKey,
	uint32 Generation)
{
	FContinuousInputRun* Existing = ContinuousInputRuns.Find(ActionKey);
	if (Existing == nullptr || Existing->Generation != Generation)
	{
		// A stale stop timer must never touch the run that succeeded it.
		return;
	}

	FContinuousInputRun Run = MoveTemp(*Existing);
	ContinuousInputRuns.Remove(ActionKey);

	// One-shot ticker is being removed by the ticker system as we run; drop our bookkeeping
	// handle and stop the injection the timer was guarding. The start request was already
	// answered, so no caller is notified.
	ForgetInputTicker(Run.TimerHandle);
	StopNativeContinuousInjection(Run);
}

void FCortexEditorPIEState::OnPIEEnded()
{
	CancelAllInputTickers();
	SetState(ECortexPIEState::Stopped);

	// Input callbacks already completed with OperationCancelled by CancelAllInputTickers() above.
	// Only general PIE callbacks (start_pie, stop_pie) need PIETerminated here.
	FCortexCommandResult ErrorResult;
	ErrorResult.bSuccess = false;
	ErrorResult.ErrorCode = CortexErrorCodes::PIETerminated;
	ErrorResult.ErrorMessage = TEXT("PIE session ended while command was pending");
	CompletePendingCallbacks(ErrorResult);
}

void FCortexEditorPIEState::CompletePendingSuccess()
{
	FCortexCommandResult SuccessResult;
	SuccessResult.bSuccess = true;
	SuccessResult.Data = MakeShared<FJsonObject>();
	SuccessResult.Data->SetStringField(TEXT("state"), StateToString(State));
	CompletePendingCallbacks(SuccessResult);
}

void FCortexEditorPIEState::HandlePrePIEStarted(bool bIsSimulating)
{
	(void)bIsSimulating;
	SetState(ECortexPIEState::Starting);
}

void FCortexEditorPIEState::HandlePostPIEStarted(bool bIsSimulating)
{
	(void)bIsSimulating;
	SetState(ECortexPIEState::Playing);
	CompletePendingSuccess();
}

void FCortexEditorPIEState::HandlePausePIE(bool bIsSimulating)
{
	(void)bIsSimulating;
	SetState(ECortexPIEState::Paused);
}

void FCortexEditorPIEState::HandleResumePIE(bool bIsSimulating)
{
	(void)bIsSimulating;
	SetState(ECortexPIEState::Playing);
}

void FCortexEditorPIEState::HandlePrePIEEnded(bool bIsSimulating)
{
	(void)bIsSimulating;
	SetState(ECortexPIEState::Stopping);

	// While the PIE widgets still exist: Slate would keep a held button pressed past the session.
	AbortHeldMouseButtons();

	// Ending in-viewport PIE checks that only the level viewport still holds the play viewport, but the render
	// thread pins the window's game viewport while it draws it (FSlateRHIRenderer::DrawWindow_RenderThread).
	// A draw still in flight at that check ends the editor, so no render work may be left when teardown starts.
	FlushRenderingCommands();
}

void FCortexEditorPIEState::HandleEndPIE(bool bIsSimulating)
{
	(void)bIsSimulating;

	// Cancel input tickers early so they cannot fire during PIE teardown.
	// OnPIEEnded() calls CancelAllInputTickers() again, but that is a safe no-op,
	// because nothing is pending any more.
	CancelAllInputTickers();

	if (State == ECortexPIEState::Stopping)
	{
		SetState(ECortexPIEState::Stopped);
		CompletePendingSuccess();
		return;
	}
	OnPIEEnded();
}

void FCortexEditorPIEState::HandleCancelPIE()
{
	// Nothing may be logged or mutated synchronously here.  CancelPIE can be broadcast from inside
	// RequestPlaySession()/CancelRequestPlaySession() while the engine holds internal locks, and a
	// UE_LOG from this stack (SetState logs) can deadlock against them.
	//
	// EndPlayMap() broadcasts CancelPIE unconditionally after EndPIE, so most cancellations are
	// follow-ups to a session that HandleEndPIE() already finished.  A start request issued in the
	// meantime must not be terminated by such a stale cancellation, so the cleanup is armed for the
	// generation of the request that was current when the cancel arrived and is dropped if a newer
	// request has begun by the time it runs.  A cancellation of the request still in flight keeps
	// the same generation and is applied (PIE_TERMINATED), matching engine PIE-start rejections.
	const uint32 CancelledGeneration = PlayRequestGeneration;

	// Coalesce duplicate cancellations onto a single ticker.  Keeping the earliest armed cleanup
	// when a later cancellation belongs to a newer request would drop the later one, and simply
	// overwriting the handle would leak the previous raw-this ticker.
	if (CancelDeferHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(CancelDeferHandle);
		CancelDeferHandle.Reset();
	}

	CancelDeferHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateLambda([this, CancelledGeneration](float) mutable
		{
			CancelDeferHandle.Reset();

			if (PlayRequestGeneration != CancelledGeneration)
			{
				UE_LOG(LogCortexEditor, Log,
					TEXT("PIE cancel ignored: superseded by a newer play request (generation %u -> %u)"),
					CancelledGeneration, PlayRequestGeneration);
				return false;
			}

			UE_LOG(LogCortexEditor, Log, TEXT("PIE cancelled"));
			OnPIEEnded();
			return false;
		}));
}

void FCortexEditorPIEState::HandleScopedPIELifecycle(const FCortexScopedPIESnapshot& Snapshot)
{
	// Only the owned instance's ending retires owned resources; the Ended transition needs nothing
	// here, and non-ending phases are ignored.
	if (Snapshot.Phase != ECortexScopedPIEPhase::Ending)
	{
		return;
	}

	// Deliberately does NOT change the global state machine: with a surviving foreign instance the
	// editor is still in PIE, and only the engine's final/global end may report PIE stopped.
	CancelOwnedInputForScopedEnd();
}

void FCortexEditorPIEState::CancelOwnedInputForScopedEnd()
{
	// A cancellation callback must not install a successor run this cleanup would not own.
	TGuardValue<bool> AdmissionBlock(bInputAdmissionBlocked, true);

	// Move owned state out before anything can invoke a deferred response: completing a callback may
	// re-enter the session and mutate the containers we would otherwise be iterating.
	TMap<TWeakObjectPtr<const UInputAction>, FContinuousInputRun> RunsToStop = MoveTemp(ContinuousInputRuns);
	TArray<FInputTicker> TickersToRemove = MoveTemp(InputTickers);
	AbortHeldMouseButtons();
	PendingInputReleases.Reset();

	// Owned native injections are stopped synchronously before their tickers are removed, so an
	// owned continuous injection can never outlive its owner.
	for (TPair<TWeakObjectPtr<const UInputAction>, FContinuousInputRun>& Pair : RunsToStop)
	{
		StopNativeContinuousInjection(Pair.Value);
	}

	for (const FInputTicker& Ticker : TickersToRemove)
	{
		FTSTicker::GetCoreTicker().RemoveTicker(Ticker.Handle);
	}

	// Session-wide pending callers (inject_input_sequence) are deliberately left to the global end.
}
