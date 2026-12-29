#include "Operations/CortexQASnapshotOps.h"

#include "CortexQAConditionUtils.h"
#include "CortexQAUtils.h"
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
    constexpr int32 LogPageLimit = 2000;
    constexpr int32 LogDistinctLimit = 10;
    constexpr int32 LogMessageLimit = 300;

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

    struct FLogLine
    {
        FString Severity;
        FString Category;
        FString Message;
        int32 Count = 0;
        int32 LastIndex = 0;
    };

    /** FString map keys ignore case; log lines that differ only in case are different messages. */
    struct FLogLineKeyFuncs : TDefaultMapKeyFuncs<FString, FLogLine, false>
    {
        static bool Matches(const FString& A, const FString& B)
        {
            return A.Equals(B, ESearchCase::CaseSensitive);
        }
        static uint32 GetKeyHash(const FString& Key)
        {
            return FCrc::StrCrc32(*Key);
        }
    };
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
    int64 Cursor = SinceCursor.Get(GLogWindowStart);
    int64 WindowEnd = -1;
    int32 Errors = 0;
    int32 Warnings = 0;
    int32 Index = 0;
    bool bLost = false;
    bool bHasMore = true;
    TMap<FString, FLogLine, FDefaultSetAllocator, FLogLineKeyFuncs> Lines;
    while (bHasMore)
    {
        const TSharedRef<FJsonObject> Query = MakeShared<FJsonObject>();
        Query->SetStringField(TEXT("severity"), TEXT("warning"));
        Query->SetNumberField(TEXT("since_seconds"), -1);
        Query->SetNumberField(TEXT("since_cursor"), static_cast<double>(Cursor));
        Query->SetNumberField(TEXT("limit"), LogPageLimit);
        if (WindowEnd >= 0)
        {
            Query->SetNumberField(TEXT("until_cursor"), static_cast<double>(WindowEnd));
        }
        const FCortexCommandResult Page = FCortexQAUtils::Dispatch(TEXT("editor.get_recent_logs"), Query);
        if (!Page.bSuccess || !Page.Data.IsValid())
        {
            return Refusal(Page);
        }

        if (WindowEnd < 0)
        {
            WindowEnd = static_cast<int64>(Page.Data->GetNumberField(TEXT("window_end_cursor")));
            bLost = Page.Data->GetBoolField(TEXT("lost_before_cursor"));
        }
        for (const TSharedPtr<FJsonValue>& Value : Page.Data->GetArrayField(TEXT("entries")))
        {
            const TSharedPtr<FJsonObject> Entry = Value->AsObject();
            const FString Severity = Entry->GetStringField(TEXT("severity"));
            const FString Category = Entry->GetStringField(TEXT("category"));
            const FString Message = Entry->GetStringField(TEXT("message")).Left(LogMessageLimit);
            (Severity == TEXT("error") ? Errors : Warnings) += 1;
            FLogLine& Line = Lines.FindOrAdd(Severity + TEXT("|") + Category + TEXT("|") + Message);
            Line.Severity = Severity;
            Line.Category = Category;
            Line.Message = Message;
            ++Line.Count;
            Line.LastIndex = ++Index;
        }
        const int64 Next = static_cast<int64>(Page.Data->GetNumberField(TEXT("next_cursor")));
        bHasMore = Page.Data->GetBoolField(TEXT("has_more")) && Next > Cursor;
        Cursor = Next;
    }
    // An empty buffer has no window end; the window then stays where it was.
    GLogWindowStart = WindowEnd >= 0 ? WindowEnd : Cursor;

    TArray<FLogLine> Newest;
    Lines.GenerateValueArray(Newest);
    Newest.Sort([](const FLogLine& A, const FLogLine& B) { return A.LastIndex > B.LastIndex; });
    Newest.SetNum(FMath::Min(Newest.Num(), LogDistinctLimit));

    TArray<TSharedPtr<FJsonValue>> Entries;
    for (int32 LineIndex = Newest.Num() - 1; LineIndex >= 0; --LineIndex)
    {
        const FLogLine& Line = Newest[LineIndex];
        TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
        Entry->SetStringField(TEXT("severity"), Line.Severity);
        Entry->SetStringField(TEXT("category"), Line.Category);
        Entry->SetStringField(TEXT("message"), Line.Message);
        Entry->SetNumberField(TEXT("count"), Line.Count);
        Entries.Add(MakeShared<FJsonValueObject>(Entry));
    }

    TSharedPtr<FJsonObject> Logs = MakeShared<FJsonObject>();
    Logs->SetNumberField(TEXT("errors"), Errors);
    Logs->SetNumberField(TEXT("warnings"), Warnings);
    Logs->SetArrayField(TEXT("entries"), Entries);
    Logs->SetNumberField(TEXT("cursor"), static_cast<double>(GLogWindowStart));
    if (bLost)
    {
        Logs->SetBoolField(TEXT("lost"), true);
    }
    return Logs;
}
