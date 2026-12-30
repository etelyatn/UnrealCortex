#include "Operations/CortexQAActionOps.h"
#include "CortexEditorUtils.h"

#include "Algo/AllOf.h"
#include "CortexCommandRouter.h"
#include "CortexQAConditionUtils.h"
#include "CortexPIEUtils.h"
#include "CortexQAUtils.h"
#include "CortexTypes.h"
#include "Blueprint/AIBlueprintHelperLibrary.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Misc/EngineVersionComparison.h"
#include "InputKeyEventArgs.h"
#include "GameFramework/PlayerInput.h"
#include "NavigationSystem.h"

namespace
{
    constexpr double MaxLookAtDurationMs = 30000.0;
    // Below the 5 s the transport waits past the operation (FCortexPIEUtils::StartDeferredPIEPoll).
    constexpr double LookAtOverrunSeconds = 4.0;

    /** Bumped by every accepted look_at, so a newer call ends the turn still running. Game thread only. */
    uint32 LookAtGeneration = 0;

    /** A place to aim at or move to: a fixed location, or an actor followed where it is now. */
    struct FAimPoint
    {
        TWeakObjectPtr<AActor> Actor;
        FVector Location = FVector::ZeroVector;
        bool bIsActor = false;

        bool TryGetLocation(FVector& OutLocation) const
        {
            if (!bIsActor)
            {
                OutLocation = Location;
                return true;
            }
            const AActor* Target = Actor.Get();
            if (Target == nullptr)
            {
                return false;
            }
            OutLocation = Target->GetActorLocation();
            return true;
        }
    };

