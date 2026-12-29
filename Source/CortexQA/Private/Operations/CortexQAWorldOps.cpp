#include "Operations/CortexQAWorldOps.h"
#include "CortexEditorUtils.h"

#include "CortexCommandRouter.h"
#include "CortexQAUtils.h"
#include "Operations/CortexQASnapshotOps.h"
#include "EngineUtils.h"
#include "Components/ActorComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "Camera/PlayerCameraManager.h"
#include "CollisionQueryParams.h"
#include "Algo/AnyOf.h"

namespace
{
    FString AngleToDirection(float AngleDegrees, float VerticalDegrees, float SideSign)
    {
        if (FMath::Abs(VerticalDegrees) > 45.0f)
        {
            return VerticalDegrees > 0.0f ? TEXT("above") : TEXT("below");
        }
        if (AngleDegrees < 30.0f)
        {
            return TEXT("ahead");
        }
        if (AngleDegrees > 150.0f)
        {
            return TEXT("behind");
        }
        return SideSign >= 0.0f ? TEXT("right") : TEXT("left");
    }

    TSharedPtr<FJsonObject> SerializeActorForObserve(
        const AActor* Actor,
        const FVector& PlayerLocation,
        const FVector& PlayerForward,
        float Distance,
        UWorld* PIEWorld,
        bool bIncludeLOS,
        float InteractionRange)
    {
        TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
        const FString Label = Actor->GetActorLabel();
        Json->SetStringField(TEXT("name"), Label.IsEmpty() ? Actor->GetName() : Label);
        Json->SetStringField(TEXT("class"), Actor->GetClass()->GetName());
        FCortexQAUtils::SetVectorArray(Json, TEXT("location"), Actor->GetActorLocation());

        Json->SetNumberField(TEXT("distance"), Distance);

        const FVector DirectionToActor = (Actor->GetActorLocation() - PlayerLocation).GetSafeNormal();
        const double Dot = FVector::DotProduct(PlayerForward, DirectionToActor);
        const double Angle = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Dot, -1.0, 1.0)));
        const double Vertical = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(DirectionToActor.Z, -1.0, 1.0)));
        const double SideSign = FVector::CrossProduct(PlayerForward, DirectionToActor).Z;

        Json->SetStringField(TEXT("direction"), AngleToDirection(
            static_cast<float>(Angle), static_cast<float>(Vertical), static_cast<float>(SideSign)));
        Json->SetNumberField(TEXT("relative_angle"), Angle);
        Json->SetBoolField(TEXT("in_interaction_range"), Distance <= InteractionRange);

        TArray<TSharedPtr<FJsonValue>> Tags;
        for (const FName& Tag : Actor->Tags)
        {
            Tags.Add(MakeShared<FJsonValueString>(Tag.ToString()));
        }
        Json->SetArrayField(TEXT("tags"), Tags);

        if (bIncludeLOS && PIEWorld != nullptr)
        {
            FHitResult Hit;
            FCollisionQueryParams TraceParams(SCENE_QUERY_STAT(CortexQAObserveLOS), true);
            TraceParams.AddIgnoredActor(Actor);
            const bool bHit = PIEWorld->LineTraceSingleByChannel(
                Hit,
                PlayerLocation,
                Actor->GetActorLocation(),
                ECC_Visibility,
                TraceParams);
            Json->SetBoolField(TEXT("in_line_of_sight"), !bHit || Hit.GetActor() == Actor);
        }

        return Json;
    }

    void CopyFields(const FJsonObject& From, FJsonObject& To, std::initializer_list<const TCHAR*> Fields)
    {
        for (const TCHAR* Field : Fields)
        {
            if (const TSharedPtr<FJsonValue> Value = From.TryGetField(Field))
            {
                To.SetField(Field, Value);
            }
        }
    }

    /** Copy the flags of From that are true; compact records leave false ones out. */
    void CopySetFlags(const FJsonObject& From, FJsonObject& To, std::initializer_list<const TCHAR*> Fields)
    {
        for (const TCHAR* Field : Fields)
        {
            bool bValue = false;
            if (From.TryGetBoolField(Field, bValue) && bValue)
            {
                To.SetBoolField(Field, true);
            }
        }
    }

    TSharedPtr<FJsonObject> CompactPlayer(const FJsonObject& Full)
    {
        TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
        CopyFields(Full, *Json, { TEXT("location"), TEXT("rotation"), TEXT("speed") });
        CopySetFlags(Full, *Json, { TEXT("is_falling"), TEXT("is_crouching") });
        return Json;
    }

    TSharedPtr<FJsonObject> CompactActor(const FJsonObject& Full)
    {
        TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
        CopyFields(Full, *Json, { TEXT("name"), TEXT("class"), TEXT("direction") });
        Json->SetNumberField(TEXT("distance"), FMath::RoundToDouble(Full.GetNumberField(TEXT("distance"))));
        CopySetFlags(Full, *Json, { TEXT("in_interaction_range") });
        bool bInSight = true;
        if (Full.TryGetBoolField(TEXT("in_line_of_sight"), bInSight) && !bInSight)
        {
            Json->SetBoolField(TEXT("in_line_of_sight"), false);
        }
        return Json;
    }

    /** The sections of qa.observe_state; Include narrows them. */
    const TCHAR* const ObserveSections[] = {
        TEXT("player"), TEXT("actors"), TEXT("ui"), TEXT("aim"), TEXT("logs"), TEXT("game")
    };

    bool ReadSections(const TSharedPtr<FJsonObject>& Params, TSet<FString>& OutSections)
    {
        if (!Params.IsValid() || !Params->HasField(TEXT("include")))
        {
            for (const TCHAR* Section : ObserveSections)
            {
                OutSections.Add(Section);
            }
            return true;
        }
        const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
        if (!Params->TryGetArrayField(TEXT("include"), Values) || Values->IsEmpty())
        {
            return false;
        }
        for (const TSharedPtr<FJsonValue>& Value : *Values)
        {
            FString Name;
            if (!Value.IsValid() || Value->Type != EJson::String || !Value->TryGetString(Name))
            {
                return false;
            }
            const bool bKnown = Algo::AnyOf(ObserveSections, [&Name](const TCHAR* Section)
            {
                return Name == Section;
            });
            if (!bKnown)
            {
                return false;
            }
            OutSections.Add(Name);
        }
        return true;
    }

    TSharedPtr<FJsonObject> SerializeActorDetailed(
        AActor* Actor,
        UWorld* PIEWorld)
    {
        TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
        const FString Label = Actor->GetActorLabel();
        Json->SetStringField(TEXT("name"), Label.IsEmpty() ? Actor->GetName() : Label);
        Json->SetStringField(TEXT("class"), Actor->GetClass()->GetName());
        FCortexQAUtils::SetVectorArray(Json, TEXT("location"), Actor->GetActorLocation());
        FCortexQAUtils::SetRotatorArray(Json, TEXT("rotation"), Actor->GetActorRotation());
        FCortexQAUtils::SetVectorArray(Json, TEXT("scale"), Actor->GetActorScale3D());
        Json->SetBoolField(TEXT("is_hidden"), Actor->IsHidden());

        TArray<TSharedPtr<FJsonValue>> Tags;
        for (const FName& Tag : Actor->Tags)
        {
            Tags.Add(MakeShared<FJsonValueString>(Tag.ToString()));
        }
        Json->SetArrayField(TEXT("tags"), Tags);

        TArray<UActorComponent*> Components = Actor->GetComponents().Array();
        TArray<TSharedPtr<FJsonValue>> ComponentsJson;
        for (const UActorComponent* Component : Components)
        {
            if (Component == nullptr)
            {
                continue;
            }

            TSharedPtr<FJsonObject> ComponentJson = MakeShared<FJsonObject>();
            ComponentJson->SetStringField(TEXT("name"), Component->GetName());
            ComponentJson->SetStringField(TEXT("class"), Component->GetClass()->GetName());
            ComponentsJson.Add(MakeShared<FJsonValueObject>(ComponentJson));
        }
        Json->SetArrayField(TEXT("components"), ComponentsJson);

        return Json;
    }
}

