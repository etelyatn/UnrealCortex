#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class APawn;
class APlayerController;

/** The parts of qa.observe_state that stand in for a screenshot: live UI, aim and new log lines. */
class FCortexQASnapshotOps
{
public:
    /** Track the start of each PIE run, where the first log window begins. */
    static void Startup();
    static void Shutdown();

    /** The compact live tree of the viewport, or {error, message} when umg refuses. */
    static TSharedPtr<FJsonObject> BuildUi(int32 MaxWidgets);

    /**
     * What the camera center hits within Range, with the screens of the hit actor's
     * WidgetComponents. Null when nothing is hit.
     */
    static TSharedPtr<FJsonObject> BuildAim(APlayerController* Controller, const APawn* Pawn,
        double Range, double InteractionRange, int32 MaxWidgets);

    /**
     * Errors and warnings after SinceCursor, or after the previous successful read of this PIE run.
     * Only a successful read moves the window.
     */
    static TSharedPtr<FJsonObject> BuildLogs(TOptional<int64> SinceCursor);
};