    bool TryParseAimPoint(
        const TSharedPtr<FJsonValue>& Value,
        const FString& Name,
        UWorld* World,
        FAimPoint& OutPoint,
        FCortexCommandResult& OutError)
    {
        if (Value.IsValid() && Value->Type == EJson::String)
        {
            AActor* Actor = FCortexEditorUtils::FindActor(World, Value->AsString(), OutError);
            if (Actor == nullptr)
            {
                return false;
            }
            OutPoint.Actor = Actor;
            OutPoint.bIsActor = true;
            return true;
        }

        if (Value.IsValid() && Value->Type == EJson::Array)
        {
            const TArray<TSharedPtr<FJsonValue>>& Array = Value->AsArray();
            const bool bThreeNumbers = Array.Num() == 3
                && Algo::AllOf(Array, [](const TSharedPtr<FJsonValue>& Element) { return Element->Type == EJson::Number; });
            if (!bThreeNumbers)
            {
                OutError = FCortexCommandRouter::Error(
                    CortexErrorCodes::InvalidField, FString::Printf(TEXT("%s array must have 3 numbers"), *Name));
                return false;
            }
            OutPoint.Location = FVector(
                static_cast<float>(Array[0]->AsNumber()),
                static_cast<float>(Array[1]->AsNumber()),
                static_cast<float>(Array[2]->AsNumber()));
            return true;
        }

        OutError = FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidField, FString::Printf(TEXT("%s must be actor name or [x,y,z]"), *Name));
        return false;
    }

    bool TryParseTarget(const TSharedPtr<FJsonObject>& Params, UWorld* World, FAimPoint& OutPoint, FCortexCommandResult& OutError)
    {
        const TSharedPtr<FJsonValue> TargetValue = Params.IsValid() ? Params->TryGetField(TEXT("target")) : nullptr;
        if (!TargetValue.IsValid())
        {
            OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required param: target"));
            return false;
        }
        return TryParseAimPoint(TargetValue, TEXT("target"), World, OutPoint, OutError);
    }

    /** look_at takes one target or a list of points to sweep through, never both. */
    bool TryParseLookAtPoints(
        const TSharedPtr<FJsonObject>& Params,
        UWorld* World,
        TArray<FAimPoint>& OutPoints,
        FCortexCommandResult& OutError)
    {
        const bool bHasTarget = Params.IsValid() && Params->HasField(TEXT("target"));
        const bool bHasPoints = Params.IsValid() && Params->HasField(TEXT("points"));
        if (bHasTarget == bHasPoints)
        {
            OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Pass exactly one of target or points"));
            return false;
        }
        if (bHasTarget)
        {
            return TryParseTarget(Params, World, OutPoints.AddDefaulted_GetRef(), OutError);
        }

        const TArray<TSharedPtr<FJsonValue>>* Points = nullptr;
        if (!Params->TryGetArrayField(TEXT("points"), Points) || Points->IsEmpty())
        {
            OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("points must be a non-empty array"));
            return false;
        }
        for (int32 Index = 0; Index < Points->Num(); ++Index)
        {
            if (!TryParseAimPoint((*Points)[Index], FString::Printf(TEXT("points[%d]"), Index), World,
                    OutPoints.AddDefaulted_GetRef(), OutError))
            {
                return false;
            }
        }
        return true;
    }

    /**
     * Aim from the viewpoint (the camera the player sees through), not the pawn origin: a camera offset from the
     * pawn (first-person eye height, third-person boom) would otherwise be pitched from the wrong point.
     */
    FVector ViewOriginOf(const APlayerController& PC)
    {
        if (PC.PlayerCameraManager != nullptr)
        {
            return PC.PlayerCameraManager->GetCameraLocation();
        }
        const APawn* Pawn = PC.GetPawn();
        return Pawn != nullptr ? Pawn->GetPawnViewLocation() : FVector::ZeroVector;
    }

    TSharedPtr<FJsonObject> MakeLookAtData(const FRotator& Rotation, const FVector& ViewOrigin)
    {
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField(TEXT("success"), true);
        FCortexQAUtils::SetRotatorArray(Data, TEXT("control_rotation"), Rotation);
        FCortexQAUtils::SetVectorArray(Data, TEXT("view_origin"), ViewOrigin);
        return Data;
    }

    /**
     * The view Progress shares into a sweep (0..Points.Num()): each share turns from the previous point (the
     * starting rotation for the first) to its own. Both ends are aimed from where the player is now, so moving
     * actors and a walking player are followed, and a repeated point keeps the view on it.
     */
    bool TrySweepRotation(
        const TArray<FAimPoint>& Points,
        const FRotator& StartRotation,
        const FVector& ViewOrigin,
        const double Progress,
        FRotator& OutRotation)
    {
        const int32 Index = FMath::Min(FMath::FloorToInt32(Progress), Points.Num() - 1);
        const double Alpha = FMath::Clamp(Progress - Index, 0.0, 1.0);

        FVector To = FVector::ZeroVector;
        if (!Points[Index].TryGetLocation(To))
        {
            return false;
        }
        FRotator FromRotation = StartRotation;
        if (Index > 0)
        {
            FVector From = FVector::ZeroVector;
            if (!Points[Index - 1].TryGetLocation(From))
            {
                return false;
            }
            FromRotation = (From - ViewOrigin).Rotation();
        }
        OutRotation = (FromRotation + ((To - ViewOrigin).Rotation() - FromRotation).GetNormalized() * Alpha).GetNormalized();
        return true;
    }

    FCortexCommandResult StartTimedLookAt(
        UWorld& World,
        APlayerController& PC,
        TArray<FAimPoint> Points,
        const double DurationSeconds,
        FDeferredResponseCallback DeferredCallback)
    {
        const TWeakObjectPtr<APlayerController> WeakPC = &PC;
        const FRotator StartRotation = PC.GetControlRotation();
        const double StartGameTime = World.GetTimeSeconds();
        const double StartRealTime = FPlatformTime::Seconds();
        const uint32 Generation = ++LookAtGeneration;

        // Every frame, and also while paused: a turn that cannot finish must answer before the transport gives up.
        return FCortexPIEUtils::StartDeferredPIEPoll(
            &World, 0.0f, DurationSeconds, TEXT("look_at"), MoveTemp(DeferredCallback),
            [Points = MoveTemp(Points), WeakPC, StartRotation, StartGameTime, StartRealTime, DurationSeconds, Generation](
                UWorld& PollWorld) -> TOptional<FCortexCommandResult>
            {
                if (Generation != LookAtGeneration)
                {
                    return FCortexCommandRouter::Error(
                        CortexErrorCodes::InvalidOperation, TEXT("A newer qa.look_at replaced this turn"));
                }

                APlayerController* Controller = WeakPC.Get();
                if (Controller == nullptr)
                {
                    return FCortexCommandRouter::Error(CortexErrorCodes::ActorNotFound, TEXT("Player controller no longer valid"));
                }

                if (!PollWorld.IsPaused())
                {
                    const double Elapsed = PollWorld.GetTimeSeconds() - StartGameTime;
                    const double Progress = FMath::Min(Elapsed / DurationSeconds, 1.0) * Points.Num();
                    const FVector ViewOrigin = ViewOriginOf(*Controller);
                    FRotator Rotation = FRotator::ZeroRotator;
                    if (!TrySweepRotation(Points, StartRotation, ViewOrigin, Progress, Rotation))
                    {
                        return FCortexCommandRouter::Error(CortexErrorCodes::ActorNotFound, TEXT("A look_at target no longer exists"));
                    }
                    Controller->SetControlRotation(Rotation);

                    if (Elapsed >= DurationSeconds)
                    {
                        TSharedPtr<FJsonObject> Data = MakeLookAtData(Rotation, ViewOrigin);
                        Data->SetNumberField(TEXT("duration_seconds"), Elapsed);
                        return FCortexCommandRouter::Success(Data);
                    }
                }

                if (FPlatformTime::Seconds() - StartRealTime >= DurationSeconds + LookAtOverrunSeconds)
                {
                    return FCortexCommandRouter::Error(
                        CortexErrorCodes::Timeout,
                        TEXT("look_at did not finish: PIE is paused or runs slower than real time"));
                }
                return NullOpt;
            },
            /*bPollWhilePaused*/ true);
    }
}