FCortexCommandResult FCortexQAWorldOps::ObserveState(const TSharedPtr<FJsonObject>& Params)
{
    // Validate params before PIE state so a bad request is refused the same way in every editor state.
    constexpr int32 MaxObservedActors = 200;
    constexpr int32 MaxObservedWidgets = 5000; // the node limit of umg.get_live_tree
    TSet<FString> Sections;
    if (!ReadSections(Params, Sections))
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidField,
            TEXT("include must be a non-empty array of: player, actors, ui, aim, logs, game"));
    }
    const TPair<const TCHAR*, EJson> TypedParams[] = {
        { TEXT("compact"), EJson::Boolean },
        { TEXT("since_cursor"), EJson::Number },
        { TEXT("max_widgets"), EJson::Number },
    };
    for (const TPair<const TCHAR*, EJson>& Param : TypedParams)
    {
        const TSharedPtr<FJsonValue> Value = Params.IsValid() ? Params->TryGetField(Param.Key) : nullptr;
        if (Value.IsValid() && Value->Type != Param.Value)
        {
            return FCortexCommandRouter::Error(
                CortexErrorCodes::InvalidField,
                FString::Printf(TEXT("%s must be a %s"), Param.Key,
                    Param.Value == EJson::Boolean ? TEXT("boolean") : TEXT("number")));
        }
    }
    bool bCompact = true;
    if (Params.IsValid())
    {
        Params->TryGetBoolField(TEXT("compact"), bCompact);
    }
    double Radius = 5000.0;
    double MaxActorsDouble = bCompact ? 10.0 : 20.0;
    double MaxWidgetsDouble = 100.0;
    double InteractionRange = 200.0;
    bool bIncludeLOS = false;
    TOptional<int64> SinceCursor;
    double SinceCursorDouble = 0.0;
    if (Params.IsValid())
    {
        Params->TryGetNumberField(TEXT("radius"), Radius);
        Params->TryGetNumberField(TEXT("max_actors"), MaxActorsDouble);
        Params->TryGetNumberField(TEXT("max_widgets"), MaxWidgetsDouble);
        Params->TryGetNumberField(TEXT("interaction_range"), InteractionRange);
        Params->TryGetBoolField(TEXT("include_los"), bIncludeLOS);
        if (Params->TryGetNumberField(TEXT("since_cursor"), SinceCursorDouble))
        {
            SinceCursor = static_cast<int64>(SinceCursorDouble);
        }
    }
    const TPair<const TCHAR*, double> NonNegativeParams[] = {
        { TEXT("radius"), Radius },
        { TEXT("max_actors"), MaxActorsDouble },
        { TEXT("interaction_range"), InteractionRange },
        { TEXT("since_cursor"), SinceCursorDouble },
    };
    for (const TPair<const TCHAR*, double>& Param : NonNegativeParams)
    {
        if (!FMath::IsFinite(Param.Value) || Param.Value < 0.0)
        {
            return FCortexCommandRouter::Error(
                CortexErrorCodes::InvalidValue,
                FString::Printf(TEXT("%s must be a finite number >= 0"), Param.Key));
        }
    }
    if (!FMath::IsFinite(MaxWidgetsDouble) || MaxWidgetsDouble < 1.0)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidValue,
            TEXT("max_widgets must be a finite number >= 1"));
    }
    // Values above the cap are clamped, keeping the response bounded.
    const int32 MaxActors = static_cast<int32>(FMath::Min(MaxActorsDouble, static_cast<double>(MaxObservedActors)));
    const int32 MaxWidgets = static_cast<int32>(FMath::Min(MaxWidgetsDouble, static_cast<double>(MaxObservedWidgets)));

    UWorld* PIEWorld = FCortexQAUtils::GetPIEWorld();
    if (PIEWorld == nullptr)
    {
        return FCortexQAUtils::PIENotActiveError();
    }

    // Menus have no pawn: the player and actor fields are then left out.
    APlayerController* Controller = FCortexQAUtils::GetPlayerController(PIEWorld);
    APawn* PlayerPawn = FCortexQAUtils::GetPlayerPawn(PIEWorld);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

    if (PlayerPawn != nullptr && Sections.Contains(TEXT("player")))
    {
        const FCortexCommandResult PlayerState = GetPlayerState(MakeShared<FJsonObject>());
        if (PlayerState.bSuccess && PlayerState.Data.IsValid())
        {
            Data->SetObjectField(TEXT("player"),
                bCompact ? CompactPlayer(*PlayerState.Data) : PlayerState.Data);
        }
    }

    if (PlayerPawn != nullptr && Sections.Contains(TEXT("actors")))
    {
        const FVector PlayerLocation = PlayerPawn->GetActorLocation();
        const FVector PlayerForward = PlayerPawn->GetActorForwardVector().GetSafeNormal();

        // Collect nearby actors, filtering engine-internal actors
        struct FActorDistance
        {
            AActor* Actor;
            float Distance;
        };
        TArray<FActorDistance> NearbyActors;
        int32 TotalActors = 0;

        for (TActorIterator<AActor> It(PIEWorld); It; ++It)
        {
            AActor* Actor = *It;
            if (!IsValid(Actor) || Actor == PlayerPawn || !Actor->GetRootComponent())
            {
                continue;
            }
            if (FCortexQAUtils::IsEngineInternalActor(Actor))
            {
                continue;
            }

            TotalActors++;
            const float Distance = FVector::Dist(PlayerLocation, Actor->GetActorLocation());
            if (Distance <= Radius)
            {
                NearbyActors.Add({Actor, Distance});
            }
        }

        // Sort by distance, cap at MaxActors
        NearbyActors.Sort([](const FActorDistance& A, const FActorDistance& B)
        {
            return A.Distance < B.Distance;
        });
        if (NearbyActors.Num() > MaxActors)
        {
            NearbyActors.SetNum(MaxActors);
        }

        TArray<TSharedPtr<FJsonValue>> ActorsJson;
        for (const FActorDistance& Entry : NearbyActors)
        {
            const TSharedPtr<FJsonObject> Record = SerializeActorForObserve(
                Entry.Actor, PlayerLocation, PlayerForward, Entry.Distance,
                PIEWorld, bIncludeLOS, static_cast<float>(InteractionRange));
            ActorsJson.Add(MakeShared<FJsonValueObject>(bCompact ? CompactActor(*Record) : Record));
        }
        Data->SetArrayField(TEXT("nearby_actors"), ActorsJson);
        Data->SetNumberField(TEXT("nearby_actor_count"), ActorsJson.Num());
        Data->SetNumberField(TEXT("total_actors_in_level"), TotalActors);
    }

    if (Sections.Contains(TEXT("game")))
    {
        TSharedPtr<FJsonObject> GameState = MakeShared<FJsonObject>();
        GameState->SetNumberField(TEXT("elapsed_time"), PIEWorld->GetTimeSeconds());
        GameState->SetStringField(TEXT("current_level"), PIEWorld->GetMapName());
        if (PIEWorld->IsPaused())
        {
            GameState->SetBoolField(TEXT("paused"), true);
        }
        if (!bCompact)
        {
            extern ENGINE_API float GAverageFPS;
            GameState->SetNumberField(TEXT("frame_count"), static_cast<double>(GFrameCounter));
            GameState->SetNumberField(TEXT("fps"), GAverageFPS);
        }
        Data->SetObjectField(TEXT("game_state"), GameState);
    }

    if (Sections.Contains(TEXT("ui")))
    {
        Data->SetObjectField(TEXT("ui"), FCortexQASnapshotOps::BuildUi(MaxWidgets));
    }
    if (Controller != nullptr && Sections.Contains(TEXT("aim")))
    {
        if (const TSharedPtr<FJsonObject> Aim = FCortexQASnapshotOps::BuildAim(
            Controller, PlayerPawn, Radius, InteractionRange, MaxWidgets))
        {
            Data->SetObjectField(TEXT("aim"), Aim);
        }
    }
    // Last, so lines logged by the reads above belong to this snapshot.
    if (Sections.Contains(TEXT("logs")))
    {
        Data->SetObjectField(TEXT("logs"), FCortexQASnapshotOps::BuildLogs(SinceCursor));
    }

    return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexQAWorldOps::GetActorState(const TSharedPtr<FJsonObject>& Params)
{
    UWorld* PIEWorld = FCortexQAUtils::GetPIEWorld();
    if (PIEWorld == nullptr)
    {
        return FCortexQAUtils::PIENotActiveError();
    }

    FString ActorId;
    if (!Params.IsValid() || !Params->TryGetStringField(TEXT("actor"), ActorId) || ActorId.IsEmpty())
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::InvalidField,
            TEXT("Missing required param: actor"));
    }

    FCortexCommandResult FindError;
    AActor* Actor = FCortexEditorUtils::FindActor(PIEWorld, ActorId, FindError);
    if (Actor == nullptr)
    {
        return FindError;
    }

    return FCortexCommandRouter::Success(SerializeActorDetailed(Actor, PIEWorld));
}

