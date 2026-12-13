// qa.start_sound_recording / qa.stop_sound_recording: records sound starts reported by the audio device
// (IActiveSoundUpdateInterface::NotifyActiveSoundCreated), including 2D one-shots that create no audio component.
// The tests drive the audio-engine subsystem directly with fixture FActiveSounds, so they need no audio device.

#include "Misc/AutomationTest.h"
#include "ActiveSound.h"
#include "CortexCommandRouter.h"
#include "CortexQACommandHandler.h"
#include "CortexTypes.h"
#include "Audio/CortexQASoundRecorderSubsystem.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Sound/SoundWave.h"
#include "UObject/Package.h"

namespace
{
	FCortexCommandResult RunQA(const TCHAR* Command, const TSharedPtr<FJsonObject>& Params = nullptr)
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("qa"), TEXT("Cortex QA"), TEXT("1.0.1"), MakeShared<FCortexQACommandHandler>());
		return Router.Execute(Command, Params.IsValid() ? Params : MakeShared<FJsonObject>());
	}

	/** Best-effort stop so one failing test cannot leave the process-wide recorder active for the next. */
	struct FRecorderGuard
	{
		~FRecorderGuard()
		{
			RunQA(TEXT("qa.stop_sound_recording"));
		}
	};

	TArray<TSharedPtr<FJsonValue>> Events(const FCortexCommandResult& Result)
	{
		const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
		if (Result.Data.IsValid() && Result.Data->TryGetArrayField(TEXT("events"), Array) && Array != nullptr)
		{
			return *Array;
		}
		return {};
	}

	FString EventString(const TSharedPtr<FJsonValue>& Event, const TCHAR* Field)
	{
		FString Value;
		const TSharedPtr<FJsonObject> Object = Event.IsValid() ? Event->AsObject() : nullptr;
		if (Object.IsValid())
		{
			Object->TryGetStringField(Field, Value);
		}
		return Value;
	}

	UCortexQASoundRecorderSubsystem* MakeSubsystem()
	{
		return NewObject<UCortexQASoundRecorderSubsystem>(GetTransientPackage());
	}

	USoundWave* MakeWave(const TCHAR* Name)
	{
		return NewObject<USoundWave>(GetTransientPackage(), FName(Name), RF_Transient);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQASoundRecordingCapturesStartsTest,
	"Cortex.QA.SoundRecording.CapturesStartsInWindow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQASoundRecordingCapturesStartsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FRecorderGuard Guard;
	UCortexQASoundRecorderSubsystem* Subsystem = MakeSubsystem();
	USoundWave* Before = MakeWave(TEXT("CortexQASoundBefore"));
	USoundWave* During = MakeWave(TEXT("CortexQASoundDuring"));
	USoundWave* After = MakeWave(TEXT("CortexQASoundAfter"));

	{
		FActiveSound Sound;
		Sound.SetSound(Before);
		Subsystem->NotifyActiveSoundCreated(Sound);
	}

	const FCortexCommandResult Start = RunQA(TEXT("qa.start_sound_recording"));
	TestTrue(FString::Printf(TEXT("start succeeds (%s: %s)"), *Start.ErrorCode, *Start.ErrorMessage), Start.bSuccess);

	{
		FActiveSound Sound;
		Sound.SetSound(During);
		Subsystem->NotifyActiveSoundCreated(Sound);
	}

	const FCortexCommandResult Stop = RunQA(TEXT("qa.stop_sound_recording"));
	TestTrue(FString::Printf(TEXT("stop succeeds (%s: %s)"), *Stop.ErrorCode, *Stop.ErrorMessage), Stop.bSuccess);

	{
		FActiveSound Sound;
		Sound.SetSound(After);
		Subsystem->NotifyActiveSoundCreated(Sound);
	}

	const TArray<TSharedPtr<FJsonValue>> Recorded = Events(Stop);
	if (TestEqual(TEXT("only the sound started inside the window is recorded"), Recorded.Num(), 1))
	{
		TestEqual(TEXT("sound asset path"), EventString(Recorded[0], TEXT("sound")), During->GetPathName());
		double Time = -1.0;
		TestTrue(TEXT("event carries time_seconds"), Recorded[0]->AsObject()->TryGetNumberField(TEXT("time_seconds"), Time));
		TestTrue(TEXT("time_seconds is relative to the recording start"), Time >= 0.0 && Time < 60.0);
		TestTrue(TEXT("event carries world"), Recorded[0]->AsObject()->HasField(TEXT("world")));
	}
	double Count = -1.0;
	TestTrue(TEXT("count is reported"), Stop.Data.IsValid() && Stop.Data->TryGetNumberField(TEXT("count"), Count));
	TestEqual(TEXT("count matches events"), static_cast<int32>(Count), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQASoundRecordingVirtualRealizeTest,
	"Cortex.QA.SoundRecording.RealizedVirtualSoundIsRecordedOnce",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQASoundRecordingVirtualRealizeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FRecorderGuard Guard;
	UCortexQASoundRecorderSubsystem* Subsystem = MakeSubsystem();
	USoundWave* Wave = MakeWave(TEXT("CortexQASoundVirtual"));

	RunQA(TEXT("qa.start_sound_recording"));
	FActiveSound Original;
	Original.SetSound(Wave);
	Subsystem->NotifyActiveSoundCreated(Original);
	// A virtualized loop that becomes audible again is announced as a new FActiveSound with the same play order.
	FActiveSound Realized(Original);
	Subsystem->NotifyActiveSoundCreated(Realized);
	Subsystem->NotifyActiveSoundCreated(Original);

	const FCortexCommandResult Stop = RunQA(TEXT("qa.stop_sound_recording"));
	TestEqual(TEXT("one start per play order"), Events(Stop).Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQASoundRecordingLimitsTest,
	"Cortex.QA.SoundRecording.WindowAndEventCap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQASoundRecordingLimitsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FRecorderGuard Guard;
	UCortexQASoundRecorderSubsystem* Subsystem = MakeSubsystem();
	USoundWave* Wave = MakeWave(TEXT("CortexQASoundLimits"));

	// max_events caps stored events and counts what it dropped.
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetNumberField(TEXT("max_events"), 2);
	TestTrue(TEXT("start with max_events"), RunQA(TEXT("qa.start_sound_recording"), Params).bSuccess);
	for (int32 Index = 0; Index < 3; ++Index)
	{
		FActiveSound Sound;
		Sound.SetSound(Wave);
		Subsystem->NotifyActiveSoundCreated(Sound);
	}
	FCortexCommandResult Stop = RunQA(TEXT("qa.stop_sound_recording"));
	TestEqual(TEXT("stored events capped"), Events(Stop).Num(), 2);
	double Dropped = -1.0;
	Stop.Data->TryGetNumberField(TEXT("dropped_count"), Dropped);
	TestEqual(TEXT("dropped_count"), static_cast<int32>(Dropped), 1);

	// A duration window ends the recording: later starts are not stored and the stop reports it.
	Params = MakeShared<FJsonObject>();
	Params->SetNumberField(TEXT("duration"), 0.01);
	TestTrue(TEXT("start with duration"), RunQA(TEXT("qa.start_sound_recording"), Params).bSuccess);
	FPlatformProcess::Sleep(0.05f);
	{
		FActiveSound Sound;
		Sound.SetSound(Wave);
		Subsystem->NotifyActiveSoundCreated(Sound);
	}
	Stop = RunQA(TEXT("qa.stop_sound_recording"));
	TestEqual(TEXT("start after the window is not recorded"), Events(Stop).Num(), 0);
	bool bWindowEnded = false;
	Stop.Data->TryGetBoolField(TEXT("window_ended"), bWindowEnded);
	TestTrue(TEXT("window_ended is reported"), bWindowEnded);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQASoundRecordingLifecycleTest,
	"Cortex.QA.SoundRecording.LifecycleErrors",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQASoundRecordingLifecycleTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FRecorderGuard Guard;

	const FCortexCommandResult StopIdle = RunQA(TEXT("qa.stop_sound_recording"));
	TestFalse(TEXT("stop without start fails"), StopIdle.bSuccess);
	TestEqual(TEXT("stop without start code"), StopIdle.ErrorCode, CortexErrorCodes::InvalidOperation);

	TestTrue(TEXT("first start succeeds"), RunQA(TEXT("qa.start_sound_recording")).bSuccess);
	const FCortexCommandResult SecondStart = RunQA(TEXT("qa.start_sound_recording"));
	TestFalse(TEXT("second start fails while recording"), SecondStart.bSuccess);
	TestEqual(TEXT("second start code"), SecondStart.ErrorCode, CortexErrorCodes::InvalidOperation);
	RunQA(TEXT("qa.stop_sound_recording"));

	for (const double Bad : {0.0, -1.0})
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetNumberField(TEXT("duration"), Bad);
		const FCortexCommandResult Result = RunQA(TEXT("qa.start_sound_recording"), Params);
		TestFalse(FString::Printf(TEXT("duration %g is refused"), Bad), Result.bSuccess);
		TestEqual(TEXT("bad duration code"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}
	TSharedPtr<FJsonObject> BadMax = MakeShared<FJsonObject>();
	BadMax->SetNumberField(TEXT("max_events"), 0);
	const FCortexCommandResult BadMaxResult = RunQA(TEXT("qa.start_sound_recording"), BadMax);
	TestFalse(TEXT("max_events 0 is refused"), BadMaxResult.bSuccess);
	TestEqual(TEXT("bad max_events code"), BadMaxResult.ErrorCode, CortexErrorCodes::InvalidField);
	// A refused start must not leave a recording active.
	TestFalse(TEXT("a refused start leaves nothing recording"), RunQA(TEXT("qa.stop_sound_recording")).bSuccess);
	return true;
}