FCortexCommandResult FCortexQAActionOps::LookAt(const TSharedPtr<FJsonObject>& Params, FDeferredResponseCallback DeferredCallback)
{
    UWorld* PIEWorld = FCortexQAUtils::GetPIEWorld();
    if (PIEWorld == nullptr)
    {
        return FCortexQAUtils::PIENotActiveError();
    }

    APlayerController* PC = FCortexQAUtils::GetPlayerController(PIEWorld);
    APawn* Pawn = FCortexQAUtils::GetPlayerPawn(PIEWorld);
    if (PC == nullptr || Pawn == nullptr)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::ActorNotFound, TEXT("No player controller or pawn"));
    }

    TOptional<double> DurationSeconds;
    if (Params.IsValid() && Params->HasField(TEXT("duration_ms")))
    {
        const TSharedPtr<FJsonValue> Duration = Params->TryGetField(TEXT("duration_ms"));
        const double DurationMs = Duration->Type == EJson::Number ? Duration->AsNumber() : 0.0;
        if (!(DurationMs > 0.0 && DurationMs <= MaxLookAtDurationMs))
        {
            return FCortexCommandRouter::Error(
                CortexErrorCodes::InvalidValue,
                FString::Printf(TEXT("duration_ms must be a number above 0 and at most %.0f"), MaxLookAtDurationMs));
        }
        DurationSeconds = DurationMs / 1000.0;
    }

    if (!DurationSeconds.IsSet() && Params.IsValid() && Params->HasField(TEXT("points")))
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("points requires duration_ms"));
    }

    TArray<FAimPoint> Points;
    FCortexCommandResult ParseError;
    if (!TryParseLookAtPoints(Params, PIEWorld, Points, ParseError))
    {
        return ParseError;
    }

    if (DurationSeconds.IsSet())
    {
        if (!DeferredCallback)
        {
            return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Deferred callback is required"));
        }
        return StartTimedLookAt(*PIEWorld, *PC, MoveTemp(Points), DurationSeconds.GetValue(), MoveTemp(DeferredCallback));
    }

    FVector TargetLocation = FVector::ZeroVector;
    if (!Points[0].TryGetLocation(TargetLocation))
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::ActorNotFound, TEXT("The look_at target no longer exists"));
    }
    const FVector ViewOrigin = ViewOriginOf(*PC);
    const FRotator LookRotation = (TargetLocation - ViewOrigin).Rotation();
    ++LookAtGeneration;
    PC->SetControlRotation(LookRotation);
    return FCortexCommandRouter::Success(MakeLookAtData(LookRotation, ViewOrigin));
}

FCortexCommandResult FCortexQAActionOps::Interact(const TSharedPtr<FJsonObject>& Params, FDeferredResponseCallback DeferredCallback)
{
    UWorld* PIEWorld = FCortexQAUtils::GetPIEWorld();
    if (PIEWorld == nullptr)
    {
        return FCortexQAUtils::PIENotActiveError();
    }

    if (!DeferredCallback)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Deferred callback is required"));
    }

    APlayerController* PC = FCortexQAUtils::GetPlayerController(PIEWorld);
    if (PC == nullptr)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::ActorNotFound, TEXT("No player controller"));
    }

    FString KeyName = TEXT("E");
    double DurationSeconds = 0.1;
    if (Params.IsValid())
    {
        Params->TryGetStringField(TEXT("key"), KeyName);
        Params->TryGetNumberField(TEXT("duration"), DurationSeconds);
    }
    DurationSeconds = FMath::Clamp(DurationSeconds, 0.01, 30.0);

    const FKey InteractionKey(*KeyName);
    if (!InteractionKey.IsValid())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue, TEXT("Invalid key name"));
    }

