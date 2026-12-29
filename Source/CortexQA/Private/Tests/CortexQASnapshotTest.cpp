// qa.observe_state as the text snapshot: sections, compact records, live UI, aim and log summary.

#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "CortexQAWidgetTestTypes.h"
#include "CortexTypes.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/WidgetComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Misc/App.h"
#include "Modules/ModuleManager.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SWidget.h"

/** Carries the log lines the snapshot must report; its test does not count them as its own. */
DEFINE_LOG_CATEGORY_STATIC(LogCortexSnapshotProbe, Log, All);

class FCortexQASnapshotProbeTestBase : public FAutomationTestBase
{
public:
	FCortexQASnapshotProbeTestBase(const FString& InName, const bool bInComplexTask)
		: FAutomationTestBase(InName, bInComplexTask)
	{
	}

	virtual bool ShouldCaptureLogCategory(const FName& Category) const override
	{
		return Category != LogCortexSnapshotProbe.GetCategoryName();
	}
};

namespace CortexQASnapshotTest
{
	constexpr double PIEWaitSeconds = 15.0;
	constexpr float SettleSeconds = 0.3f;

	struct FState
	{
		TStrongObjectPtr<UUserWidget> Screen;
		TSharedPtr<SWidget> SlateHold;
		TWeakObjectPtr<AActor> Aimed;
	};

	/** The real command registry, so qa reaches umg and editor the way a client call does. */
	FCortexCommandResult Observe(const TSharedRef<FJsonObject>& Params)
	{
		return FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
			.GetCommandRouter()
			.Execute(TEXT("qa.observe_state"), Params);
	}

