#pragma once

#include "CoreMinimal.h"
#include "CortexEngineCompat.h"
#include "CortexEditorCPUThrottleBypass.h"
#include "CortexTypes.h"
#include "Containers/Ticker.h"
#include "HAL/ThreadSafeBool.h"
#include "InputCoreTypes.h"

class UEnhancedInputLocalPlayerSubsystem;
class UInputAction;

enum class ECortexPIEState : uint8
{
	Stopped,
	Starting,
	Playing,
	Paused,
	Stopping
};

class FCortexEditorPIEState
{
public:
	FCortexEditorPIEState();
	~FCortexEditorPIEState();

	void BindDelegates();
	void UnbindDelegates();

	ECortexPIEState GetState() const { return State; }
	// Entering Starting is the boundary of a new play request and advances PlayRequestGeneration.
	// Entering Stopped releases the CPU throttle bypass held for a Cortex-started session.
	void SetState(ECortexPIEState NewState);
	// Marks the play request this tracker is about to start as Cortex-started: the editor's
	// background CPU throttle stays off until the tracker returns to Stopped.
	void HoldCPUThrottleBypass();

	bool IsInTransition() const;
	bool IsActive() const;

	static FString StateToString(ECortexPIEState InState);

	uint32 RegisterPendingCallback(FDeferredResponseCallback&& Callback);
	void CompletePendingCallback(uint32 CallbackId, const FCortexCommandResult& Result);
	void CompletePendingCallbacks(const FCortexCommandResult& Result);
	uint32 RegisterPendingInputCallback(FDeferredResponseCallback&& Callback);
	void CompletePendingInputCallback(uint32 CallbackId, const FCortexCommandResult& Result);
	void CompletePendingInputCallbacks(const FCortexCommandResult& Result);
	void RegisterInputTickerHandle(FTSTicker::FDelegateHandle Handle);
	void CancelAllInputTickers();

	// --- Releases of injected presses ------------------------------------------------------------
	// A click, a tap or a sequence presses now and releases on a later tick. The release is also
	// recorded here, so that input a closed connection cancels leaves nothing pressed.
	//
	// Records a release that is still to come. Key is the pressed key, or EKeys::Invalid for a pointer
	// press, which no key command takes over. Returns the id to forget it by.
	uint32 AddPendingInputRelease(const FKey& Key, TFunction<void()>&& Release);
	// Call when the release is dispatched, or when the caller may keep the key pressed.
	void ForgetPendingInputRelease(uint32 ReleaseId);
	// Call when a command that presses or releases the key by itself takes over.
	void ForgetPendingInputReleasesOfKey(const FKey& Key);
	// Cancels all input as CancelAllInputTickers does, but keeps the recorded releases and schedules
	// them for the core ticker. They run widget and game code, so they must not run inside the caller.
	void CancelInputForClosedConnection();

	TSharedRef<FThreadSafeBool> GetInputCancelToken() const { return InputCancelToken; }
	void OnPIEEnded();

	// --- Session-owned continuous input injections -------------------------------------------
	// The PIE session owns each Cortex-started continuous Enhanced Input injection by weak
	// subsystem/action identity plus a monotone run generation. The owner is the only actor that
	// stops them, so replace/stop/teardown invalidation can never touch a successor run or a
	// game-managed injection. A timed run is answered at start; its stop timer only ends the run.
	//
	// InvalidateContinuousInputRun stops the owned native injection and cancels its stop timer.
	// Safe when the action is unowned.
	void InvalidateContinuousInputRun(const UInputAction* Action);
	// True when this session owns a live continuous run for the exact weak subsystem/action pair.
	bool OwnsContinuousInputRunForSubsystem(
		const UInputAction* Action,
		const UEnhancedInputLocalPlayerSubsystem* Subsystem) const;
	// Stops and forgets an owned run. Returns false when the action is unowned (nothing changed).
	bool StopOwnedContinuousInputRun(const UInputAction* Action);
	// Records a freshly started owned run. Callers must have invalidated the prior run first.
	// DelaySeconds is the already validated native float delay. Returns the new run generation.
	uint32 TrackContinuousInputRun(
		UEnhancedInputLocalPlayerSubsystem* Subsystem,
		const UInputAction* Action,
		bool bTimed,
		float DelaySeconds);

	// True while owned runs/tickers are being torn down; new input admission is rejected so a
	// cancellation callback can never install a successor run the cleanup would not own.
	bool IsInputAdmissionBlocked() const { return bInputAdmissionBlocked; }

