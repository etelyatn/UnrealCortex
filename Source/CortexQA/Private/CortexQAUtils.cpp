#include "CortexQAUtils.h"

#include "CortexCoreModule.h"
#include "CortexPIEUtils.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/Brush.h"
#include "Engine/World.h"
#include "GameFramework/Controller.h"
#include "GameFramework/DefaultPhysicsVolume.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Info.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/WorldSettings.h"
#include "Modules/ModuleManager.h"
#include "NavigationData.h"

UWorld* FCortexQAUtils::GetPIEWorld()
{
    return FCortexPIEUtils::GetPIEWorld();
}

APlayerController* FCortexQAUtils::GetPlayerController(UWorld* World)
{
    if (World == nullptr)
    {
        return nullptr;
    }

    return World->GetFirstPlayerController();
}

APawn* FCortexQAUtils::GetPlayerPawn(UWorld* World)
{
    APlayerController* PC = GetPlayerController(World);
    return (PC != nullptr) ? PC->GetPawn() : nullptr;
}

FCortexCommandResult FCortexQAUtils::PIENotActiveError()
{
    return FCortexPIEUtils::PIENotActiveError();
}

FCortexCommandResult FCortexQAUtils::Dispatch(const TCHAR* Command, const TSharedRef<FJsonObject>& Params)
{
    return FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
        .GetCommandRouter()
        .Execute(Command, Params);
}

bool FCortexQAUtils::IsEngineInternalActor(const AActor* Actor)
{
    if (Actor == nullptr)
    {
        return true;
    }

    return Actor->IsA<AWorldSettings>()
        || Actor->IsA<AGameModeBase>()
        || Actor->IsA<AGameStateBase>()
        || Actor->IsA<APlayerStart>()
        || Actor->IsA<AInfo>()
        // The plumbing behind a pawn and a level: none is something a player meets.
        || Actor->IsA<AController>()
        || Actor->IsA<APlayerCameraManager>()
        || Actor->IsA<ANavigationData>()
        || Actor->IsA<ADefaultPhysicsVolume>()
        || (Actor->GetWorld() != nullptr && Actor == Actor->GetWorld()->GetDefaultBrush());
}

void FCortexQAUtils::SetVectorArray(TSharedPtr<FJsonObject> Json, const TCHAR* FieldName, const FVector& Value)
{
    TArray<TSharedPtr<FJsonValue>> Array;
    Array.Add(MakeShared<FJsonValueNumber>(Value.X));
    Array.Add(MakeShared<FJsonValueNumber>(Value.Y));
    Array.Add(MakeShared<FJsonValueNumber>(Value.Z));
    Json->SetArrayField(FieldName, Array);
}

void FCortexQAUtils::SetRotatorArray(TSharedPtr<FJsonObject> Json, const TCHAR* FieldName, const FRotator& Value)
{
    TArray<TSharedPtr<FJsonValue>> Array;
    Array.Add(MakeShared<FJsonValueNumber>(Value.Pitch));
    Array.Add(MakeShared<FJsonValueNumber>(Value.Yaw));
    Array.Add(MakeShared<FJsonValueNumber>(Value.Roll));
    Json->SetArrayField(FieldName, Array);
}