	TSharedRef<FJsonObject> Include(std::initializer_list<const TCHAR*> Sections)
	{
		const TSharedRef<FJsonObject> Params = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const TCHAR* Section : Sections)
		{
			Values.Add(MakeShared<FJsonValueString>(Section));
		}
		Params->SetArrayField(TEXT("include"), Values);
		return Params;
	}

	UWorld* PlayWorld()
	{
		return GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
	}

	TFunction<bool()> WaitForPIE(FAutomationTestBase* Test, const bool bPlaying)
	{
		TSharedRef<double> Start = MakeShared<double>(0.0);
		return [Test, Start, bPlaying]()
		{
			if (*Start == 0.0)
			{
				*Start = FPlatformTime::Seconds();
			}
			const UWorld* World = PlayWorld();
			const bool bDone = bPlaying
				? World != nullptr && World->HasBegunPlay() && World->GetFirstPlayerController() != nullptr
					&& World->GetFirstPlayerController()->GetPawn() != nullptr
				: World == nullptr;
			if (bDone)
			{
				return true;
			}
			if (FPlatformTime::Seconds() - *Start > PIEWaitSeconds)
			{
				Test->AddError(bPlaying ? TEXT("Timed out waiting for PIE with a pawn") : TEXT("Timed out waiting for PIE to stop"));
				return true;
			}
			return false;
		};
	}

	const TSharedPtr<FJsonObject> Object(const TSharedPtr<FJsonObject>& Parent, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Child = nullptr;
		return Parent.IsValid() && Parent->TryGetObjectField(Field, Child) ? *Child : nullptr;
	}

	/** True when any listed widget under Parent.screens shows Text. */
	bool ScreensShow(const TSharedPtr<FJsonObject>& Parent, const TCHAR* Text)
	{
		const TArray<TSharedPtr<FJsonValue>>* Screens = nullptr;
		if (!Parent.IsValid() || !Parent->TryGetArrayField(TEXT("screens"), Screens))
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Screen : *Screens)
		{
			const TArray<TSharedPtr<FJsonValue>>* Widgets = nullptr;
			if (!Screen->AsObject()->TryGetArrayField(TEXT("widgets"), Widgets))
			{
				continue;
			}
			for (const TSharedPtr<FJsonValue>& Widget : *Widgets)
			{
				FString Shown;
				if (Widget->AsObject()->TryGetStringField(TEXT("text"), Shown) && Shown == Text)
				{
					return true;
				}
			}
		}
		return false;
	}

	/** The repeat count of the log entry containing Text, or 0. */
	int32 LogCount(const FCortexCommandResult& Result, const TCHAR* Text)
	{
		const TSharedPtr<FJsonObject> Logs = Object(Result.Data, TEXT("logs"));
		const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
		if (!Logs.IsValid() || !Logs->TryGetArrayField(TEXT("entries"), Entries))
		{
			return 0;
		}
		for (const TSharedPtr<FJsonValue>& Entry : *Entries)
		{
			if (Entry->AsObject()->GetStringField(TEXT("message")).Contains(Text, ESearchCase::CaseSensitive))
			{
				return static_cast<int32>(Entry->AsObject()->GetNumberField(TEXT("count")));
			}
		}
		return 0;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQASnapshotParamsTest,
	"Cortex.QA.Snapshot.InvalidParams",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQASnapshotParamsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexQASnapshotTest;

	TestEqual(TEXT("unknown section"), Observe(Include({ TEXT("screenshot") })).ErrorCode,
		FString(CortexErrorCodes::InvalidField));
	TestEqual(TEXT("empty include"), Observe(Include({})).ErrorCode, FString(CortexErrorCodes::InvalidField));

	const TSharedRef<FJsonObject> NotArray = MakeShared<FJsonObject>();
	NotArray->SetStringField(TEXT("include"), TEXT("ui"));
	TestEqual(TEXT("include not an array"), Observe(NotArray).ErrorCode, FString(CortexErrorCodes::InvalidField));

	for (const TCHAR* Param : { TEXT("max_widgets"), TEXT("since_cursor") })
	{
		const TSharedRef<FJsonObject> Negative = MakeShared<FJsonObject>();
		Negative->SetNumberField(Param, -1.0);
		TestEqual(FString::Printf(TEXT("negative %s"), Param), Observe(Negative).ErrorCode,
			FString(CortexErrorCodes::InvalidValue));
	}

	for (const TCHAR* Param : { TEXT("compact"), TEXT("max_widgets"), TEXT("since_cursor") })
	{
		const TSharedRef<FJsonObject> Wrong = MakeShared<FJsonObject>();
		Wrong->SetStringField(Param, TEXT("1"));
		TestEqual(FString::Printf(TEXT("%s of the wrong type"), Param), Observe(Wrong).ErrorCode,
			FString(CortexErrorCodes::InvalidField));
	}
	return true;
}

IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(
	FCortexQASnapshotPIETest,
	FCortexQASnapshotProbeTestBase,
	"Cortex.QA.PIE.TextSnapshot",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexQASnapshotPIETest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexQASnapshotTest;
	if (!FApp::CanEverRender())
	{
		AddInfo(TEXT("Skipped: needs a rendering PIE viewport"));
		return true;
	}
	TSharedRef<FState> State = MakeShared<FState>();

	UE_LOG(LogCortexSnapshotProbe, Warning, TEXT("CortexSnapshotBeforePIE"));

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIE(this, true)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		UWorld* World = PlayWorld();
		APlayerController* Controller = World != nullptr ? World->GetFirstPlayerController() : nullptr;
		if (Controller == nullptr || Controller->PlayerCameraManager == nullptr)
		{
			AddError(TEXT("No PIE player camera"));
			return true;
		}
		UCortexQAWorldTestWidget* Screen =
			CreateWidget<UCortexQAWorldTestWidget>(World, UCortexQAWorldTestWidget::StaticClass());
		State->Screen.Reset(Screen);
		Screen->AddToViewport();
		State->SlateHold = Screen->TakeWidget();

		// An actor in front of the camera: a box for the trace, a component screen for its text.
		const APlayerCameraManager* Camera = Controller->PlayerCameraManager;
		const FVector Location = Camera->GetCameraLocation() + Camera->GetCameraRotation().Vector() * 300.0;
		AActor* Actor = World->SpawnActor<AActor>();
		UBoxComponent* Box = NewObject<UBoxComponent>(Actor, TEXT("AimBox"));
		Box->SetBoxExtent(FVector(60.0f));
		Box->SetCollisionProfileName(TEXT("BlockAll"));
		Actor->SetRootComponent(Box);
		Box->RegisterComponent();
		Actor->SetActorLocation(Location);

		UWidgetComponent* Prompt = NewObject<UWidgetComponent>(Actor, TEXT("Prompt"));
		Prompt->SetWidgetSpace(EWidgetSpace::Screen);
		Prompt->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Prompt->SetupAttachment(Box);
		Prompt->SetWidgetClass(UCortexQAWorldTestWidget::StaticClass());
		Prompt->RegisterComponent();
		Prompt->InitWidget();
		State->Aimed = Actor;
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(SettleSeconds));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		const FCortexCommandResult First = Observe(MakeShared<FJsonObject>());
		if (!TestTrue(FString::Printf(TEXT("snapshot succeeds (%s)"), *First.ErrorMessage), First.bSuccess))
		{
			return true;
		}

		TestTrue(TEXT("ui shows the viewport text"), ScreensShow(Object(First.Data, TEXT("ui")), TEXT("Passive")));
		TestEqual(TEXT("the first snapshot starts at PIE start"),
			LogCount(First, TEXT("CortexSnapshotBeforePIE")), 0);

		const TSharedPtr<FJsonObject> Aim = Object(First.Data, TEXT("aim"));
		if (TestNotNull(TEXT("aim reports the hit"), Aim.Get()) && State->Aimed.IsValid())
		{
			TestEqual(TEXT("aimed actor"), Aim->GetStringField(TEXT("actor")), State->Aimed->GetActorLabel());
			TestTrue(TEXT("aim distance"), Aim->GetNumberField(TEXT("distance")) > 0.0);
			const TArray<TSharedPtr<FJsonValue>>* Components = nullptr;
			TestTrue(TEXT("aimed component screen text"), Aim->TryGetArrayField(TEXT("widgets"), Components)
				&& Components->Num() == 1 && ScreensShow((*Components)[0]->AsObject(), TEXT("Passive")));
		}

		const TSharedPtr<FJsonObject> Player = Object(First.Data, TEXT("player"));
		if (TestNotNull(TEXT("player"), Player.Get()))
		{
			TestTrue(TEXT("compact player keeps location"), Player->HasField(TEXT("location")));
			TestFalse(TEXT("compact player drops velocity"), Player->HasField(TEXT("velocity")));
		}
		const TArray<TSharedPtr<FJsonValue>>* Actors = nullptr;
		if (TestTrue(TEXT("nearby actors"), First.Data->TryGetArrayField(TEXT("nearby_actors"), Actors))
			&& TestTrue(TEXT("at least one actor nearby"), Actors->Num() > 0))
		{
			TestTrue(TEXT("compact keeps at most 10 actors"), Actors->Num() <= 10);
			TestFalse(TEXT("compact actor drops location"), (*Actors)[0]->AsObject()->HasField(TEXT("location")));
			TestFalse(TEXT("the player's own controller and camera are not nearby actors"),
				Actors->ContainsByPredicate([](const TSharedPtr<FJsonValue>& Value)
				{
					const FString Class = Value->AsObject()->GetStringField(TEXT("class"));
					return Class == TEXT("PlayerController") || Class == TEXT("PlayerCameraManager");
				}));
		}

		const TSharedRef<FJsonObject> Full = Include({ TEXT("player"), TEXT("actors") });
		Full->SetBoolField(TEXT("compact"), false);
		const FCortexCommandResult Detailed = Observe(Full);
		if (TestTrue(TEXT("full snapshot succeeds"), Detailed.bSuccess))
		{
			TestTrue(TEXT("full player has velocity"),
				Object(Detailed.Data, TEXT("player"))->HasField(TEXT("velocity")));
			const TArray<TSharedPtr<FJsonValue>>* DetailedActors = nullptr;
			TestTrue(TEXT("full actor has location"),
				Detailed.Data->TryGetArrayField(TEXT("nearby_actors"), DetailedActors)
				&& DetailedActors->Num() > 0
				&& (*DetailedActors)[0]->AsObject()->HasField(TEXT("location")));
			TestFalse(TEXT("include leaves ui out"), Detailed.Data->HasField(TEXT("ui")));
			TestFalse(TEXT("include leaves logs out"), Detailed.Data->HasField(TEXT("logs")));
			TestFalse(TEXT("include leaves game out"), Detailed.Data->HasField(TEXT("game_state")));
			TestFalse(TEXT("include leaves aim out"), Detailed.Data->HasField(TEXT("aim")));
		}

		UE_LOG(LogCortexSnapshotProbe, Warning, TEXT("CortexSnapshotRepeat"));
		UE_LOG(LogCortexSnapshotProbe, Warning, TEXT("CortexSnapshotRepeat"));
		UE_LOG(LogCortexSnapshotProbe, Error, TEXT("CortexSnapshotBroken"));
		UE_LOG(LogCortexSnapshotProbe, Warning, TEXT("CortexSnapshotDoor"));
		UE_LOG(LogCortexSnapshotProbe, Warning, TEXT("cortexsnapshotdoor"));
		const FCortexCommandResult Second = Observe(Include({ TEXT("logs") }));
		if (TestTrue(TEXT("log snapshot succeeds"), Second.bSuccess))
		{
			TestEqual(TEXT("repeats are grouped"), LogCount(Second, TEXT("CortexSnapshotRepeat")), 2);
			TestEqual(TEXT("errors are listed"), LogCount(Second, TEXT("CortexSnapshotBroken")), 1);
			TestEqual(TEXT("messages differing in case stay apart"), LogCount(Second, TEXT("CortexSnapshotDoor")), 1);
			TestEqual(TEXT("the lower-case message is listed too"), LogCount(Second, TEXT("cortexsnapshotdoor")), 1);
			const TSharedPtr<FJsonObject> Logs = Object(Second.Data, TEXT("logs"));
			TestTrue(TEXT("warning count"), Logs->GetNumberField(TEXT("warnings")) >= 2.0);
			TestTrue(TEXT("error count"), Logs->GetNumberField(TEXT("errors")) >= 1.0);
			TestTrue(TEXT("cursor"), Logs->HasField(TEXT("cursor")));
		}
		const FCortexCommandResult Third = Observe(Include({ TEXT("logs") }));
		if (TestTrue(TEXT("next log snapshot succeeds"), Third.bSuccess))
		{
			TestEqual(TEXT("only lines since the previous snapshot"), LogCount(Third, TEXT("CortexSnapshotRepeat")), 0);
		}

		// Menus have no pawn: the snapshot still answers, without the player sections.
		APlayerController* Controller = PlayWorld()->GetFirstPlayerController();
		APawn* Pawn = Controller->GetPawn();
		Controller->UnPossess();
		if (Pawn != nullptr)
		{
			Pawn->Destroy();
		}
		const FCortexCommandResult NoPawn = Observe(MakeShared<FJsonObject>());
		if (TestTrue(TEXT("snapshot without a pawn succeeds"), NoPawn.bSuccess))
		{
			TestFalse(TEXT("no player section"), NoPawn.Data->HasField(TEXT("player")));
			TestTrue(TEXT("ui still there"), ScreensShow(Object(NoPawn.Data, TEXT("ui")), TEXT("Passive")));
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		if (State->Screen.IsValid())
		{
			State->Screen->RemoveFromParent();
		}
		State->SlateHold.Reset();
		State->Screen.Reset();
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIE(this, false)));
	return true;
}