	// --- Scoped owned-end handling -------------------------------------------------------------
	// A scoped end retires only the owned instance; a foreign instance may still be running, so the
	// global state machine and the session-wide cancellation token/pending callbacks are left alone.
	// Public entry point so the engine capability's scoped lifecycle (and its tests) can drive it by
	// exact identity instead of the targetless global PIE events.
	void HandleScopedPIELifecycle(const FCortexScopedPIESnapshot& Snapshot);
	// Stops only this session's owned continuous injections/tickers. Deliberately neither flips
	// InputCancelToken nor calls CompletePendingInputCallbacks: those are session-wide and may
	// belong to a surviving foreign owner.
	void CancelOwnedInputForScopedEnd();

private:
	struct FContinuousInputRun
	{
		TWeakObjectPtr<UEnhancedInputLocalPlayerSubsystem> Subsystem;
		TWeakObjectPtr<const UInputAction> Action;
		uint32 Generation = 0;
		FTSTicker::FDelegateHandle TimerHandle;
	};

	void HandleContinuousInputTimerElapsed(const TWeakObjectPtr<const UInputAction>& ActionKey, uint32 Generation);
	void StopNativeContinuousInjection(const FContinuousInputRun& Run);

	struct FPendingInputRelease
	{
		FKey Key;
		TFunction<void()> Release;
	};

	void CancelInput(bool bKeepReleases);
	void SchedulePendingInputReleases();

	void CompletePendingSuccess();

	void HandlePrePIEStarted(bool bIsSimulating);
	void HandlePostPIEStarted(bool bIsSimulating);
	void HandlePausePIE(bool bIsSimulating);
	void HandleResumePIE(bool bIsSimulating);
	void HandlePrePIEEnded(bool bIsSimulating);
	void HandleEndPIE(bool bIsSimulating);
	void HandleCancelPIE();

	ECortexPIEState State = ECortexPIEState::Stopped;
	TMap<uint32, FDeferredResponseCallback> PendingCallbacks;
	uint32 NextCallbackId = 0;  // Wraps at UINT32_MAX; collision unreachable in practice
	TMap<uint32, FDeferredResponseCallback> PendingInputCallbacks;
	uint32 NextInputCallbackId = 0;  // Wraps at UINT32_MAX; collision unreachable in practice

	// Monotone identity of the play request this tracker currently follows.  Bumped whenever a
	// request begins, i.e. on entering Starting from any other state (Cortex start_pie/restart_pie
	// or an engine-initiated PreBeginPIE); repeat Starting notifications for the same request do
	// not bump it.  HandleCancelPIE() arms its deferred cleanup for one generation, and
	// UEditorEngine::EndPlayMap() broadcasts CancelPIE unconditionally after EndPIE (PlayLevel.cpp
	// ~670/1014), so without this correlation a completed stop would terminate a start request that
	// was queued after it.
	uint32 PlayRequestGeneration = 0;

	// Handle for the deferred OnPIEEnded() ticker scheduled by HandleCancelPIE().
	// Calling UE_LOG from within a CancelPIE delegate broadcast that is itself fired
	// inside RequestPlaySession() or CancelRequestPlaySession() can deadlock with
	// engine-internal locks.  We defer state cleanup to the next tick instead.
	// Only one cleanup is ever pending: a new cancellation re-arms this single handle.
	FTSTicker::FDelegateHandle CancelDeferHandle;
	TArray<FTSTicker::FDelegateHandle> InputTickerHandles;
	TSharedRef<FThreadSafeBool> InputCancelToken = MakeShared<FThreadSafeBool>(false);
	TMap<uint32, FPendingInputRelease> PendingInputReleases;
	uint32 NextInputReleaseId = 0;  // Wraps at UINT32_MAX; collision unreachable in practice

	/** Subscription to the engine capability's scoped lifecycle; invalid on unsupported engines. */
	FDelegateHandle ScopedLifecycleDelegateHandle;

	// Per-action owned continuous injections; keyed by the actual (weak) action. Generation is
	// monotone across the session so a stale stop timer can never act on a successor run.
	TMap<TWeakObjectPtr<const UInputAction>, FContinuousInputRun> ContinuousInputRuns;
	uint32 ContinuousInputRunGeneration = 0;
	bool bInputAdmissionBlocked = false;

	/** Held from a Cortex start_pie admission until this tracker returns to Stopped. */
	TUniquePtr<FCortexEditorCPUThrottleBypassLease> CPUThrottleBypass;
};
