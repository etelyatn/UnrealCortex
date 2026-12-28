#include "Operations/CortexQAActionOps.h"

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
    bool TryParseTarget(const TSharedPtr<FJsonObject>& Params, UWorld* World, FVector& OutTarget, FCortexCommandResult& OutError)
    {
        if (!Params.IsValid())
        {
            OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params"));
            return false;
        }

        const TSharedPtr<FJsonValue> TargetValue = Params->TryGetField(TEXT("target"));
        if (!TargetValue.IsValid())
        {
            OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required param: target"));
            return false;
        }

        if (TargetValue->Type == EJson::String)
        {
            const FString ActorId = TargetValue->AsString();
            AActor* Actor = FCortexQAUtils::FindActorByName(World, ActorId);
            if (Actor == nullptr)
            {
                OutError = FCortexCommandRouter::Error(
                    CortexErrorCodes::ActorNotFound,
                    FString::Printf(TEXT("Actor not found: %s"), *ActorId));
                return false;
            }
            OutTarget = Actor->GetActorLocation();
            return true;
        }

        if (TargetValue->Type == EJson::Array)
        {
            const TArray<TSharedPtr<FJsonValue>>& Array = TargetValue->AsArray();
            if (Array.Num() != 3)
            {
                OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("target array must have 3 elements"));
                return false;
            }
            OutTarget = FVector(
                static_cast<float>(Array[0]->AsNumber()),
                static_cast<float>(Array[1]->AsNumber()),
                static_cast<float>(Array[2]->AsNumber()));
            return true;
        }

        OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("target must be actor name or [x,y,z]"));
        return false;
    }
}

FCortexCommandResult FCortexQAActionOps::LookAt(const TSharedPtr<FJsonObject>& Params)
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

    FVector TargetLocation = FVector::ZeroVector;
    FCortexCommandResult ParseError;
    if (!TryParseTarget(Params, PIEWorld, TargetLocation, ParseError))
    {
        return ParseError;
    }

    // Aim from the viewpoint (the camera the player sees through), not the pawn origin: a camera offset from the
    // pawn (first-person eye height, third-person boom) would otherwise be pitched from the wrong point.
    const FVector ViewOrigin = PC->PlayerCameraManager != nullptr
        ? PC->PlayerCameraManager->GetCameraLocation()
        : Pawn->GetPawnViewLocation();
    const FVector Direction = TargetLocation - ViewOrigin;
    const FRotator LookRotation = Direction.Rotation();
    PC->SetControlRotation(LookRotation);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("success"), true);
    FCortexQAUtils::SetRotatorArray(Data, TEXT("control_rotation"), LookRotation);
    FCortexQAUtils::SetVectorArray(Data, TEXT("view_origin"), ViewOrigin);
    return FCortexCommandRouter::Success(Data);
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
    const double StartGameTime = PIEWorld->GetTimeSeconds();
    return FCortexPIEUtils::StartDeferredPIEPoll(
        PIEWorld, 0.05f, DurationSeconds, TEXT("interact hold"), MoveTemp(DeferredCallback),
        [WeakPC, InteractionKey, KeyName, DurationSeconds, StartGameTime](UWorld& World) -> TOptional<FCortexCommandResult>
        {
            const double Elapsed = World.GetTimeSeconds() - StartGameTime;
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
        });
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

    FVector TargetLocation = FVector::ZeroVector;
    FCortexCommandResult ParseError;
    if (!TryParseTarget(Params, PIEWorld, TargetLocation, ParseError))
    {
        return ParseError;
    }

    double TimeoutSeconds = 10.0;
    double AcceptanceRadius = 75.0;
    if (Params.IsValid())
    {
        Params->TryGetNumberField(TEXT("timeout"), TimeoutSeconds);
        Params->TryGetNumberField(TEXT("acceptance_radius"), AcceptanceRadius);
    }

    const double StartGameTime = PIEWorld->GetTimeSeconds();
    bool bUseNavigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(PIEWorld) != nullptr;
    FString MovementMethod = bUseNavigation ? TEXT("navigation") : TEXT("direct");
    if (bUseNavigation)
    {
        UAIBlueprintHelperLibrary::SimpleMoveToLocation(PC, TargetLocation);
    }

    TWeakObjectPtr<APawn> WeakPawn = Pawn;
    double LastPollGameTime = StartGameTime;
    return FCortexPIEUtils::StartDeferredPIEPoll(
        PIEWorld, 0.1f, TimeoutSeconds, TEXT("move_to"), MoveTemp(DeferredCallback),
        [TargetLocation, AcceptanceRadius, TimeoutSeconds, StartGameTime, LastPollGameTime, WeakPawn, MovementMethod, bUseNavigation](UWorld& World) mutable -> TOptional<FCortexCommandResult>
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
            const double Elapsed = World.GetTimeSeconds() - StartGameTime;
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
                Data->SetStringField(TEXT("reason"), TEXT("timeout"));
            }
            Data->SetStringField(TEXT("movement_method"), MovementMethod);
            return FCortexCommandRouter::Success(Data);
        });
}

FCortexCommandResult FCortexQAActionOps::WaitFor(const TSharedPtr<FJsonObject>& Params, FDeferredResponseCallback DeferredCallback)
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
            });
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

    // Log, widget and object conditions can change while the game is paused (a pause menu), so they keep
    // polling and time out on the wall clock. The others describe the running game and follow its time.
    const bool bRealTime = FCortexQAConditionUtils::IsGameIndependent(Type);
    const double StartTime = bRealTime ? FPlatformTime::Seconds() : PIEWorld->GetTimeSeconds();
    TSharedPtr<FJsonValue> LastActualValue;
    bool bLogLinesLost = false;
    return FCortexPIEUtils::StartDeferredPIEPoll(
        PIEWorld, 0.1f, TimeoutSeconds, TEXT("wait_for"), MoveTemp(DeferredCallback),
        [Condition, TimeoutSeconds, StartTime, bRealTime, Type, LastActualValue, bLogLinesLost](UWorld& World) mutable -> TOptional<FCortexCommandResult>
        {
            const FCortexQAConditionEvalResult Eval = FCortexQAConditionUtils::Evaluate(&World, Condition);
            if (!Eval.bValid)
            {
                return FCortexCommandRouter::Error(Eval.ErrorCode, Eval.ErrorMessage);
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

            const double Elapsed = (bRealTime ? FPlatformTime::Seconds() : World.GetTimeSeconds()) - StartTime;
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
        bRealTime);
}