FCortexCommandResult FCortexQAWorldOps::GetPlayerState(const TSharedPtr<FJsonObject>& Params)
{
    (void)Params;

    UWorld* PIEWorld = FCortexQAUtils::GetPIEWorld();
    if (PIEWorld == nullptr)
    {
        return FCortexQAUtils::PIENotActiveError();
    }

    APawn* Pawn = FCortexQAUtils::GetPlayerPawn(PIEWorld);
    if (Pawn == nullptr)
    {
        return FCortexCommandRouter::Error(
            CortexErrorCodes::ActorNotFound,
            TEXT("No player pawn found"));
    }

    APlayerController* PC = FCortexQAUtils::GetPlayerController(PIEWorld);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    FCortexQAUtils::SetVectorArray(Data, TEXT("location"), Pawn->GetActorLocation());
    FCortexQAUtils::SetRotatorArray(Data, TEXT("rotation"), Pawn->GetActorRotation());
    FCortexQAUtils::SetVectorArray(Data, TEXT("velocity"), Pawn->GetVelocity());
    Data->SetNumberField(TEXT("speed"), Pawn->GetVelocity().Size());
    Data->SetBoolField(TEXT("is_moving"), !Pawn->GetVelocity().IsNearlyZero());
    Data->SetStringField(TEXT("pawn_class"), Pawn->GetClass()->GetName());
    Data->SetStringField(TEXT("controller_class"), PC->GetClass()->GetName());

    UCharacterMovementComponent* CharacterMovement = Pawn->FindComponentByClass<UCharacterMovementComponent>();
    Data->SetBoolField(TEXT("is_falling"), CharacterMovement != nullptr && CharacterMovement->IsFalling());
    Data->SetBoolField(TEXT("is_crouching"), CharacterMovement != nullptr && CharacterMovement->IsCrouching());

    if (APlayerCameraManager* CameraManager = PC->PlayerCameraManager)
    {
        FCortexQAUtils::SetVectorArray(Data, TEXT("camera_location"), CameraManager->GetCameraLocation());
        FCortexQAUtils::SetRotatorArray(Data, TEXT("camera_rotation"), CameraManager->GetCameraRotation());
        Data->SetNumberField(TEXT("camera_fov"), CameraManager->GetFOVAngle());
    }

    return FCortexCommandRouter::Success(Data);
}
