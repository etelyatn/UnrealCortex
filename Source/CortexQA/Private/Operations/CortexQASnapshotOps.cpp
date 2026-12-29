#include "Operations/CortexQASnapshotOps.h"

#include "CortexQAConditionUtils.h"
#include "CortexQAUtils.h"
#include "CortexLogSummary.h"
#include "Camera/PlayerCameraManager.h"
#include "CollisionQueryParams.h"
#include "Components/PrimitiveComponent.h"
#include "Components/WidgetComponent.h"
#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"

namespace
{
    /** Cursor the next log window starts after; -1 reads from the start of the buffer. */
    int64 GLogWindowStart = -1;
    FDelegateHandle GPreBeginPIEHandle;

    TSharedPtr<FJsonObject> Refusal(const FCortexCommandResult& Result)
    {
        TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
        Json->SetStringField(TEXT("error"), Result.ErrorCode);
        Json->SetStringField(TEXT("message"), Result.ErrorMessage);
        return Json;
    }

    FCortexCommandResult ReadLiveTree(const TSharedRef<FJsonObject>& Params, const int32 MaxWidgets)
    {
        Params->SetBoolField(TEXT("compact"), true);
        Params->SetNumberField(TEXT("max_nodes"), MaxWidgets);
        return FCortexQAUtils::Dispatch(TEXT("umg.get_live_tree"), Params);
    }
}

void FCortexQASnapshotOps::Startup()
{
    GPreBeginPIEHandle = FEditorDelegates::PreBeginPIE.AddLambda([](const bool)
    {
        GLogWindowStart = FCortexQAConditionUtils::LatestLogCursor().Get(-1);
    });
}

void FCortexQASnapshotOps::Shutdown()
{
    FEditorDelegates::PreBeginPIE.Remove(GPreBeginPIEHandle);
    GPreBeginPIEHandle.Reset();
    GLogWindowStart = -1;
}

TSharedPtr<FJsonObject> FCortexQASnapshotOps::BuildUi(const int32 MaxWidgets)
{
    const FCortexCommandResult Tree = ReadLiveTree(MakeShared<FJsonObject>(), MaxWidgets);
    if (!Tree.bSuccess || !Tree.Data.IsValid())
    {
        return Refusal(Tree);
    }
    TSharedPtr<FJsonObject> Ui = MakeShared<FJsonObject>();
    for (const TCHAR* Field : { TEXT("screens"), TEXT("widget_count"), TEXT("truncated") })
    {
        if (const TSharedPtr<FJsonValue> Value = Tree.Data->TryGetField(Field))
        {
            Ui->SetField(Field, Value);
        }
    }
    return Ui;
}

TSharedPtr<FJsonObject> FCortexQASnapshotOps::BuildAim(APlayerController* Controller, const APawn* Pawn,
    const double Range, const double InteractionRange, const int32 MaxWidgets)
{
    const APlayerCameraManager* Camera = Controller != nullptr ? Controller->PlayerCameraManager.Get() : nullptr;
    if (Camera == nullptr)
    {
        return nullptr;
    }
    const FVector Start = Camera->GetCameraLocation();
    const FVector End = Start + Camera->GetCameraRotation().Vector() * Range;
    FCollisionQueryParams TraceParams(SCENE_QUERY_STAT(CortexQAObserveAim), true);
    TraceParams.AddIgnoredActor(Pawn);
    FHitResult Hit;
    if (!Controller->GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, TraceParams))
    {
        return nullptr;
    }
    const AActor* Actor = Hit.GetActor();
    if (Actor == nullptr)
    {
        return nullptr;
    }

    TSharedPtr<FJsonObject> Aim = MakeShared<FJsonObject>();
    const FString Label = Actor->GetActorLabel();
    Aim->SetStringField(TEXT("actor"), Label.IsEmpty() ? Actor->GetName() : Label);
    Aim->SetStringField(TEXT("class"), Actor->GetClass()->GetName());
    if (const UPrimitiveComponent* HitComponent = Hit.GetComponent())
    {
        Aim->SetStringField(TEXT("component"), HitComponent->GetName());
    }
    const double Distance = FVector::Dist(Pawn != nullptr ? Pawn->GetActorLocation() : Start, Hit.ImpactPoint);
    Aim->SetNumberField(TEXT("distance"), FMath::RoundToDouble(Distance));
    Aim->SetBoolField(TEXT("in_interaction_range"), Distance <= InteractionRange);

    TArray<TSharedPtr<FJsonValue>> Widgets;
    TInlineComponentArray<UWidgetComponent*> Components(Actor);
    for (const UWidgetComponent* Component : Components)
    {
        const TSharedRef<FJsonObject> Params = MakeShared<FJsonObject>();
        Params->SetStringField(TEXT("actor"), Actor->GetPathName());
        Params->SetStringField(TEXT("component"), Component->GetName());
        const FCortexCommandResult Tree = ReadLiveTree(Params, MaxWidgets);
        double Count = 0.0;
        if (!Tree.bSuccess || !Tree.Data.IsValid()
            || !Tree.Data->TryGetNumberField(TEXT("widget_count"), Count) || Count < 1.0)
        {
            continue;
        }
        TSharedPtr<FJsonObject> Screen = MakeShared<FJsonObject>();
        Screen->SetStringField(TEXT("component"), Component->GetName());
        Screen->SetField(TEXT("screens"), Tree.Data->TryGetField(TEXT("screens")));
        Widgets.Add(MakeShared<FJsonValueObject>(Screen));
    }
    if (!Widgets.IsEmpty())
    {
        Aim->SetArrayField(TEXT("widgets"), Widgets);
    }
    return Aim;
}

TSharedPtr<FJsonObject> FCortexQASnapshotOps::BuildLogs(const TOptional<int64> SinceCursor)
{
    const FCortexCommandResult Logs = FCortexLogSummary::Read(
        [](const TSharedRef<FJsonObject>& Query) { return FCortexQAUtils::Dispatch(TEXT("editor.get_recent_logs"), Query); },
        SinceCursor.Get(GLogWindowStart));
    if (!Logs.bSuccess || !Logs.Data.IsValid())
    {
        return Refusal(Logs);
    }
    GLogWindowStart = static_cast<int64>(Logs.Data->GetNumberField(TEXT("cursor")));
    return Logs.Data;
}