#if UE_VERSION_OLDER_THAN(5, 5, 0)
    PC->InputKey(FInputKeyParams(InteractionKey, EInputEvent::IE_Pressed, 1.0));
#else
    PC->InputKey(FInputKeyEventArgs::CreateSimulated(InteractionKey, EInputEvent::IE_Pressed, 1.0f));
#endif

    TWeakObjectPtr<APlayerController> WeakPC = PC;
    // Game time that a pause does not stop: a paused game still has to release the key and answer.
    const double StartGameTime = PIEWorld->GetUnpausedTimeSeconds();
    return FCortexPIEUtils::StartDeferredPIEPoll(
        PIEWorld, 0.05f, DurationSeconds, TEXT("interact hold"), MoveTemp(DeferredCallback),
        [WeakPC, InteractionKey, KeyName, DurationSeconds, StartGameTime](UWorld& World) -> TOptional<FCortexCommandResult>
        {
            const double Elapsed = World.GetUnpausedTimeSeconds() - StartGameTime;
            if (Elapsed < DurationSeconds)
            {
                return NullOpt;
            }

            if (APlayerController* ReleasedPC = WeakPC.Get())
            {
#if UE_VERSION_OLDER_THAN(5, 5, 0)
                ReleasedPC->InputKey(FInputKeyParams(InteractionKey, EInputEvent::IE_Released, 0.0));
#else
                ReleasedPC->InputKey(FInputKeyEventArgs::CreateSimulated(InteractionKey, EInputEvent::IE_Released, 0.0f));
#endif
            }

            TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
            Data->SetBoolField(TEXT("success"), true);
            Data->SetStringField(TEXT("key"), KeyName);
            Data->SetNumberField(TEXT("duration"), Elapsed);
            return FCortexCommandRouter::Success(Data);
        },
        /*bPollWhilePaused*/ true);
}

