#include "Audio/CortexQASoundRecorder.h"
#include "ActiveSound.h"
#include "Sound/SoundBase.h"

FCortexQASoundRecorder& FCortexQASoundRecorder::Get()
{
	static FCortexQASoundRecorder Instance;
	return Instance;
}

bool FCortexQASoundRecorder::Start(const double InDurationSeconds, const int32 InMaxEvents)
{
	FScopeLock ScopeLock(&Lock);
	if (bActive)
	{
		return false;
	}
	bActive = true;
	StartSeconds = FPlatformTime::Seconds();
	DurationSeconds = InDurationSeconds;
	MaxEvents = InMaxEvents;
	DroppedCount = 0;
	bWindowEnded = false;
	SeenPlayOrders.Reset();
	Events.Reset();
	return true;
}

bool FCortexQASoundRecorder::Stop(FCortexQASoundRecording& OutRecording)
{
	FScopeLock ScopeLock(&Lock);
	if (!bActive)
	{
		return false;
	}
	const double Now = FPlatformTime::Seconds() - StartSeconds;
	OutRecording.ElapsedSeconds = Now;
	OutRecording.bWindowEnded = bWindowEnded || (DurationSeconds > 0.0 && Now > DurationSeconds);
	OutRecording.DroppedCount = DroppedCount;
	OutRecording.Events = MoveTemp(Events);
	bActive = false;
	SeenPlayOrders.Reset();
	return true;
}

void FCortexQASoundRecorder::OnSoundStarted(const FActiveSound& ActiveSound)
{
	FScopeLock ScopeLock(&Lock);
	if (!bActive)
	{
		return;
	}
	const double Elapsed = FPlatformTime::Seconds() - StartSeconds;
	if (DurationSeconds > 0.0 && Elapsed > DurationSeconds)
	{
		bWindowEnded = true;
		return;
	}
	// A virtualized loop that becomes audible again is announced again with the same play order.
	bool bAlreadySeen = false;
	SeenPlayOrders.Add(ActiveSound.GetPlayOrder(), &bAlreadySeen);
	if (bAlreadySeen)
	{
		return;
	}
	if (Events.Num() >= MaxEvents)
	{
		++DroppedCount;
		return;
	}

	FCortexQARecordedSound& Event = Events.AddDefaulted_GetRef();
	Event.TimeSeconds = Elapsed;
	Event.PlayOrder = ActiveSound.GetPlayOrder();
	Event.WorldId = ActiveSound.GetWorldID();
	Event.World = ActiveSound.GetWeakWorld();
	const USoundBase* Sound = ActiveSound.GetSound();
	Event.Sound = Sound != nullptr ? Sound->GetPathName() : FString();
	Event.Owner = ActiveSound.GetOwnerName();
	Event.AudioComponent = ActiveSound.GetAudioComponentName();
}
