#include "CortexCommandRouter.h"
#include "CortexQACommandHandler.h"
#include "CortexQAWidgetTestTypes.h"
#include "CortexTypes.h"
#include "Components/WidgetComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "GameFramework/Actor.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace CortexQAWidgetInteractTest
{
	constexpr double WidgetInteractPIEWaitSeconds = 15.0;

	FCortexCommandRouter CreateWidgetRouter()
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("qa"), TEXT("Cortex QA"), TEXT("1.0.1"),
			MakeShared<FCortexQACommandHandler>());
		return Router;
	}

	UWorld* GetPIEWorld()
	{
		return GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
	}

	TFunction<bool()> WaitForPIEPlaying(FAutomationTestBase* Test)
	{
		TSharedRef<double> StartTime = MakeShared<double>(0.0);
		return [Test, StartTime]()
		{
			if (*StartTime == 0.0)
			{
				*StartTime = FPlatformTime::Seconds();
			}
			UWorld* PlayWorld = GetPIEWorld();
			if (PlayWorld != nullptr && PlayWorld->HasBegunPlay())
			{
				return true;
			}
			if (FPlatformTime::Seconds() - *StartTime > WidgetInteractPIEWaitSeconds)
			{
				Test->AddError(TEXT("Timed out waiting for PIE to begin play"));
				return true;
			}
			return false;
		};
	}

	TFunction<bool()> WaitForPIEStopped(FAutomationTestBase* Test)
	{
		TSharedRef<double> StartTime = MakeShared<double>(0.0);
		return [Test, StartTime]()
		{
			if (*StartTime == 0.0)
			{
				*StartTime = FPlatformTime::Seconds();
			}
			if (GetPIEWorld() == nullptr)
			{
				return true;
			}
			if (FPlatformTime::Seconds() - *StartTime > WidgetInteractPIEWaitSeconds)
			{
				Test->AddError(TEXT("Timed out waiting for PIE to stop"));
				return true;
			}
			return false;
		};
	}

	struct FWorldWidgetFixture
	{
		TWeakObjectPtr<AActor> Actor;
		TWeakObjectPtr<UWidgetComponent> WidgetComponent;
		TWeakObjectPtr<UCortexQAWorldTestWidget> Screen;
	};

	bool SpawnWorldWidgetFixture(FAutomationTestBase* Test, UWorld* World, FWorldWidgetFixture& OutFixture,
		EWidgetSpace Space = EWidgetSpace::World, const FVector2D& DrawSize = FVector2D(500.0, 400.0))
	{
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AActor* Actor = World->SpawnActor<AActor>(FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
		if (Actor == nullptr)
		{
			Test->AddError(TEXT("Failed to spawn world widget actor"));
			return false;
		}

		UWidgetComponent* Comp = NewObject<UWidgetComponent>(Actor, TEXT("WorldUI"));
		Comp->SetWidgetSpace(Space);
		Comp->SetDrawSize(DrawSize);
		Comp->SetTickWhenOffscreen(true);
		Comp->SetWidgetClass(UCortexQAWorldTestWidget::StaticClass());
		Comp->RegisterComponent();
		Comp->InitWidget();
		Comp->UpdateWidget();
		Comp->RequestRenderUpdate();

		OutFixture.Actor = Actor;
		OutFixture.WidgetComponent = Comp;
		OutFixture.Screen = Cast<UCortexQAWorldTestWidget>(Comp->GetUserWidgetObject());
		if (!OutFixture.Screen.IsValid())
		{
			Test->AddError(TEXT("WidgetComponent did not initialize UCortexQAWorldTestWidget"));
			return false;
		}
		return true;
	}

	bool WaitForComponentHittestGrid(FAutomationTestBase* Test, const TSharedRef<FWorldWidgetFixture>& Fixture, const TSharedRef<int32>& Ticks)
	{
		if (!Fixture->WidgetComponent.IsValid() || !Fixture->Screen.IsValid())
		{
			Test->AddError(TEXT("Fixture invalidated while waiting for render update"));
			return true;
		}
		Fixture->WidgetComponent->RequestRenderUpdate();
		++(*Ticks);
		if (*Ticks >= 3)
		{
			const TArray<FWidgetAndPointer> Path =
				Fixture->WidgetComponent->GetHitWidgetPath(FVector2D(110.0, 50.0), false);
			if (Path.Num() > 0)
			{
				return true;
			}
		}
		if (*Ticks > 60)
		{
			Test->AddError(TEXT("WidgetComponent HittestGrid never populated"));
			return true;
		}
		return false;
	}

	void CleanupFixture(const TSharedRef<FWorldWidgetFixture>& Fixture)
	{
		if (Fixture->Actor.IsValid())
		{
			Fixture->Actor->Destroy();
		}
	}

	void RunInWorldWidgetPIE(FAutomationTestBase* Test,
		TFunction<void(FAutomationTestBase&, const FWorldWidgetFixture&)> Body,
		const FVector2D& DrawSize = FVector2D(500.0, 400.0))
	{
		TSharedRef<FWorldWidgetFixture> Fixture = MakeShared<FWorldWidgetFixture>();
		TSharedRef<int32> Ticks = MakeShared<int32>(0);
		ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEPlaying(Test)));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Test, Fixture, DrawSize]()
		{
			UWorld* World = GetPIEWorld();
			if (World == nullptr)
			{
				Test->AddError(TEXT("No PIE world available"));
				return true;
			}
			SpawnWorldWidgetFixture(Test, World, *Fixture, EWidgetSpace::World, DrawSize);
			return true;
		}));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Test, Fixture, Ticks]()
		{
			if (!FApp::CanEverRender())
			{
				Test->AddInfo(TEXT("NullRHI/headless: UWidgetComponent skips DrawWidgetToRenderTarget; skipping rendered hit-test"));
				CleanupFixture(Fixture);
				return true;
			}
			return WaitForComponentHittestGrid(Test, Fixture, Ticks);
		}));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Test, Fixture, Body]()
		{
			if (FApp::CanEverRender() && Fixture->Screen.IsValid())
			{
				Body(*Test, *Fixture);
			}
			CleanupFixture(Fixture);
			return true;
		}));
		ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(WaitForPIEStopped(Test)));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQAInteractWidgetClickByNameTest,
	"Cortex.QA.InteractWidget.ClickByName",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQAInteractWidgetClickByNameTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexQAWidgetInteractTest;
	RunInWorldWidgetPIE(this, [](FAutomationTestBase& Test, const FWorldWidgetFixture& Fixture)
	{
		FCortexCommandRouter Router = CreateWidgetRouter();

		// 1. Click primary button by widget_name with omitted component (single WidgetComponent on actor).
		TSharedPtr<FJsonObject> ClickParams = MakeShared<FJsonObject>();
		ClickParams->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
		ClickParams->SetStringField(TEXT("action"), TEXT("click"));
		ClickParams->SetStringField(TEXT("widget_name"), TEXT("PrimaryButton"));

		const FCortexCommandResult ClickResult = Router.Execute(TEXT("qa.interact_widget"), ClickParams);
		Test.TestTrue(FString::Printf(TEXT("click PrimaryButton succeeds (%s: %s)"), *ClickResult.ErrorCode, *ClickResult.ErrorMessage),
			ClickResult.bSuccess && ClickResult.Data.IsValid());
		if (ClickResult.Data.IsValid())
		{
			Test.TestTrue(TEXT("hit is true"), ClickResult.Data->GetBoolField(TEXT("hit")));
			Test.TestTrue(TEXT("handled is true"), ClickResult.Data->GetBoolField(TEXT("handled")));
			Test.TestEqual(TEXT("hit_widget is PrimaryButton"), ClickResult.Data->GetStringField(TEXT("hit_widget")), FString(TEXT("PrimaryButton")));
			Test.TestEqual(TEXT("hit_widget_class is Button"), ClickResult.Data->GetStringField(TEXT("hit_widget_class")), FString(TEXT("Button")));
			const TArray<TSharedPtr<FJsonValue>>* HitPath = nullptr;
			Test.TestTrue(TEXT("hit_path is returned"), ClickResult.Data->TryGetArrayField(TEXT("hit_path"), HitPath) && HitPath && HitPath->Num() > 0);
		}
		Test.TestEqual(TEXT("native OnClicked fired once"), Fixture.Screen->PrimaryClickCount, 1);

		// 2. Click nested button inside embedded UserWidget by widget_name and explicit component.
		TSharedPtr<FJsonObject> NestedParams = MakeShared<FJsonObject>();
		NestedParams->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
		NestedParams->SetStringField(TEXT("component"), Fixture.WidgetComponent->GetName());
		NestedParams->SetStringField(TEXT("action"), TEXT("click"));
		NestedParams->SetStringField(TEXT("widget_name"), TEXT("NestedButton"));

		const FCortexCommandResult NestedResult = Router.Execute(TEXT("qa.interact_widget"), NestedParams);
		Test.TestTrue(FString::Printf(TEXT("click NestedButton succeeds (%s: %s)"), *NestedResult.ErrorCode, *NestedResult.ErrorMessage),
			NestedResult.bSuccess && NestedResult.Data.IsValid());
		if (NestedResult.Data.IsValid())
		{
			Test.TestEqual(TEXT("nested hit_widget is NestedButton"), NestedResult.Data->GetStringField(TEXT("hit_widget")), FString(TEXT("NestedButton")));
		}
		Test.TestEqual(TEXT("nested OnClicked fired once"), Fixture.Screen->NestedPanel->NestedClickCount, 1);
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQAInteractWidgetPressReleaseHoverScrollTest,
	"Cortex.QA.InteractWidget.PressReleaseHoverAndScroll",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQAInteractWidgetPressReleaseHoverScrollTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexQAWidgetInteractTest;
	RunInWorldWidgetPIE(this, [](FAutomationTestBase& Test, const FWorldWidgetFixture& Fixture)
	{
		FCortexCommandRouter Router = CreateWidgetRouter();

		// Hover passive label (hit: true, handled: false) and verify IsHovered.
		TSharedPtr<FJsonObject> HoverLabelParams = MakeShared<FJsonObject>();
		HoverLabelParams->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
		HoverLabelParams->SetStringField(TEXT("action"), TEXT("hover"));
		HoverLabelParams->SetStringField(TEXT("widget_name"), TEXT("PassiveLabel"));
		const FCortexCommandResult HoverLabelResult = Router.Execute(TEXT("qa.interact_widget"), HoverLabelParams);
		Test.TestTrue(TEXT("hover PassiveLabel succeeds"), HoverLabelResult.bSuccess && HoverLabelResult.Data.IsValid());
		if (HoverLabelResult.Data.IsValid())
		{
			Test.TestTrue(TEXT("passive hover hit is true"), HoverLabelResult.Data->GetBoolField(TEXT("hit")));
			Test.TestEqual(TEXT("passive hover hit_widget"), HoverLabelResult.Data->GetStringField(TEXT("hit_widget")), FString(TEXT("PassiveLabel")));
		}

		// Hover PrimaryButton by explicit widget-space coordinates (110, 50).
		TSharedPtr<FJsonObject> HoverBtnParams = MakeShared<FJsonObject>();
		HoverBtnParams->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
		HoverBtnParams->SetStringField(TEXT("action"), TEXT("hover"));
		HoverBtnParams->SetNumberField(TEXT("x"), 110.0);
		HoverBtnParams->SetNumberField(TEXT("y"), 50.0);
		const FCortexCommandResult HoverBtnResult = Router.Execute(TEXT("qa.interact_widget"), HoverBtnParams);
		Test.TestTrue(TEXT("hover PrimaryButton succeeds"), HoverBtnResult.bSuccess);
		Test.TestTrue(TEXT("PrimaryButton OnHovered fired"), Fixture.Screen->PrimaryHoverCount >= 1);

		// Press at (110, 50), then duplicate press refuses, then off-widget release releases capture cleanly.
		TSharedPtr<FJsonObject> PressParams = MakeShared<FJsonObject>();
		PressParams->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
		PressParams->SetStringField(TEXT("action"), TEXT("press"));
		PressParams->SetNumberField(TEXT("x"), 110.0);
		PressParams->SetNumberField(TEXT("y"), 50.0);
		const FCortexCommandResult PressResult = Router.Execute(TEXT("qa.interact_widget"), PressParams);
		Test.TestTrue(TEXT("press succeeds"), PressResult.bSuccess);
		Test.TestEqual(TEXT("OnPressed fired"), Fixture.Screen->PrimaryPressCount, 1);

		const FCortexCommandResult DupPressResult = Router.Execute(TEXT("qa.interact_widget"), PressParams);
		Test.TestFalse(TEXT("duplicate press refuses while key held"), DupPressResult.bSuccess);
		Test.TestEqual(TEXT("duplicate press error code"), DupPressResult.ErrorCode, CortexErrorCodes::InvalidOperation);

		// Release off-widget at empty corner (5, 5): capture routes the up event without firing OnClicked.
		const int32 ClicksBeforeOffRelease = Fixture.Screen->PrimaryClickCount;
		TSharedPtr<FJsonObject> OffReleaseParams = MakeShared<FJsonObject>();
		OffReleaseParams->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
		OffReleaseParams->SetStringField(TEXT("action"), TEXT("release"));
		OffReleaseParams->SetNumberField(TEXT("x"), 5.0);
		OffReleaseParams->SetNumberField(TEXT("y"), 5.0);
		const FCortexCommandResult OffReleaseResult = Router.Execute(TEXT("qa.interact_widget"), OffReleaseParams);
		Test.TestTrue(TEXT("off-widget release with capture succeeds"), OffReleaseResult.bSuccess);
		Test.TestEqual(TEXT("OnReleased fired"), Fixture.Screen->PrimaryReleaseCount, 1);
		Test.TestEqual(TEXT("off-widget release does not click PrimaryButton"),
			Fixture.Screen->PrimaryClickCount, ClicksBeforeOffRelease);

		// Rotated button (90 degrees) targeted by widget_name clicks cleanly.
		TSharedPtr<FJsonObject> RotClickParams = MakeShared<FJsonObject>();
		RotClickParams->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
		RotClickParams->SetStringField(TEXT("action"), TEXT("click"));
		RotClickParams->SetStringField(TEXT("widget_name"), TEXT("RotatedButton"));
		const FCortexCommandResult RotClickResult = Router.Execute(TEXT("qa.interact_widget"), RotClickParams);
		Test.TestTrue(TEXT("click on 90-deg rotated button succeeds"), RotClickResult.bSuccess);
		Test.TestEqual(TEXT("RotatedButton OnClicked fired"), Fixture.Screen->RotatedClickCount, 1);

		// Scroll down on ScrollList using scroll_delta = -3.0 (widget_name targeting).
		const float InitialScroll = Fixture.Screen->ScrollList->GetScrollOffset();
		TSharedPtr<FJsonObject> ScrollParams = MakeShared<FJsonObject>();
		ScrollParams->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
		ScrollParams->SetStringField(TEXT("action"), TEXT("scroll"));
		ScrollParams->SetStringField(TEXT("widget_name"), TEXT("ScrollList"));
		ScrollParams->SetNumberField(TEXT("scroll_delta"), -3.0);
		const FCortexCommandResult ScrollResult = Router.Execute(TEXT("qa.interact_widget"), ScrollParams);
		Test.TestTrue(TEXT("scroll on ScrollList succeeds"), ScrollResult.bSuccess && ScrollResult.Data.IsValid());
		if (ScrollResult.Data.IsValid())
		{
			Test.TestTrue(TEXT("scroll handled is true"), ScrollResult.Data->GetBoolField(TEXT("handled")));
		}
		Test.TestTrue(TEXT("ScrollList offset increased after scroll"), Fixture.Screen->ScrollList->GetScrollOffset() > InitialScroll);
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQAInteractWidgetValidationTest,
	"Cortex.QA.InteractWidget.ValidationAndNegatives",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQAInteractWidgetValidationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexQAWidgetInteractTest;
	FCortexCommandRouter Router = CreateWidgetRouter();

	if (GetPIEWorld() == nullptr)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("actor"), TEXT("AnyActor"));
		Params->SetStringField(TEXT("action"), TEXT("click"));
		Params->SetNumberField(TEXT("x"), 10.0);
		Params->SetNumberField(TEXT("y"), 10.0);
		const FCortexCommandResult NoPIE = Router.Execute(TEXT("qa.interact_widget"), Params);
		TestFalse(TEXT("requires PIE"), NoPIE.bSuccess);
		TestEqual(TEXT("PIE_NOT_ACTIVE"), NoPIE.ErrorCode, CortexErrorCodes::PIENotActive);
	}

	using namespace CortexQAWidgetInteractTest;
	RunInWorldWidgetPIE(this, [](FAutomationTestBase& Test, const FWorldWidgetFixture& Fixture)
	{
		using namespace CortexQAWidgetInteractTest;
		FCortexCommandRouter Router = CreateWidgetRouter();

		// Invalid action
		{
			TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
			P->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
			P->SetStringField(TEXT("action"), TEXT("double_tap"));
			P->SetNumberField(TEXT("x"), 10.0);
			P->SetNumberField(TEXT("y"), 10.0);
			const FCortexCommandResult R = Router.Execute(TEXT("qa.interact_widget"), P);
			Test.TestFalse(TEXT("invalid action rejected"), R.bSuccess);
			Test.TestEqual(TEXT("invalid action code"), R.ErrorCode, CortexErrorCodes::InvalidField);
		}
		// Both widget_name and x/y
		{
			TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
			P->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
			P->SetStringField(TEXT("action"), TEXT("click"));
			P->SetStringField(TEXT("widget_name"), TEXT("PrimaryButton"));
			P->SetNumberField(TEXT("x"), 10.0);
			P->SetNumberField(TEXT("y"), 10.0);
			const FCortexCommandResult R = Router.Execute(TEXT("qa.interact_widget"), P);
			Test.TestFalse(TEXT("mutually exclusive widget_name + coords rejected"), R.bSuccess);
			Test.TestEqual(TEXT("mutually exclusive code"), R.ErrorCode, CortexErrorCodes::InvalidField);
		}
		// Partial x without y
		{
			TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
			P->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
			P->SetStringField(TEXT("action"), TEXT("click"));
			P->SetNumberField(TEXT("x"), 10.0);
			const FCortexCommandResult R = Router.Execute(TEXT("qa.interact_widget"), P);
			Test.TestFalse(TEXT("partial x rejected"), R.bSuccess);
			Test.TestEqual(TEXT("partial x code"), R.ErrorCode, CortexErrorCodes::InvalidField);
		}
		// Negative coordinate
		{
			TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
			P->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
			P->SetStringField(TEXT("action"), TEXT("click"));
			P->SetNumberField(TEXT("x"), -1.0);
			P->SetNumberField(TEXT("y"), 10.0);
			const FCortexCommandResult R = Router.Execute(TEXT("qa.interact_widget"), P);
			Test.TestFalse(TEXT("negative coord rejected"), R.bSuccess);
			Test.TestEqual(TEXT("negative coord code"), R.ErrorCode, CortexErrorCodes::InvalidField);
		}
		// Out-of-bounds coordinate (>= DrawSize)
		{
			TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
			P->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
			P->SetStringField(TEXT("action"), TEXT("click"));
			P->SetNumberField(TEXT("x"), 999.0);
			P->SetNumberField(TEXT("y"), 10.0);
			const FCortexCommandResult R = Router.Execute(TEXT("qa.interact_widget"), P);
			Test.TestFalse(TEXT("out-of-bounds coord fails"), R.bSuccess);
			Test.TestEqual(TEXT("out-of-bounds code"), R.ErrorCode, CortexErrorCodes::InteractionFailed);
		}
		// Scroll without scroll_delta or zero scroll_delta
		{
			TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
			P->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
			P->SetStringField(TEXT("action"), TEXT("scroll"));
			P->SetStringField(TEXT("widget_name"), TEXT("ScrollList"));
			P->SetNumberField(TEXT("scroll_delta"), 0.0);
			const FCortexCommandResult R = Router.Execute(TEXT("qa.interact_widget"), P);
			Test.TestFalse(TEXT("zero scroll_delta rejected"), R.bSuccess);
			Test.TestEqual(TEXT("zero scroll_delta code"), R.ErrorCode, CortexErrorCodes::InvalidField);
		}
		// Out-of-float-range scroll_delta
		{
			TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
			P->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
			P->SetStringField(TEXT("action"), TEXT("scroll"));
			P->SetStringField(TEXT("widget_name"), TEXT("ScrollList"));
			P->SetNumberField(TEXT("scroll_delta"), 1e300);
			const FCortexCommandResult R = Router.Execute(TEXT("qa.interact_widget"), P);
			Test.TestFalse(TEXT("overflow scroll_delta rejected"), R.bSuccess);
			Test.TestEqual(TEXT("overflow scroll_delta code"), R.ErrorCode, CortexErrorCodes::InvalidField);
		}
		// button passed on hover
		{
			TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
			P->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
			P->SetStringField(TEXT("action"), TEXT("hover"));
			P->SetStringField(TEXT("widget_name"), TEXT("PrimaryButton"));
			P->SetStringField(TEXT("button"), TEXT("left"));
			const FCortexCommandResult R = Router.Execute(TEXT("qa.interact_widget"), P);
			Test.TestFalse(TEXT("button on hover rejected"), R.bSuccess);
			Test.TestEqual(TEXT("button on hover code"), R.ErrorCode, CortexErrorCodes::InvalidField);
		}
		// Unknown widget_name
		{
			TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
			P->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
			P->SetStringField(TEXT("action"), TEXT("click"));
			P->SetStringField(TEXT("widget_name"), TEXT("DoesNotExist"));
			const FCortexCommandResult R = Router.Execute(TEXT("qa.interact_widget"), P);
			Test.TestFalse(TEXT("unknown widget_name rejected"), R.bSuccess);
			Test.TestEqual(TEXT("WIDGET_NOT_FOUND"), R.ErrorCode, CortexErrorCodes::WidgetNotFound);
		}
		// Release with no hit and no active capture
		{
			TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
			P->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
			P->SetStringField(TEXT("action"), TEXT("release"));
			P->SetNumberField(TEXT("x"), 5.0);
			P->SetNumberField(TEXT("y"), 5.0);
			const FCortexCommandResult R = Router.Execute(TEXT("qa.interact_widget"), P);
			Test.TestFalse(TEXT("release missing hit without capture fails"), R.bSuccess);
			Test.TestEqual(TEXT("INTERACTION_FAILED"), R.ErrorCode, CortexErrorCodes::InteractionFailed);
		}
		// Unknown actor & screen-space WidgetComponent & ambiguous components
		{
			TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
			P->SetStringField(TEXT("actor"), TEXT("NoSuchActor_330"));
			P->SetStringField(TEXT("action"), TEXT("click"));
			P->SetNumberField(TEXT("x"), 10.0);
			P->SetNumberField(TEXT("y"), 10.0);
			const FCortexCommandResult R = Router.Execute(TEXT("qa.interact_widget"), P);
			Test.TestFalse(TEXT("unknown actor rejected"), R.bSuccess);
			Test.TestEqual(TEXT("ACTOR_NOT_FOUND"), R.ErrorCode, CortexErrorCodes::ActorNotFound);
		}
		// Second WidgetComponent with Space=Screen: ambiguous when component omitted, INVALID_OPERATION when selected
		{
			UWidgetComponent* ScreenComp = NewObject<UWidgetComponent>(Fixture.Actor.Get(), TEXT("ScreenUI"));
			ScreenComp->SetWidgetSpace(EWidgetSpace::Screen);
			ScreenComp->RegisterComponent();

			TSharedPtr<FJsonObject> Amb = MakeShared<FJsonObject>();
			Amb->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
			Amb->SetStringField(TEXT("action"), TEXT("click"));
			Amb->SetNumberField(TEXT("x"), 10.0);
			Amb->SetNumberField(TEXT("y"), 10.0);
			const FCortexCommandResult AmbR = Router.Execute(TEXT("qa.interact_widget"), Amb);
			Test.TestFalse(TEXT("ambiguous WidgetComponent rejected"), AmbR.bSuccess);
			Test.TestEqual(TEXT("AMBIGUOUS_COMPONENT"), AmbR.ErrorCode, CortexErrorCodes::AmbiguousComponent);

			Amb->SetStringField(TEXT("component"), TEXT("ScreenUI"));
			const FCortexCommandResult ScrR = Router.Execute(TEXT("qa.interact_widget"), Amb);
			Test.TestFalse(TEXT("screen-space WidgetComponent rejected"), ScrR.bSuccess);
			Test.TestEqual(TEXT("INVALID_OPERATION"), ScrR.ErrorCode, CortexErrorCodes::InvalidOperation);
		}
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQAInteractWidgetVirtualUserIsolationTest,
	"Cortex.QA.InteractWidget.VirtualUserSlotIsolation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQAInteractWidgetVirtualUserIsolationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	TSharedPtr<FSlateVirtualUserHandle> OccupiedSlot99;
	int32 Slot99UserIndex = INDEX_NONE;
	if (FSlateApplication::IsInitialized())
	{
		OccupiedSlot99 = FSlateApplication::Get().FindOrCreateVirtualUser(99);
		Slot99UserIndex = OccupiedSlot99->GetUserIndex();
	}

	CortexQAWidgetInteractTest::RunInWorldWidgetPIE(this,
		[OccupiedSlot99, Slot99UserIndex](FAutomationTestBase& Test, const CortexQAWidgetInteractTest::FWorldWidgetFixture& Fixture)
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("qa"), TEXT("Cortex QA"), TEXT("1.0.0"), MakeShared<FCortexQACommandHandler>());

		TSharedPtr<FJsonObject> ClickParams = MakeShared<FJsonObject>();
		ClickParams->SetStringField(TEXT("actor"), Fixture.Actor->GetPathName());
		ClickParams->SetStringField(TEXT("action"), TEXT("click"));
		ClickParams->SetStringField(TEXT("widget_name"), TEXT("PrimaryButton"));
		const FCortexCommandResult Res = Router.Execute(TEXT("qa.interact_widget"), ClickParams);
		Test.TestTrue(TEXT("interact_widget succeeds when slot 99 is preoccupied"), Res.bSuccess);
		Test.TestEqual(TEXT("PrimaryButton clicked with distinct virtual user"), Fixture.Screen->PrimaryClickCount, 1);
		if (FSlateApplication::IsInitialized() && OccupiedSlot99.IsValid())
		{
			Test.TestTrue(TEXT("preoccupied virtual slot 99 remains alive during PIE"),
				FSlateApplication::Get().GetUser(Slot99UserIndex).IsValid());
		}
	});

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, OccupiedSlot99, Slot99UserIndex]() mutable
	{
		if (FSlateApplication::IsInitialized() && OccupiedSlot99.IsValid())
		{
			TestTrue(TEXT("preoccupied slot 99 user stays registered after EndPIE"),
				FSlateApplication::Get().GetUser(Slot99UserIndex).IsValid());
			OccupiedSlot99.Reset();
		}
		return true;
	}));
	return true;
}
