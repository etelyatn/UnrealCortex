#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "UObject/Class.h"
#include "UObject/WeakObjectPtrTemplates.h"

class UObject;
struct FFrame;

/** One watched function reported back to the caller of start. */
struct FCortexQAWatchedFunction
{
	FString Path;
	bool bNative = false;
};

/** One recorded call. */
struct FCortexQARecordedCall
{
	int32 Order = 0;
	FName Function;
	FString Target;
	FString TargetClass;
	double TimeSeconds = 0.0;
	bool bHasWorld = false;
	double WorldTimeSeconds = 0.0;
	int64 Frame = 0;
	FString CallerObject;
	FString CallerFunction;
	TSharedPtr<FJsonObject> Args;
};

/** What stop returns: the stored calls and why some may be missing. */
struct FCortexQACallRecording
{
	TArray<FCortexQARecordedCall> Calls;
	int32 DroppedCount = 0;
	bool bWindowEnded = false;
	double ElapsedSeconds = 0.0;
	int64 StartFrame = 0;
};

/** A start request with the class or object already resolved. */
struct FCortexQACallWatchRequest
{
	TWeakObjectPtr<UClass> Class;
	TWeakObjectPtr<UObject> Object;
	TArray<FName> FunctionNames;
	double DurationSeconds = 0.0;
	int32 MaxEvents = 0;
};

/**
 * Process-wide call watch. A watched UFunction's native entry point (UFunction::Func) is replaced by a recording
 * thunk that serializes the arguments and forwards to the original entry point; stop restores it. Every UFunction
 * call that goes through UFunction::Invoke is seen: ProcessEvent (native code calling a UFUNCTION or a Blueprint
 * event) and script-VM calls to native functions. A script function called from script, and a direct C++ call, never
 * reach Invoke. All entry points run on the game thread; calls from other threads are forwarded unrecorded.
 */
class FCortexQACallWatcher
{
public:
	static FCortexQACallWatcher& Get();

	/** Validates the request, hooks every resolved function, begins recording. On failure nothing is hooked. */
	bool Start(const FCortexQACallWatchRequest& Request, TArray<FCortexQAWatchedFunction>& OutWatched, FString& OutErrorCode, FString& OutError);

	/** Ends the recording, restores every hooked function and moves the calls out. False when none is active. */
	bool Stop(FCortexQACallRecording& OutRecording);

	/** Module shutdown: restores hooked functions without returning data. */
	void Shutdown();

private:
	struct FHook
	{
		TWeakObjectPtr<UFunction> Function;
		FNativeFuncPtr Original = nullptr;
#if UE_BLUEPRINT_EVENTGRAPH_FASTCALLS
		UFunction* SavedEventGraphFunction = nullptr;
		int32 SavedEventGraphCallOffset = INDEX_NONE;
#endif
		bool bPatched = false;
	};

	static void RecordingThunk(UObject* Context, FFrame& Stack, RESULT_DECL);

	void Patch(UFunction* Function);
	void Unpatch(FHook& Hook);
	void UnpatchAllLocked();
	void Invoke(UObject* Context, FFrame& Stack, RESULT_DECL);
	bool Matches(const UObject* Target) const;

	FCriticalSection Lock;
	/** Entries are never removed: a call that already read the thunk pointer still needs its original entry point. */
	TMap<UFunction*, FHook> Hooks;
	bool bActive = false;
	double StartSeconds = 0.0;
	double DurationSeconds = 0.0;
	int32 MaxEvents = 0;
	int32 DroppedCount = 0;
	int32 NextOrder = 0;
	int64 StartFrame = 0;
	bool bWindowEnded = false;
	TWeakObjectPtr<UClass> ClassFilter;
	TWeakObjectPtr<UObject> ObjectFilter;
	TArray<FCortexQARecordedCall> Calls;
};
