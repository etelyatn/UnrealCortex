#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

class AActor;
class APawn;
class APlayerController;
class UWorld;

class FCortexQAUtils
{
public:
    static UWorld* GetPIEWorld();
    static APlayerController* GetPlayerController(UWorld* World);
    static APawn* GetPlayerPawn(UWorld* World);
    static FCortexCommandResult PIENotActiveError();

    /** Run another domain's command, such as umg or editor, through the command router. */
    static FCortexCommandResult Dispatch(const TCHAR* Command, const TSharedRef<FJsonObject>& Params);

    /** Check if an actor is engine-internal and should be filtered from QA observe results. */
    static bool IsEngineInternalActor(const AActor* Actor);

    static void SetVectorArray(TSharedPtr<FJsonObject> Json, const TCHAR* FieldName, const FVector& Value);
    static void SetRotatorArray(TSharedPtr<FJsonObject> Json, const TCHAR* FieldName, const FRotator& Value);
};