FCortexCommandResult FCortexQAActionOps::MoveTo(const TSharedPtr<FJsonObject>& Params, FDeferredResponseCallback DeferredCallback)
{
    UWorld* PIEWorld = FCortexQAUtils::GetPIEWorld();
    if (PIEWorld == nullptr)
    {
        return FCortexQAUtils::PIENotActiveError();
    }

    if (!DeferredCallback)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Deferred callback is required"));
    }

    APlayerController* PC = FCortexQAUtils::GetPlayerController(PIEWorld);
    APawn* Pawn = FCortexQAUtils::GetPlayerPawn(PIEWorld);
    if (PC == nullptr || Pawn == nullptr)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::ActorNotFound, TEXT("No player controller or pawn"));
    }

    FAimPoint Target;
    FCortexCommandResult ParseError;
    if (!TryParseTarget(Params, PIEWorld, Target, ParseError))
    {
        return ParseError;
    }
    // move_to heads for where the target is now; it does not follow a moving actor.
    FVector TargetLocation = FVector::ZeroVector;
    Target.TryGetLocation(TargetLocation);

    double TimeoutSeconds = 10.0;
    double AcceptanceRadius = 75.0;
    if (Params.IsValid())
    {
        Params->TryGetNumberField(TEXT("timeout"), TimeoutSeconds);
        Params->TryGetNumberField(TEXT("acceptance_radius"), AcceptanceRadius);
    }

    // The timeout counts a pause too; direct movement below follows game time, which a pause stops.
    const double StartUnpausedTime = PIEWorld->GetUnpausedTimeSeconds();
    bool bUseNavigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(PIEWorld) != nullptr;
    FString MovementMethod = bUseNavigation ? TEXT("navigation") : TEXT("direct");
    if (bUseNavigation)
    {
        UAIBlueprintHelperLibrary::SimpleMoveToLocation(PC, TargetLocation);
    }

    TWeakObjectPtr<APawn> WeakPawn = Pawn;
    double LastPollGameTime = PIEWorld->GetTimeSeconds();
    return FCortexPIEUtils::StartDeferredPIEPoll(
        PIEWorld, 0.1f, TimeoutSeconds, TEXT("move_to"), MoveTemp(DeferredCallback),
        [TargetLocation, AcceptanceRadius, TimeoutSeconds, StartUnpausedTime, LastPollGameTime, WeakPawn, MovementMethod, bUseNavigation](UWorld& World) mutable -> TOptional<FCortexCommandResult>
        {
            APawn* CurrentPawn = WeakPawn.Get();
            if (CurrentPawn == nullptr)
            {
                return FCortexCommandRouter::Error(CortexErrorCodes::ActorNotFound, TEXT("Player pawn no longer valid"));
            }

            const double Now = World.GetTimeSeconds();
            if (!bUseNavigation)
            {
                // Advance by the PIE game time since the last poll, so speed does not depend on the ticker's
                // real-time, once-per-frame cadence (the previous fixed 0.1 s steps moved 60 units per game second).
                constexpr float DirectMoveUnitsPerGameSecond = 60.0f;
                const FVector NewLocation = FMath::VInterpConstantTo(
                    CurrentPawn->GetActorLocation(),
                    TargetLocation,
                    static_cast<float>(Now - LastPollGameTime),
                    DirectMoveUnitsPerGameSecond);
                CurrentPawn->SetActorLocation(NewLocation, false, nullptr, ETeleportType::None);
            }
            LastPollGameTime = Now;

            const FVector Current = CurrentPawn->GetActorLocation();
            const double Distance = FVector::Dist(Current, TargetLocation);
            const double Elapsed = World.GetUnpausedTimeSeconds() - StartUnpausedTime;
            const bool bArrived = Distance <= AcceptanceRadius;
            if (!bArrived && Elapsed < TimeoutSeconds)
            {
                return NullOpt;
            }

            TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
            Data->SetBoolField(TEXT("arrived"), bArrived);
            FCortexQAUtils::SetVectorArray(Data, TEXT("final_location"), Current);
            Data->SetNumberField(TEXT("distance_to_target"), Distance);
            Data->SetNumberField(TEXT("duration_seconds"), Elapsed);
            if (!bArrived)
            {
                Data->SetStringField(TEXT("reason"), World.IsPaused() ? TEXT("paused") : TEXT("timeout"));
            }
            Data->SetStringField(TEXT("movement_method"), MovementMethod);
            return FCortexCommandRouter::Success(Data);
        },
        /*bPollWhilePaused*/ true);
}

