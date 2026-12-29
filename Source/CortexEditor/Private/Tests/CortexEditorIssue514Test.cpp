// Issue 514: a click with target=pie_window answered handled for both halves without clicking a button, because
// SButton runs its click only while hovered and the direct route never gave the widget its hover.
//
// Anonymous-namespace identifiers are module-unique for UE unity builds.

#include "Misc/AutomationTest.h"

#include "CortexEditorCommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBox.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexEditorIssue514Test
{
	struct FState
	{
		/** Keeps the handler (and its PIE state, which owns the pending click reply) alive for the whole test. */
		TSharedPtr<FCortexEditorCommandHandler> Handler;
		TSharedPtr<SWidget> Content;
		TSharedPtr<SButton> Button;
		TOptional<FVector2D> OriginalCursor;

		int32 Clicks = 0;
		int32 Frames = 0;
		bool bAnswered = false;
		bool bPressHandled = false;
		bool bReleaseHandled = false;
		/** The real pointer stays on the button on this machine, so the reported case cannot be set up. */
		bool bSkipped = false;
	};

	UGameViewportClient* GetPIEViewportClient()
	{
		const ULocalPlayer* LocalPlayer = GEditor != nullptr && GEditor->PlayWorld != nullptr
			? GEditor->PlayWorld->GetFirstLocalPlayerFromController()
			: nullptr;
		return LocalPlayer != nullptr ? LocalPlayer->ViewportClient.Get() : nullptr;
	}

	FVector2D GetButtonCenter(const SButton& Button)
	{
		const FGeometry& Geometry = Button.GetCachedGeometry();
		return Geometry.LocalToAbsolute(Geometry.GetLocalSize() * 0.5);
	}

	/** A screen point left of the button, still over the PIE viewport. */
	FVector2D GetPointBesideButton(const SButton& Button)
	{
		return GetButtonCenter(Button) - FVector2D(Button.GetCachedGeometry().GetAbsoluteSize().X, 0.0);
	}

	class FStartPIE : public IAutomationLatentCommand
	{
	public:
		FStartPIE(FAutomationTestBase* InTest, TSharedRef<FState> InState)
			: Test(InTest)
			, State(MoveTemp(InState))
		{
		}

		virtual bool Update() override
		{
			const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("mode"), TEXT("new_window"));
			const FCortexCommandResult Result = State->Handler->Execute(
				TEXT("start_pie"), Params,
				[](FCortexCommandResult) {});
			Test->TestTrue(TEXT("start_pie new_window is accepted"), Result.bIsDeferred);
			return true;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FState> State;
	};

	class FWaitForPIE : public IAutomationLatentCommand
	{
	public:
		explicit FWaitForPIE(FAutomationTestBase* InTest)
			: Test(InTest)
		{
		}

		virtual bool Update() override
		{
			const UGameViewportClient* Client = GetPIEViewportClient();
			if (Client != nullptr && GEditor->PlayWorld->HasBegunPlay() && Client->GetGameViewportWidget().IsValid())
			{
				return true;
			}
			if (FPlatformTime::Seconds() - StartTime > 20.0)
			{
				Test->AddError(TEXT("Timed out waiting for the new-window PIE session"));
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase* Test;
		const double StartTime = FPlatformTime::Seconds();
	};

	class FAddButton : public IAutomationLatentCommand
	{
	public:
		FAddButton(FAutomationTestBase* InTest, TSharedRef<FState> InState)
			: Test(InTest)
			, State(MoveTemp(InState))
		{
		}

		virtual bool Update() override
		{
			UGameViewportClient* Client = GetPIEViewportClient();
			if (Client == nullptr)
			{
				Test->AddError(TEXT("PIE has no game viewport client"));
				return true;
			}
			const TWeakPtr<FState> WeakState = State;
			State->Content =
				SNew(SBox)
				.HAlign(HAlign_Center)
				.VAlign(VAlign_Center)
				[
					SNew(SBox)
					.WidthOverride(160.0f)
					.HeightOverride(60.0f)
					[
						SAssignNew(State->Button, SButton)
						.OnClicked_Lambda([WeakState]()
						{
							if (const TSharedPtr<FState> Pinned = WeakState.Pin())
							{
								++Pinned->Clicks;
							}
							return FReply::Handled();
						})
					]
				];
			Client->AddViewportWidgetContent(State->Content.ToSharedRef(), 1000);
			return true;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FState> State;
	};

	/** The reported case needs the real pointer away from the button. */
	class FMoveCursorAway : public IAutomationLatentCommand
	{
	public:
		explicit FMoveCursorAway(TSharedRef<FState> InState)
			: State(MoveTemp(InState))
		{
		}

		virtual bool Update() override
		{
			if (State->Button.IsValid())
			{
				FSlateApplication& Slate = FSlateApplication::Get();
				if (!State->OriginalCursor.IsSet())
				{
					State->OriginalCursor = Slate.GetCursorPos();
				}
				const FVector2D Beside = GetPointBesideButton(*State->Button);
				Slate.SetCursorPos(Beside);
				// Also drops the hover an earlier click left behind, when the OS cursor did not have to move.
				Slate.ProcessMouseMoveEvent(FPointerEvent(
					Slate.GetUserIndexForMouse(), FSlateApplicationBase::CursorPointerIndex, Beside, Beside,
					TSet<FKey>(), EKeys::Invalid, 0.0f, Slate.GetModifierKeys()));
			}
			return true;
		}

	private:
		TSharedRef<FState> State;
	};

	class FWaitFrames : public IAutomationLatentCommand
	{
	public:
		explicit FWaitFrames(const int32 InFrames)
			: FramesLeft(InFrames)
		{
		}

		virtual bool Update() override
		{
			return --FramesLeft <= 0;
		}

	private:
		int32 FramesLeft;
	};

	/** Clicks the button through the direct route, optionally moving the pointer elsewhere during the hold. */
	class FClickButton : public IAutomationLatentCommand
	{
	public:
		FClickButton(FAutomationTestBase* InTest, TSharedRef<FState> InState, const bool bInMoveAwayDuringHold)
			: Test(InTest)
			, State(MoveTemp(InState))
			, bMoveAwayDuringHold(bInMoveAwayDuringHold)
		{
		}

		virtual bool Update() override
		{
			if (!State->Button.IsValid() || State->Button->GetCachedGeometry().GetLocalSize().X <= 1.0)
			{
				Test->AddError(TEXT("The button has no laid-out geometry"));
				return true;
			}
			// A locked or cursorless session cannot move the OS cursor off the button.
			if (State->Button->GetCachedGeometry().IsUnderLocation(FSlateApplication::Get().GetCursorPos()))
			{
				Test->AddInfo(TEXT("Skipped: the OS cursor could not be moved off the button"));
				State->bSkipped = true;
				return true;
			}
			Test->TestFalse(TEXT("the button is not hovered before the click"), State->Button->IsHovered());

			const FVector2D Center = GetButtonCenter(*State->Button);
			const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("action"), TEXT("click"));
			Params->SetStringField(TEXT("target"), TEXT("pie_window"));
			Params->SetNumberField(TEXT("x"), Center.X);
			Params->SetNumberField(TEXT("y"), Center.Y);
			Params->SetNumberField(TEXT("hold_ms"), 30.0);

			State->bAnswered = false;
			State->bPressHandled = false;
			State->bReleaseHandled = false;
			State->Frames = 0;
			const FCortexCommandResult Result = State->Handler->Execute(
				TEXT("inject_mouse"), Params,
				[InState = State](FCortexCommandResult Reply)
				{
					InState->bAnswered = true;
					if (Reply.Data.IsValid())
					{
						Reply.Data->TryGetBoolField(TEXT("press_handled"), InState->bPressHandled);
						Reply.Data->TryGetBoolField(TEXT("release_handled"), InState->bReleaseHandled);
					}
				});
			Test->TestTrue(TEXT("a click answers after its release tick"), Result.bIsDeferred);
			Test->TestTrue(TEXT("the press captured the button"), State->Button->HasMouseCapture());

			if (bMoveAwayDuringHold)
			{
				FSlateApplication& Slate = FSlateApplication::Get();
				const FVector2D Beside = GetPointBesideButton(*State->Button);
				Slate.ProcessMouseMoveEvent(FPointerEvent(
					Slate.GetUserIndexForMouse(), FSlateApplicationBase::CursorPointerIndex, Beside, Center,
					TSet<FKey>({ EKeys::LeftMouseButton }), EKeys::Invalid, 0.0f, Slate.GetModifierKeys()));
				Test->TestFalse(TEXT("the pointer move during the hold took the hover"), State->Button->IsHovered());
			}
			return true;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FState> State;
		bool bMoveAwayDuringHold;
	};

	class FAssertClicked : public IAutomationLatentCommand
	{
	public:
		FAssertClicked(FAutomationTestBase* InTest, TSharedRef<FState> InState, const int32 InExpectedClicks)
			: Test(InTest)
			, State(MoveTemp(InState))
			, ExpectedClicks(InExpectedClicks)
		{
		}

		virtual bool Update() override
		{
			if (State->bSkipped)
			{
				return true;
			}
			if (!State->bAnswered && ++State->Frames <= 180)
			{
				return false;
			}
			Test->TestTrue(TEXT("the click reply arrived"), State->bAnswered);
			Test->TestTrue(TEXT("the press was handled"), State->bPressHandled);
			Test->TestTrue(TEXT("the release was handled"), State->bReleaseHandled);
			Test->TestEqual(TEXT("the button was clicked"), State->Clicks, ExpectedClicks);
			return true;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FState> State;
		int32 ExpectedClicks;
	};

	class FCleanUp : public IAutomationLatentCommand
	{
	public:
		explicit FCleanUp(TSharedRef<FState> InState)
			: State(MoveTemp(InState))
		{
		}

		virtual bool Update() override
		{
			UGameViewportClient* Client = GetPIEViewportClient();
			if (Client != nullptr && State->Content.IsValid())
			{
				Client->RemoveViewportWidgetContent(State->Content.ToSharedRef());
			}
			State->Button.Reset();
			State->Content.Reset();
			if (State->OriginalCursor.IsSet())
			{
				FSlateApplication::Get().SetCursorPos(State->OriginalCursor.GetValue());
			}
			if (GEditor != nullptr && GEditor->PlayWorld != nullptr)
			{
				GEditor->RequestEndPlayMap();
			}
			return true;
		}

	private:
		TSharedRef<FState> State;
	};

	class FWaitForPIEStopped : public IAutomationLatentCommand
	{
	public:
		explicit FWaitForPIEStopped(FAutomationTestBase* InTest)
			: Test(InTest)
		{
		}

		virtual bool Update() override
		{
			if (GEditor == nullptr || GEditor->PlayWorld == nullptr)
			{
				return true;
			}
			if (StartTime == 0.0)
			{
				StartTime = FPlatformTime::Seconds();
			}
			if (FPlatformTime::Seconds() - StartTime > 20.0)
			{
				Test->AddError(TEXT("Timed out waiting for PIE to stop"));
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase* Test;
		double StartTime = 0.0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue514DirectClickHoverTest,
	"Cortex.Editor.PIEInput.DirectClickPressesButton",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue514DirectClickHoverTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue514Test;
	const TSharedRef<FState> State = MakeShared<FState>();
	State->Handler = MakeShared<FCortexEditorCommandHandler>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIE(this, State));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitForPIE(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FAddButton(this, State));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitFrames(4));
	ADD_LATENT_AUTOMATION_COMMAND(FMoveCursorAway(State));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitFrames(4));
	ADD_LATENT_AUTOMATION_COMMAND(FClickButton(this, State, /*bMoveAwayDuringHold=*/false));
	ADD_LATENT_AUTOMATION_COMMAND(FAssertClicked(this, State, 1));
	// Slate drops the hover the click left behind once it looks at the real pointer again.
	ADD_LATENT_AUTOMATION_COMMAND(FMoveCursorAway(State));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitFrames(4));
	ADD_LATENT_AUTOMATION_COMMAND(FClickButton(this, State, /*bMoveAwayDuringHold=*/true));
	ADD_LATENT_AUTOMATION_COMMAND(FAssertClicked(this, State, 2));
	ADD_LATENT_AUTOMATION_COMMAND(FCleanUp(State));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitForPIEStopped(this));
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
