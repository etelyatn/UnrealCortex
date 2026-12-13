#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "UObject/WeakObjectPtrTemplates.h"

struct FActiveSound;
class UWorld;

/** One sound start observed by the audio device. */
struct FCortexQARecordedSound
{
	double TimeSeconds = 0.0;
	uint32 PlayOrder = 0;
	uint32 WorldId = 0;
	TWeakObjectPtr<UWorld> World;
	FString Sound;
	FString Owner;
	FString AudioComponent;
};

/** What stop returns: the stored starts and why some may be missing. */
struct FCortexQASoundRecording
{
	TArray<FCortexQARecordedSound> Events;
	int32 DroppedCount = 0;
	bool bWindowEnded = false;
	double ElapsedSeconds = 0.0;
};

/**
 * Process-wide recording of sound starts. Started and stopped on the game thread; fed from the audio thread
 * by UCortexQASoundRecorderSubsystem. All state is guarded by one lock.
 */
class FCortexQASoundRecorder
{
public:
	static FCortexQASoundRecorder& Get();

	/** DurationSeconds <= 0 means no window. Returns false when a recording is already active. */
	bool Start(double DurationSeconds, int32 MaxEvents);

	/** Ends the recording and moves its events out. Returns false when none is active. */
	bool Stop(FCortexQASoundRecording& OutRecording);

	/** Audio thread: records one start unless inactive, outside the window, or already seen (same play order). */
	void OnSoundStarted(const FActiveSound& ActiveSound);

private:
	FCriticalSection Lock;
	bool bActive = false;
	double StartSeconds = 0.0;
	double DurationSeconds = 0.0;
	int32 MaxEvents = 0;
	int32 DroppedCount = 0;
	bool bWindowEnded = false;
	TSet<uint32> SeenPlayOrders;
	TArray<FCortexQARecordedSound> Events;
};