FCortexCommandResult FCortexQAActionOps::WaitFor(const TSharedPtr<FJsonObject>& Params, FDeferredResponseCallback DeferredCallback)
{
    UWorld* PIEWorld = FCortexQAUtils::GetPIEWorld();
    if (PIEWorld == nullptr)
    {
        return FCortexQAUtils::PIENotActiveError();
    }

    // Router-owned: `observe` asks whether the condition can be evaluated before it sends the input.
    bool bCheckOnly = false;
    if (Params.IsValid() && Params->TryGetBoolField(TEXT("_check_only"), bCheckOnly) && bCheckOnly)
    {
        const TSharedRef<FJsonObject> Probe = MakeShared<FJsonObject>();
        Probe->Values = Params->Values;
        if (!Probe->HasField(TEXT("since_cursor")))
        {
            // log_contains is evaluated from a cursor the wait sets itself; any one will do here.
            Probe->SetNumberField(TEXT("since_cursor"), -1.0);
        }
        const FCortexQAConditionEvalResult Check = FCortexQAConditionUtils::Evaluate(PIEWorld, Probe);
        return Check.bValid
            ? FCortexCommandRouter::Success(MakeShared<FJsonObject>())
            : FCortexCommandRouter::Error(Check.ErrorCode, Check.ErrorMessage, Check.ErrorDetails);
    }

    if (!DeferredCallback)
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Deferred callback is required"));
    }

    double TimeoutSeconds = 5.0;
    if (Params.IsValid())
    {
        Params->TryGetNumberField(TEXT("timeout"), TimeoutSeconds);
    }

    FString Type;
    if (!Params.IsValid() || !Params->TryGetStringField(TEXT("type"), Type) || Type.IsEmpty())
    {
        return FCortexCommandRouter::Error(CortexErrorCodes::InvalidCondition, TEXT("Missing required param: type"));
    }

    if (Type == TEXT("delay"))
    {
        const double StartRealTime = FPlatformTime::Seconds();
        const double ClampedTimeoutSeconds = FMath::Max(0.0, TimeoutSeconds);
        return FCortexPIEUtils::StartDeferredPIEPoll(
            PIEWorld, 0.1f, ClampedTimeoutSeconds, TEXT("wait_for delay"), MoveTemp(DeferredCallback),
            [ClampedTimeoutSeconds, StartRealTime](UWorld& World) -> TOptional<FCortexCommandResult>
            {
                (void)World;
                if (FPlatformTime::Seconds() - StartRealTime < ClampedTimeoutSeconds)
                {
                    return NullOpt;
                }

                TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
                Data->SetBoolField(TEXT("condition_met"), true);
                return FCortexCommandRouter::Success(Data);
            },
            /*bPollWhilePaused*/ true);
    }

    // The poll advances the log cursor in its own copy of the params.
    const TSharedRef<FJsonObject> Condition = MakeShared<FJsonObject>();
    Condition->Values = Params->Values;
    if (Type == TEXT("log_contains") && !Condition->HasField(TEXT("since_cursor")))
    {
        const TOptional<int64> Now = FCortexQAConditionUtils::LatestLogCursor();
        if (!Now.IsSet())
        {
            return FCortexCommandRouter::Error(
                CortexErrorCodes::InvalidOperation, TEXT("log_contains needs the editor log reader (editor.get_recent_logs)"));
        }
        Condition->SetNumberField(TEXT("since_cursor"), static_cast<double>(Now.GetValue()));
    }

    // Every wait keeps polling while the game is paused, so that it answers within its timeout. Log, widget
    // and object conditions count the wall clock. The others count game time without the pause stopping it.
    const bool bRealTime = FCortexQAConditionUtils::IsGameIndependent(Type);
    const double StartTime = bRealTime ? FPlatformTime::Seconds() : PIEWorld->GetUnpausedTimeSeconds();
    TSharedPtr<FJsonValue> LastActualValue;
    bool bLogLinesLost = false;
    return FCortexPIEUtils::StartDeferredPIEPoll(
        PIEWorld, 0.1f, TimeoutSeconds, TEXT("wait_for"), MoveTemp(DeferredCallback),
        [Condition, TimeoutSeconds, StartTime, bRealTime, Type, LastActualValue, bLogLinesLost](UWorld& World) mutable -> TOptional<FCortexCommandResult>
        {
            const FCortexQAConditionEvalResult Eval = FCortexQAConditionUtils::Evaluate(&World, Condition);
            if (!Eval.bValid)
            {
                return FCortexCommandRouter::Error(Eval.ErrorCode, Eval.ErrorMessage, Eval.ErrorDetails);
            }
            if (Eval.NextLogCursor.IsSet())
            {
                Condition->SetNumberField(TEXT("since_cursor"), static_cast<double>(Eval.NextLogCursor.GetValue()));
                bLogLinesLost |= Eval.bLogLinesLost;
            }

            if (Eval.ActualValue.IsValid())
            {
                LastActualValue = Eval.ActualValue;
            }

            if (Eval.bPassed)
            {
                TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
                Data->SetBoolField(TEXT("condition_met"), true);
                if (Eval.ActualValue.IsValid())
                {
                    Data->SetField(TEXT("actual_value"), Eval.ActualValue);
                }
                if (bLogLinesLost)
                {
                    Data->SetBoolField(TEXT("log_lines_lost"), true);
                }
                return FCortexCommandRouter::Success(Data);
            }

            const double Elapsed = (bRealTime ? FPlatformTime::Seconds() : World.GetUnpausedTimeSeconds()) - StartTime;
            if (Elapsed < TimeoutSeconds)
            {
                return NullOpt;
            }

            TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
            Data->SetBoolField(TEXT("condition_met"), false);
            Data->SetStringField(TEXT("type"), Type);
            Data->SetBoolField(TEXT("timed_out"), true);
            Data->SetNumberField(TEXT("duration_seconds"), Elapsed);
            if (LastActualValue.IsValid())
            {
                Data->SetField(TEXT("actual_value"), LastActualValue);
            }
            if (bLogLinesLost)
            {
                Data->SetBoolField(TEXT("log_lines_lost"), true);
            }
            return FCortexCommandRouter::Success(Data);
        },
        /*bPollWhilePaused*/ true);
}
