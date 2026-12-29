#include "Camera/CameraActor.h"
#include "Camera/PlayerCameraManager.h"
#include "CortexCommandRouter.h"
#include "CortexQACommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace
{
    constexpr double LookAtPIEWaitSeconds = 15.0;
    constexpr double LookAtCameraHeightOffset = 500.0;

    FCortexCommandRouter CreateQARouterLookAtPIE()
    {
        FCortexCommandRouter Router;
        Router.RegisterDomain(TEXT("qa"), TEXT("Cortex QA"), TEXT("1.0.1"),
            MakeShared<FCortexQACommandHandler>());
        return Router;
    }

    TFunction<bool()> LookAtWaitForPIEPlaying(FAutomationTestBase* Test)
    {
        TSharedRef<double> StartTime = MakeShared<double>(0.0);
        return [Test, StartTime]()
        {
            if (*StartTime == 0.0)
            {
                *StartTime = FPlatformTime::Seconds();
            }
            UWorld* PlayWorld = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
            if (PlayWorld != nullptr && PlayWorld->HasBegunPlay())
            {
                const APlayerController* PC = PlayWorld->GetFirstPlayerController();
                if (PC != nullptr && PC->GetPawn() != nullptr && PC->PlayerCameraManager != nullptr)
                {
                    return true;
                }
            }
            if (FPlatformTime::Seconds() - *StartTime > LookAtPIEWaitSeconds)
            {
                Test->AddError(TEXT("Timed out waiting for PIE to begin play with a player pawn and camera manager"));
                return true;
            }
            return false;
        };
    }

    TFunction<bool()> LookAtWaitForPIEStopped(FAutomationTestBase* Test)
    {
        TSharedRef<double> StartTime = MakeShared<double>(0.0);
        return [Test, StartTime]()
        {
            if (*StartTime == 0.0)
            {
                *StartTime = FPlatformTime::Seconds();
            }
            if (GEditor == nullptr || GEditor->PlayWorld == nullptr)
            {
                return true;
            }
            if (FPlatformTime::Seconds() - *StartTime > LookAtPIEWaitSeconds)
            {
                Test->AddError(TEXT("Timed out waiting for PIE to stop"));
                return true;
            }
            return false;
        };
    }

    bool LookAtReadVector(const TSharedPtr<FJsonObject>& Json, const TCHAR* Field, FVector& OutVector)
    {
        const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
        if (!Json.IsValid() || !Json->TryGetArrayField(Field, Array) || Array == nullptr || Array->Num() != 3)
        {
            return false;
        }
        OutVector = FVector((*Array)[0]->AsNumber(), (*Array)[1]->AsNumber(), (*Array)[2]->AsNumber());
        return true;
    }

    TSharedPtr<FJsonValue> LookAtVectorValue(const FVector& Vector)
    {
        return MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{
            MakeShared<FJsonValueNumber>(Vector.X),
            MakeShared<FJsonValueNumber>(Vector.Y),
            MakeShared<FJsonValueNumber>(Vector.Z)
        });
    }

    TSharedPtr<FJsonValue> LookAtStringValue(const FString& Text)
    {
        return MakeShared<FJsonValueString>(Text);
    }

    TSharedPtr<FJsonObject> LookAtPointsParams(const TArray<TSharedPtr<FJsonValue>>& Points, double DurationMs)
    {
        TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
        Params->SetArrayField(TEXT("points"), Points);
        Params->SetNumberField(TEXT("duration_ms"), DurationMs);
        return Params;
    }

    /** One qa.look_at call and, when it is deferred, its later answer. */
    struct FLookAtCall
    {
        FCortexCommandResult Immediate;
        TOptional<FCortexCommandResult> Final;
        double StartGameTime = 0.0;
    };

    /** Shared between the latent steps of one test. */
    struct FLookAtFixture
    {
        TWeakObjectPtr<APlayerController> Controller;
        FVector ViewOrigin = FVector::ZeroVector;
        TWeakObjectPtr<ACameraActor> Marker;
        TSharedPtr<FLookAtCall> Call;

        /** A point the given yaw away from the viewpoint, at the viewpoint's height. */
        FVector PointAtYaw(double Yaw) const
        {
            return ViewOrigin + FRotator(0.0, Yaw, 0.0).Vector() * 1000.0;
        }

        double Yaw() const
        {
            return Controller.IsValid() ? FRotator::NormalizeAxis(Controller->GetControlRotation().Yaw) : 1000.0;
        }

        double Elapsed() const
        {
            return Controller.IsValid() ? Controller->GetWorld()->GetTimeSeconds() - Call->StartGameTime : 1000.0;
        }
    };

    TSharedRef<FLookAtCall> ExecuteLookAt(UWorld& World, const TSharedPtr<FJsonObject>& Params)
    {
        TSharedRef<FLookAtCall> Call = MakeShared<FLookAtCall>();
        Call->StartGameTime = World.GetTimeSeconds();
        FCortexCommandRouter Router = CreateQARouterLookAtPIE();
        Call->Immediate = Router.Execute(TEXT("qa.look_at"), Params, [Call](FCortexCommandResult Final)
        {
            Call->Final = MoveTemp(Final);
        });
        return Call;
    }

    /** Starts PIE, levels the view at yaw 0 and records the viewpoint. */
    void QueueLookAtPIE(FAutomationTestBase* Test, const TSharedRef<FLookAtFixture>& Fixture)
    {
        ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(LookAtWaitForPIEPlaying(Test)));
        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Test, Fixture]()
        {
            UWorld* PlayWorld = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
            APlayerController* PC = PlayWorld != nullptr ? PlayWorld->GetFirstPlayerController() : nullptr;
            if (PC == nullptr || PC->PlayerCameraManager == nullptr)
            {
                Test->AddError(TEXT("No player controller or camera manager"));
                return true;
            }
            Fixture->Controller = PC;
            PC->SetControlRotation(FRotator::ZeroRotator);
            return true;
        }));
        ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(0.5f));
        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Fixture]()
        {
            if (Fixture->Controller.IsValid())
            {
                Fixture->ViewOrigin = Fixture->Controller->PlayerCameraManager->GetCameraLocation();
            }
            return true;
        }));
    }

    void QueueEndLookAtPIE(FAutomationTestBase* Test)
    {
        ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(LookAtWaitForPIEStopped(Test)));
    }

    /** Waits until the call has answered, failing the test after 15 s. */
    void QueueWaitForAnswer(FAutomationTestBase* Test, const TSharedRef<FLookAtFixture>& Fixture)
    {
        TSharedRef<double> StartTime = MakeShared<double>(0.0);
        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Test, Fixture, StartTime]()
        {
            if (*StartTime == 0.0)
            {
                *StartTime = FPlatformTime::Seconds();
            }
            if (!Fixture->Call.IsValid() || Fixture->Call->Final.IsSet())
            {
                return true;
            }
            if (FPlatformTime::Seconds() - *StartTime > LookAtPIEWaitSeconds)
            {
                Test->AddError(TEXT("qa.look_at did not answer"));
                return true;
            }
            return false;
        }));
    }

    /** Runs the check once that much game time has passed since the call. */
    void QueueAtGameTime(const TSharedRef<FLookAtFixture>& Fixture, double Seconds, TFunction<void()> Check)
    {
        const double Deadline = LookAtPIEWaitSeconds;
        TSharedRef<double> StartTime = MakeShared<double>(0.0);
        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Fixture, Seconds, Check = MoveTemp(Check), StartTime, Deadline]()
        {
            if (*StartTime == 0.0)
            {
                *StartTime = FPlatformTime::Seconds();
            }
            if (Fixture->Call.IsValid() && Fixture->Controller.IsValid() && Fixture->Elapsed() < Seconds
                && FPlatformTime::Seconds() - *StartTime < Deadline)
            {
                return false;
            }
            Check();
            return true;
        }));
    }

    bool ExpectDeferred(FAutomationTestBase* Test, const TSharedRef<FLookAtCall>& Call)
    {
        return Test->TestTrue(
            *FString::Printf(TEXT("look_at should be deferred (%s %s)"), *Call->Immediate.ErrorCode, *Call->Immediate.ErrorMessage),
            Call->Immediate.bIsDeferred);
    }

    void ExpectError(FAutomationTestBase* Test, const TSharedPtr<FLookAtCall>& Call, const FString& Code, const TCHAR* What)
    {
        if (!Call.IsValid() || !Call->Final.IsSet())
        {
            Test->AddError(FString::Printf(TEXT("%s: no answer"), What));
            return;
        }
        Test->TestFalse(What, Call->Final->bSuccess);
        Test->TestEqual(What, Call->Final->ErrorCode, Code);
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexQALookAtCameraOffsetPIETest,
    "Cortex.QA.PIE.LookAtFromCamera",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQALookAtCameraOffsetPIETest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(LookAtWaitForPIEPlaying(this)));

    // Move the view target well above the pawn so the camera and pawn origins differ.
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this]()
    {
        UWorld* PlayWorld = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
        APlayerController* PC = PlayWorld != nullptr ? PlayWorld->GetFirstPlayerController() : nullptr;
        const APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
        if (Pawn == nullptr)
        {
            AddError(TEXT("No player pawn to offset the camera from"));
            return true;
        }

        FActorSpawnParameters SpawnParams;
        SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        ACameraActor* Camera = PlayWorld->SpawnActor<ACameraActor>(
            Pawn->GetActorLocation() + FVector(0.0, 0.0, LookAtCameraHeightOffset), FRotator::ZeroRotator, SpawnParams);
        if (Camera == nullptr)
        {
            AddError(TEXT("Failed to spawn the offset camera actor"));
            return true;
        }
        PC->SetViewTarget(Camera);
        return true;
    }));

    // The camera manager caches the view in its next update.
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(0.5f));

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this]()
    {
        UWorld* PlayWorld = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
        APlayerController* PC = PlayWorld != nullptr ? PlayWorld->GetFirstPlayerController() : nullptr;
        const APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
        if (Pawn == nullptr || PC->PlayerCameraManager == nullptr)
        {
            AddError(TEXT("No player pawn or camera manager to aim from"));
            return true;
        }

        const FVector CameraLocation = PC->PlayerCameraManager->GetCameraLocation();
        TestTrue(TEXT("fixture camera must be offset from the pawn origin"),
            FMath::Abs(CameraLocation.Z - Pawn->GetActorLocation().Z) > LookAtCameraHeightOffset * 0.5);

        // Straight ahead of the camera: the camera->target pitch is 0, the pawn->target pitch is clearly positive.
        const FVector Target = CameraLocation + FVector(1000.0, 0.0, 0.0);
        TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
        Params->SetArrayField(TEXT("target"), {
            MakeShared<FJsonValueNumber>(Target.X),
            MakeShared<FJsonValueNumber>(Target.Y),
            MakeShared<FJsonValueNumber>(Target.Z)
        });

        FCortexCommandRouter Router = CreateQARouterLookAtPIE();
        const FCortexCommandResult Result = Router.Execute(TEXT("qa.look_at"), Params);
        TestTrue(TEXT("look_at should succeed in PIE"), Result.bSuccess);
        if (!Result.bSuccess || !Result.Data.IsValid())
        {
            return true;
        }

        FVector ViewOrigin = FVector::ZeroVector;
        if (TestTrue(TEXT("look_at should report view_origin"), LookAtReadVector(Result.Data, TEXT("view_origin"), ViewOrigin)))
        {
            TestTrue(TEXT("view_origin should be the camera location, not the pawn origin"),
                ViewOrigin.Equals(CameraLocation, 1.0));
        }

        FVector ReportedRotation = FVector::ZeroVector;
        if (TestTrue(TEXT("look_at should report control_rotation"),
                LookAtReadVector(Result.Data, TEXT("control_rotation"), ReportedRotation)))
        {
            TestTrue(TEXT("reported pitch should aim camera->target (level)"), FMath::Abs(ReportedRotation.X) < 0.1);
            TestTrue(TEXT("reported yaw should aim camera->target (+X)"), FMath::Abs(ReportedRotation.Y) < 0.1);
        }

        const FRotator Control = PC->GetControlRotation();
        TestTrue(TEXT("applied control pitch should aim camera->target, not pawn->target"),
            FMath::Abs(FRotator::NormalizeAxis(Control.Pitch)) < 0.1);
        return true;
    }));

    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(LookAtWaitForPIEStopped(this)));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexQALookAtOverTimePIETest,
    "Cortex.QA.PIE.LookAtOverTime",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQALookAtOverTimePIETest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    TSharedRef<FLookAtFixture> Fixture = MakeShared<FLookAtFixture>();
    QueueLookAtPIE(this, Fixture);

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture]()
    {
        if (!Fixture->Controller.IsValid())
        {
            return true;
        }
        TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
        Params->SetField(TEXT("target"), LookAtVectorValue(Fixture->PointAtYaw(90.0)));
        Params->SetNumberField(TEXT("duration_ms"), 2000.0);
        Fixture->Call = ExecuteLookAt(*Fixture->Controller->GetWorld(), Params);
        if (ExpectDeferred(this, Fixture->Call.ToSharedRef()))
        {
            TestTrue(TEXT("transport deadline should exceed the turn"), Fixture->Call->Immediate.DeferredTimeoutSeconds > 2.0);
            TestTrue(TEXT("the view should not jump when the call starts"), FMath::Abs(Fixture->Yaw()) < 1.0);
        }
        return true;
    }));

    QueueAtGameTime(Fixture, 1.0, [this, Fixture]()
    {
        const double Expected = 90.0 * Fixture->Elapsed() / 2.0;
        TestFalse(TEXT("look_at should still be turning at half time"), Fixture->Call.IsValid() && Fixture->Call->Final.IsSet());
        // The view holds what the previous frame's poll set, so allow a few frames behind.
        TestTrue(*FString::Printf(TEXT("yaw %.1f should follow an even rate (about %.1f)"), Fixture->Yaw(), Expected),
            Fixture->Yaw() <= Expected + 1.0 && Fixture->Yaw() >= Expected - 12.0);
    });

    QueueWaitForAnswer(this, Fixture);

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture]()
    {
        if (!Fixture->Call.IsValid() || !Fixture->Call->Final.IsSet())
        {
            return true;
        }
        const FCortexCommandResult& Result = Fixture->Call->Final.GetValue();
        TestTrue(TEXT("timed look_at should succeed"), Result.bSuccess);
        TestTrue(TEXT("the view should end on the target"), FMath::Abs(Fixture->Yaw() - 90.0) < 0.5);
        double Duration = 0.0;
        TestTrue(TEXT("the reply should report duration_seconds"),
            Result.Data.IsValid() && Result.Data->TryGetNumberField(TEXT("duration_seconds"), Duration));
        TestTrue(TEXT("the turn should take the requested game time"), Duration >= 2.0 && Duration < 3.0);
        FVector Reported = FVector::ZeroVector;
        TestTrue(TEXT("the reply should report the final control_rotation"),
            LookAtReadVector(Result.Data, TEXT("control_rotation"), Reported) && FMath::Abs(Reported.Y - 90.0) < 0.5);
        return true;
    }));

    QueueEndLookAtPIE(this);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexQALookAtSweepPIETest,
    "Cortex.QA.PIE.LookAtSweep",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQALookAtSweepPIETest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    TSharedRef<FLookAtFixture> Fixture = MakeShared<FLookAtFixture>();
    QueueLookAtPIE(this, Fixture);

    // Three equal shares of 1 s: turn to yaw 60, turn to the marker at yaw -60, then stay on the marker.
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture]()
    {
        if (!Fixture->Controller.IsValid())
        {
            return true;
        }
        UWorld* World = Fixture->Controller->GetWorld();
        FActorSpawnParameters SpawnParams;
        SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        Fixture->Marker = World->SpawnActor<ACameraActor>(Fixture->PointAtYaw(-60.0), FRotator::ZeroRotator, SpawnParams);
        if (!Fixture->Marker.IsValid())
        {
            AddError(TEXT("Failed to spawn the marker actor"));
            return true;
        }
        const FString Marker = Fixture->Marker->GetName();
        Fixture->Call = ExecuteLookAt(*World, LookAtPointsParams(
            { LookAtVectorValue(Fixture->PointAtYaw(60.0)), LookAtStringValue(Marker), LookAtStringValue(Marker) }, 3000.0));
        ExpectDeferred(this, Fixture->Call.ToSharedRef());
        return true;
    }));

    QueueAtGameTime(Fixture, 0.5, [this, Fixture]()
    {
        TestTrue(*FString::Printf(TEXT("half way to the first point, yaw %.1f"), Fixture->Yaw()),
            Fixture->Yaw() > 10.0 && Fixture->Yaw() < 50.0);
    });
    QueueAtGameTime(Fixture, 1.5, [this, Fixture]()
    {
        TestTrue(*FString::Printf(TEXT("between the first point and the marker, yaw %.1f"), Fixture->Yaw()),
            Fixture->Yaw() > -35.0 && Fixture->Yaw() < 35.0);
    });
    QueueAtGameTime(Fixture, 2.3, [this, Fixture]()
    {
        TestTrue(*FString::Printf(TEXT("on the marker, yaw %.1f"), Fixture->Yaw()), FMath::Abs(Fixture->Yaw() + 60.0) < 1.0);
        if (Fixture->Marker.IsValid())
        {
            Fixture->Marker->SetActorLocation(Fixture->PointAtYaw(-100.0));
        }
    });
    QueueAtGameTime(Fixture, 2.6, [this, Fixture]()
    {
        TestTrue(*FString::Printf(TEXT("a repeated point should track the moved marker, yaw %.1f"), Fixture->Yaw()),
            FMath::Abs(Fixture->Yaw() + 100.0) < 1.0);
    });

    QueueWaitForAnswer(this, Fixture);

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture]()
    {
        if (Fixture->Call.IsValid() && Fixture->Call->Final.IsSet())
        {
            TestTrue(TEXT("sweep should succeed"), Fixture->Call->Final->bSuccess);
            TestTrue(TEXT("the sweep should end on the marker"), FMath::Abs(Fixture->Yaw() + 100.0) < 1.0);
        }
        return true;
    }));

    // A target destroyed mid-turn ends the turn.
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture]()
    {
        if (!Fixture->Controller.IsValid() || !Fixture->Marker.IsValid())
        {
            return true;
        }
        Fixture->Call = ExecuteLookAt(*Fixture->Controller->GetWorld(),
            LookAtPointsParams({ LookAtStringValue(Fixture->Marker->GetName()) }, 5000.0));
        ExpectDeferred(this, Fixture->Call.ToSharedRef());
        Fixture->Marker->Destroy();
        return true;
    }));
    QueueWaitForAnswer(this, Fixture);
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture]()
    {
        ExpectError(this, Fixture->Call, CortexErrorCodes::ActorNotFound, TEXT("destroyed target"));
        return true;
    }));

    QueueEndLookAtPIE(this);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexQALookAtRefusalPIETest,
    "Cortex.QA.PIE.LookAtRefusals",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQALookAtRefusalPIETest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    TSharedRef<FLookAtFixture> Fixture = MakeShared<FLookAtFixture>();
    QueueLookAtPIE(this, Fixture);

    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture]()
    {
        if (!Fixture->Controller.IsValid())
        {
            return true;
        }
        UWorld& World = *Fixture->Controller->GetWorld();
        const TSharedPtr<FJsonValue> Ahead = LookAtVectorValue(Fixture->PointAtYaw(90.0));

        const auto Refused = [this, &World](const TCHAR* What, const TSharedPtr<FJsonObject>& Params, const FString& Code)
        {
            const TSharedRef<FLookAtCall> Call = ExecuteLookAt(World, Params);
            TestFalse(What, Call->Immediate.bSuccess);
            TestEqual(What, Call->Immediate.ErrorCode, Code);
        };
        const auto TargetAndDuration = [&Ahead](const TSharedPtr<FJsonValue>& Duration)
        {
            TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
            Params->SetField(TEXT("target"), Ahead);
            Params->SetField(TEXT("duration_ms"), Duration);
            return Params;
        };

        Refused(TEXT("neither target nor points"), MakeShared<FJsonObject>(), CortexErrorCodes::InvalidField);

        TSharedPtr<FJsonObject> Both = LookAtPointsParams({ Ahead }, 500.0);
        Both->SetField(TEXT("target"), Ahead);
        Refused(TEXT("both target and points"), Both, CortexErrorCodes::InvalidField);

        TSharedPtr<FJsonObject> NoDuration = MakeShared<FJsonObject>();
        NoDuration->SetArrayField(TEXT("points"), { Ahead });
        Refused(TEXT("points without duration_ms"), NoDuration, CortexErrorCodes::InvalidField);

        TSharedPtr<FJsonObject> UnknownNoDuration = MakeShared<FJsonObject>();
        UnknownNoDuration->SetArrayField(TEXT("points"), { LookAtStringValue(TEXT("NoSuchActor_508")) });
        Refused(TEXT("points without duration_ms are refused before actors are looked up"),
            UnknownNoDuration, CortexErrorCodes::InvalidField);

        TSharedPtr<FJsonObject> BadElement = MakeShared<FJsonObject>();
        BadElement->SetArrayField(TEXT("target"), {
            MakeShared<FJsonValueNumber>(1.0), LookAtStringValue(TEXT("bad")), MakeShared<FJsonValueNumber>(3.0)
        });
        Refused(TEXT("a coordinate that is not a number"), BadElement, CortexErrorCodes::InvalidField);

        Refused(TEXT("empty points"), LookAtPointsParams({}, 500.0), CortexErrorCodes::InvalidField);

        TSharedPtr<FJsonObject> NotArray = MakeShared<FJsonObject>();
        NotArray->SetStringField(TEXT("points"), TEXT("PlayerStart"));
        NotArray->SetNumberField(TEXT("duration_ms"), 500.0);
        Refused(TEXT("points that are not an array"), NotArray, CortexErrorCodes::InvalidField);

        Refused(TEXT("zero duration_ms"), TargetAndDuration(MakeShared<FJsonValueNumber>(0.0)), CortexErrorCodes::InvalidValue);
        Refused(TEXT("duration_ms above 30000"), TargetAndDuration(MakeShared<FJsonValueNumber>(30001.0)), CortexErrorCodes::InvalidValue);
        Refused(TEXT("duration_ms as a string"), TargetAndDuration(LookAtStringValue(TEXT("500"))), CortexErrorCodes::InvalidValue);

        Refused(TEXT("an unknown actor in points"),
            LookAtPointsParams({ Ahead, LookAtStringValue(TEXT("NoSuchActor_508")) }, 500.0), CortexErrorCodes::ActorNotFound);

        TestTrue(TEXT("a refused call must not turn the view"), FMath::Abs(Fixture->Yaw()) < 0.5);
        return true;
    }));

    QueueEndLookAtPIE(this);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexQALookAtInterruptedPIETest,
    "Cortex.QA.PIE.LookAtInterrupted",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQALookAtInterruptedPIETest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    TSharedRef<FLookAtFixture> Fixture = MakeShared<FLookAtFixture>();
    QueueLookAtPIE(this, Fixture);

    // The newest call wins: an immediate look_at ends the running turn.
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture]()
    {
        if (!Fixture->Controller.IsValid())
        {
            return true;
        }
        UWorld& World = *Fixture->Controller->GetWorld();
        Fixture->Call = ExecuteLookAt(World, LookAtPointsParams({ LookAtVectorValue(Fixture->PointAtYaw(90.0)) }, 5000.0));
        ExpectDeferred(this, Fixture->Call.ToSharedRef());

        TSharedPtr<FJsonObject> Instant = MakeShared<FJsonObject>();
        Instant->SetField(TEXT("target"), LookAtVectorValue(Fixture->PointAtYaw(-90.0)));
        TestTrue(TEXT("the immediate look_at should succeed"), ExecuteLookAt(World, Instant)->Immediate.bSuccess);
        return true;
    }));
    QueueWaitForAnswer(this, Fixture);
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture]()
    {
        ExpectError(this, Fixture->Call, CortexErrorCodes::InvalidOperation, TEXT("replaced turn"));
        TestTrue(TEXT("the replaced turn must not move the view again"), FMath::Abs(Fixture->Yaw() + 90.0) < 0.5);
        return true;
    }));

    // A paused game never finishes the turn: it gives up before the transport would.
    TSharedRef<double> PausedAt = MakeShared<double>(0.0);
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture, PausedAt]()
    {
        if (!Fixture->Controller.IsValid())
        {
            return true;
        }
        Fixture->Call = ExecuteLookAt(*Fixture->Controller->GetWorld(),
            LookAtPointsParams({ LookAtVectorValue(Fixture->PointAtYaw(90.0)) }, 500.0));
        ExpectDeferred(this, Fixture->Call.ToSharedRef());
        TestTrue(TEXT("fixture game must pause"), Fixture->Controller->SetPause(true));
        *PausedAt = FPlatformTime::Seconds();
        return true;
    }));
    QueueWaitForAnswer(this, Fixture);
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture, PausedAt]()
    {
        ExpectError(this, Fixture->Call, CortexErrorCodes::Timeout, TEXT("paused turn"));
        if (Fixture->Call.IsValid())
        {
            TestTrue(TEXT("the turn should give up before the transport deadline"),
                FPlatformTime::Seconds() - *PausedAt < Fixture->Call->Immediate.DeferredTimeoutSeconds);
        }
        if (Fixture->Controller.IsValid())
        {
            Fixture->Controller->SetPause(false);
        }
        return true;
    }));

    QueueEndLookAtPIE(this);
    return true;
}
