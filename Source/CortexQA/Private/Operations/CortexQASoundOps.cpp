#include "Operations/CortexQASoundOps.h"

#include "Audio/CortexQASoundRecorder.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"

namespace
{
    constexpr int32 DefaultMaxEvents = 1000;
    constexpr int32 MaximumMaxEvents = 10000;
    constexpr double MaximumDurationSeconds = 600.0;

    FCortexCommandResult InvalidField(const FString& Message)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
    }

    /** A present, non-null field; JSON null reads as absent so clients may pass explicit nulls. */
    TSharedPtr<FJsonValue> PresentField(const TSharedPtr<FJsonObject>& Params, const TCHAR* Name)
    {
        const TSharedPtr<FJsonValue> Value = Params.IsValid() ? Params->TryGetField(Name) : nullptr;
        return (Value.IsValid() && !Value->IsNull()) ? Value : nullptr;
    }

    TSharedPtr<FJsonObject> EventToJson(const FCortexQARecordedSound& Event)
    {
        TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
        Json->SetStringField(TEXT("sound"), Event.Sound);
        Json->SetNumberField(TEXT("time_seconds"), Event.TimeSeconds);
        Json->SetNumberField(TEXT("play_order"), Event.PlayOrder);
        const UWorld* World = Event.World.Get();
        Json->SetStringField(TEXT("world"), World != nullptr ? World->GetName() : FString());
        Json->SetNumberField(TEXT("world_id"), Event.WorldId);
        Json->SetStringField(TEXT("owner"), Event.Owner);
        Json->SetStringField(TEXT("audio_component"), Event.AudioComponent);
        return Json;
    }
}

FCortexCommandResult FCortexQASoundOps::StartSoundRecording(const TSharedPtr<FJsonObject>& Params)
{
    double DurationSeconds = 0.0;
    if (const TSharedPtr<FJsonValue> Value = PresentField(Params, TEXT("duration")))
    {
        if (Value->Type != EJson::Number || !Value->TryGetNumber(DurationSeconds)
            || !FMath::IsFinite(DurationSeconds) || DurationSeconds <= 0.0 || DurationSeconds > MaximumDurationSeconds)
        {
            return InvalidField(FString::Printf(TEXT("duration must be a finite number > 0 and <= %.0f seconds"), MaximumDurationSeconds));
        }
    }

    int32 MaxEvents = DefaultMaxEvents;
    if (const TSharedPtr<FJsonValue> Value = PresentField(Params, TEXT("max_events")))
    {
        double Number = 0.0;
        if (Value->Type != EJson::Number || !Value->TryGetNumber(Number) || FMath::FloorToDouble(Number) != Number
            || Number < 1.0 || Number > static_cast<double>(MaximumMaxEvents))
        {
            return InvalidField(FString::Printf(TEXT("max_events must be an integer from 1 to %d"), MaximumMaxEvents));
        }
        MaxEvents = static_cast<int32>(Number);
    }

    if (!FCortexQASoundRecorder::Get().Start(DurationSeconds, MaxEvents))
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidOperation,
            TEXT("A sound recording is already active; call qa.stop_sound_recording first"));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("recording"), true);
    Data->SetNumberField(TEXT("duration"), DurationSeconds);
    Data->SetNumberField(TEXT("max_events"), MaxEvents);
    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexQASoundOps::StopSoundRecording(const TSharedPtr<FJsonObject>& Params)
{
    (void)Params;
    FCortexQASoundRecording Recording;
    if (!FCortexQASoundRecorder::Get().Stop(Recording))
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidOperation,
            TEXT("No sound recording is active; call qa.start_sound_recording first"));
    }

    TArray<TSharedPtr<FJsonValue>> Events;
    Events.Reserve(Recording.Events.Num());
    for (const FCortexQARecordedSound& Event : Recording.Events)
    {
        Events.Add(MakeShared<FJsonValueObject>(EventToJson(Event)));
    }

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetNumberField(TEXT("count"), Events.Num());
    Data->SetArrayField(TEXT("events"), Events);
    Data->SetNumberField(TEXT("dropped_count"), Recording.DroppedCount);
    Data->SetBoolField(TEXT("window_ended"), Recording.bWindowEnded);
    Data->SetNumberField(TEXT("elapsed_seconds"), Recording.ElapsedSeconds);
    return FCortexCommandRouter::Success(Data);
}
