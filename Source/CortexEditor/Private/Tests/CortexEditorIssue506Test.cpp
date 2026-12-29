// inject_mouse press and release: a button stays held across commands, moves carry it, so widgets can be dragged.
#include "Misc/AutomationTest.h"
#include "CortexEditorCommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "Input/DragAndDrop.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SViewport.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexEditorIssue506Test
{
	class FProbeDrag : public FDragDropOperation
	{
	public:
		DRAG_DROP_OPERATOR_TYPE(FProbeDrag, FDragDropOperation)
		using FDragDropOperation::Construct;
	};

	/** Fills the PIE viewport and records what the pointer does to it. */
	class SProbe : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SProbe) {}
		SLATE_END_ARGS()

		void Construct(const FArguments&)
		{
			// Like an animating widget, keeps Slate awake: it then sends the captor moves from the real cursor.
			RegisterActiveTimer(0.0f, FWidgetActiveTimerDelegate::CreateLambda(
				[](double, float) { return EActiveTimerReturnType::Continue; }));
		}

		virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(100.0, 100.0); }

		virtual int32 OnPaint(const FPaintArgs&, const FGeometry&, const FSlateRect&, FSlateWindowElementList&,
			int32 LayerId, const FWidgetStyle&, bool) const override
		{
			return LayerId;
		}

		virtual FReply OnMouseButtonDown(const FGeometry&, const FPointerEvent& Event) override
		{
			++Downs;
			return bDragDrop
				? FReply::Handled().DetectDrag(SharedThis(this), Event.GetEffectingButton())
				: FReply::Handled().CaptureMouse(SharedThis(this)).UseHighPrecisionMouseMovement(SharedThis(this));
		}

		virtual FReply OnMouseMove(const FGeometry&, const FPointerEvent& Event) override
		{
			LastMove = Event.GetScreenSpacePosition();
			bLastMoveHeld = Event.IsMouseButtonDown(EKeys::LeftMouseButton);
			return FReply::Handled();
		}

		virtual FReply OnMouseButtonUp(const FGeometry&, const FPointerEvent& Event) override
		{
			++Ups;
			bCapturedOnUp = HasMouseCapture();
			LastUp = Event.GetScreenSpacePosition();
			return FReply::Handled().ReleaseMouseCapture();
		}

		virtual void OnMouseCaptureLost(const FCaptureLostEvent&) override { ++CaptureLosses; }

		virtual FReply OnDragDetected(const FGeometry&, const FPointerEvent&) override
		{
			++DragsDetected;
			const TSharedRef<FProbeDrag> Operation = MakeShared<FProbeDrag>();
			Operation->Construct();
			return FReply::Handled().BeginDragDrop(Operation);
		}

		virtual FReply OnDrop(const FGeometry&, const FDragDropEvent& Event) override
		{
			++Drops;
			LastDrop = Event.GetScreenSpacePosition();
			return FReply::Handled();
		}

		void Reset()
		{
			Downs = Ups = CaptureLosses = DragsDetected = Drops = 0;
			bDragDrop = bLastMoveHeld = bCapturedOnUp = false;
		}

		bool bDragDrop = false;
		bool bLastMoveHeld = false;
		bool bCapturedOnUp = false;
		int32 Downs = 0;
		int32 Ups = 0;
		int32 CaptureLosses = 0;
		int32 DragsDetected = 0;
		int32 Drops = 0;
		FVector2D LastMove = FVector2D::ZeroVector;
		FVector2D LastUp = FVector2D::ZeroVector;
		FVector2D LastDrop = FVector2D::ZeroVector;
	};

	struct FState
	{
		FCortexEditorCommandHandler Handler;
		TSharedPtr<SProbe> Probe;
		TArray<FString> SequenceAnswers;

		/** The screen point at this fraction of the probe. */
		FVector2D Point(const double Fraction) const
		{
			const FGeometry& Geometry = Probe->GetCachedGeometry();
			return Geometry.LocalToAbsolute(Geometry.GetLocalSize() * FVector2D(Fraction, 0.5));
		}
	};

	bool IsNear(const FVector2D& Actual, const FVector2D& Expected)
	{
		return FVector2D::Distance(Actual, Expected) <= 2.0;
	}

	bool IsLeftButtonDownInGame()
	{
		const UWorld* const World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
		const UGameViewportClient* const Client = World != nullptr ? World->GetGameViewport() : nullptr;
		return Client != nullptr && Client->Viewport != nullptr && Client->Viewport->KeyState(EKeys::LeftMouseButton);
	}

	TSharedPtr<FJsonObject> MakeMouse(const TCHAR* const Action, const TCHAR* const Target)
	{
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("action"), Action);
		Params->SetStringField(TEXT("target"), Target);
		return Params;
	}

	TSharedPtr<FJsonObject> MakeMouse(const TCHAR* const Action, const TCHAR* const Target, const FVector2D& Position)
	{
		const TSharedPtr<FJsonObject> Params = MakeMouse(Action, Target);
		Params->SetNumberField(TEXT("x"), Position.X);
		Params->SetNumberField(TEXT("y"), Position.Y);
		return Params;
	}

	FCortexCommandResult Mouse(FAutomationTestBase& Test, FState& State, const TSharedPtr<FJsonObject>& Params)
	{
		const FCortexCommandResult Result = State.Handler.Execute(TEXT("inject_mouse"), Params);
		Test.TestTrue(FString::Printf(TEXT("inject_mouse %s succeeds: %s"), *Params->GetStringField(TEXT("action")), *Result.ErrorMessage), Result.bSuccess);
		return Result;
	}

	/** Waits for a condition and fails the test when it does not come true. */
	class FWaitFor : public IAutomationLatentCommand
	{
	public:
		FWaitFor(FAutomationTestBase* const InTest, const FString& InWhat, TFunction<bool()> InCondition)
			: Test(InTest)
			, What(InWhat)
			, Condition(MoveTemp(InCondition))
		{
		}

		virtual bool Update() override
		{
			if (StartTime == 0.0)
			{
				StartTime = FPlatformTime::Seconds();
			}
			if (Condition())
			{
				return true;
			}
			if (FPlatformTime::Seconds() - StartTime > 15.0)
			{
				Test->AddError(FString::Printf(TEXT("Timed out waiting until %s"), *What));
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase* Test;
		FString What;
		TFunction<bool()> Condition;
		double StartTime = 0.0;
	};

	void StartPIEWithProbe(FAutomationTestBase& Test, const TSharedRef<FState>& State)
	{
		ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
		ADD_LATENT_AUTOMATION_COMMAND(FWaitFor(&Test, TEXT("PIE plays"), []()
		{
			const UWorld* const World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
			return World != nullptr && World->HasBegunPlay() && World->GetGameViewport() != nullptr
				&& World->GetGameViewport()->GetGameViewportWidget().IsValid() && World->GetFirstPlayerController() != nullptr;
		}));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
		{
			SAssignNew(State->Probe, SProbe);
			GEditor->PlayWorld->GetGameViewport()->AddViewportWidgetContent(State->Probe.ToSharedRef(), 100);
			return true;
		}));
		ADD_LATENT_AUTOMATION_COMMAND(FWaitFor(&Test, TEXT("the probe has a size"), [State]()
		{
			return State->Probe->GetCachedGeometry().GetLocalSize().X > 1.0;
		}));
		// The hit-test grid learns the probe only when the viewport is painted again.
		ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	}

	void EndPIE(FAutomationTestBase& Test)
	{
		ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
		ADD_LATENT_AUTOMATION_COMMAND(FWaitFor(&Test, TEXT("PIE has stopped"), []() { return GEditor->PlayWorld == nullptr; }));
	}

	/** Press at one point, move to another and let frames pass, then release: once for capture, once for drag and drop. */
	void AddDrag(FAutomationTestBase& Test, const TSharedRef<FState>& State, const TCHAR* const Target)
	{
		FAutomationTestBase* const TestPtr = &Test;
		for (const bool bDragDrop : { false, true })
		{
			ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([TestPtr, State, Target, bDragDrop]()
			{
				State->Probe->Reset();
				State->Probe->bDragDrop = bDragDrop;
				const FCortexCommandResult Press = Mouse(*TestPtr, *State, MakeMouse(TEXT("press"), Target, State->Point(0.25)));
				TestPtr->TestTrue(TEXT("the press is handled"), Press.Data.IsValid() && Press.Data->GetBoolField(TEXT("press_handled")));
				TestPtr->TestEqual(TEXT("the widget gets one button down"), State->Probe->Downs, 1);
				if (!bDragDrop)
				{
					TestPtr->TestTrue(TEXT("the pressed widget captures the mouse"), State->Probe->HasMouseCapture());
					// The probe asks for raw mouse input, as a spin box does; a background editor must not take it.
					if (!FSlateApplication::Get().IsActive())
					{
						TestPtr->TestFalse(TEXT("the real mouse is left alone"),
							FSlateApplication::Get().GetPlatformApplication()->IsUsingHighPrecisionMouseMode());
					}
				}
				Mouse(*TestPtr, *State, MakeMouse(TEXT("move"), Target, State->Point(0.75)));
				return true;
			}));
			ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
			ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([TestPtr, State, Target, bDragDrop]()
			{
				TestPtr->TestEqual(TEXT("the button stays held until release"), State->Probe->Ups, 0);
				if (bDragDrop)
				{
					TestPtr->TestEqual(TEXT("the held move starts a drag"), State->Probe->DragsDetected, 1);
					TestPtr->TestTrue(TEXT("the drag is running"), FSlateApplication::Get().IsDragDropping());
				}
				else
				{
					TestPtr->TestTrue(TEXT("the move carries the held button"), State->Probe->bLastMoveHeld);
					TestPtr->TestTrue(TEXT("frames later the pointer is still where it was moved"), IsNear(State->Probe->LastMove, State->Point(0.75)));
				}

				// No x or y: the release happens where the held pointer is.
				const FCortexCommandResult Release = Mouse(*TestPtr, *State, MakeMouse(TEXT("release"), Target));
				TestPtr->TestTrue(TEXT("the release is handled"), Release.Data.IsValid() && Release.Data->GetBoolField(TEXT("release_handled")));
				if (bDragDrop)
				{
					TestPtr->TestEqual(TEXT("the release drops"), State->Probe->Drops, 1);
					TestPtr->TestTrue(TEXT("the drop is at the held pointer"), IsNear(State->Probe->LastDrop, State->Point(0.75)));
					TestPtr->TestFalse(TEXT("no drag is left"), FSlateApplication::Get().IsDragDropping());
				}
				else
				{
					TestPtr->TestEqual(TEXT("the widget gets one button up"), State->Probe->Ups, 1);
					TestPtr->TestTrue(TEXT("the button up is at the held pointer"), IsNear(State->Probe->LastUp, State->Point(0.75)));
					TestPtr->TestFalse(TEXT("the capture is gone"), State->Probe->HasMouseCapture());
				}
				return true;
			}));
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue506DragTest,
	"Cortex.Editor.Input.PIE.MousePressMoveRelease",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorIssue506DragTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue506Test;

	const TSharedRef<FState> State = MakeShared<FState>();
	StartPIEWithProbe(*this, State);
	const bool bWasActive = FSlateApplication::Get().IsActive();
	const auto SetActive = [](const bool bActive)
	{
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([bActive]()
		{
			FSlateApplication::Get().OnApplicationActivationChanged(bActive);
			return true;
		}));
	};
	// In front, Slate also sends the captor moves from the real cursor, which a direct-route drag does not place.
	SetActive(true);
	AddDrag(*this, State, TEXT("pie_window"));
	// An editor that is driven remotely is usually behind another application.
	SetActive(false);
	AddDrag(*this, State, TEXT("pie_window"));
	AddDrag(*this, State, TEXT("auto"));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, bWasActive]()
	{
		TestFalse(TEXT("the background input setting is as before"),
			FSlateApplication::Get().GetHandleDeviceInputWhenApplicationNotActive());
		FSlateApplication::Get().OnApplicationActivationChanged(bWasActive);

		const TSharedPtr<FJsonObject> WithHold = MakeMouse(TEXT("press"), TEXT("pie_window"), State->Point(0.5));
		WithHold->SetNumberField(TEXT("hold_ms"), 100.0);
		const FCortexCommandResult Refused = State->Handler.Execute(TEXT("inject_mouse"), WithHold);
		TestEqual(TEXT("press takes no hold_ms"), Refused.ErrorCode, FString(CortexErrorCodes::InvalidField));
		return true;
	}));
	EndPIE(*this);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue506ReleaseTest,
	"Cortex.Editor.Input.PIE.HeldMouseButtonIsReleased",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorIssue506ReleaseTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue506Test;

	const TSharedRef<FState> State = MakeShared<FState>();
	StartPIEWithProbe(*this, State);

	const auto MakeStep = [](const TCHAR* const Action, const double AtMs, const FVector2D& Position)
	{
		const TSharedPtr<FJsonObject> Step = MakeMouse(Action, TEXT("pie_window"), Position);
		Step->SetStringField(TEXT("kind"), TEXT("mouse"));
		Step->SetNumberField(TEXT("at_ms"), AtMs);
		return MakeShared<FJsonValueObject>(Step);
	};
	const auto RunSequence = [this, State](const TArray<TSharedPtr<FJsonValue>>& Steps)
	{
		const TSharedPtr<FJsonObject> Sequence = MakeShared<FJsonObject>();
		Sequence->SetArrayField(TEXT("steps"), Steps);
		State->SequenceAnswers.Reset();
		const TWeakPtr<FState> WeakState = State;
		const FCortexCommandResult Result = State->Handler.Execute(TEXT("inject_input_sequence"), Sequence,
			[WeakState](FCortexCommandResult Reply)
			{
				if (const TSharedPtr<FState> Pinned = WeakState.Pin())
				{
					Pinned->SequenceAnswers.Add(Reply.bSuccess ? FString(TEXT("success")) : Reply.ErrorCode);
				}
			});
		TestTrue(FString::Printf(TEXT("the sequence is accepted: %s"), *Result.ErrorMessage), Result.bIsDeferred);
	};

	// A sequence presses, moves and releases.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State, MakeStep, RunSequence]()
	{
		RunSequence({ MakeStep(TEXT("press"), 0.0, State->Point(0.25)), MakeStep(TEXT("move"), 100.0, State->Point(0.75)),
			MakeStep(TEXT("release"), 2500.0, State->Point(0.75)) });
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(1.0f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestEqual(TEXT("the sequence holds the button between its steps"), State->Probe->Ups, 0);
		TestTrue(TEXT("and moves with it"), State->Probe->bLastMoveHeld);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitFor(this, TEXT("the sequence answers"), [State]() { return State->SequenceAnswers.Num() > 0; }));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, MakeStep, RunSequence]()
	{
		TestEqual(TEXT("the sequence succeeds"), State->SequenceAnswers, TArray<FString>({ TEXT("success") }));
		TestEqual(TEXT("the release step releases"), State->Probe->Ups, 1);

		// A sequence that ends with the button held leaves it held, until its connection closes.
		State->Probe->Reset();
		RunSequence({ MakeStep(TEXT("press"), 0.0, State->Point(0.5)) });
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitFor(this, TEXT("the press-only sequence answers"), [State]() { return State->SequenceAnswers.Num() > 0; }));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.3f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestEqual(TEXT("the button is still held after the sequence"), State->Probe->Ups, 0);
		State->Handler.OnTcpClientDisconnected(0);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitFor(this, TEXT("the disconnect releases the sequence's button"), [State]() { return State->Probe->Ups == 1; }));

	// A refused step releases what earlier steps hold.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State, MakeStep, RunSequence]()
	{
		State->Probe->Reset();
		const TSharedPtr<FJsonObject> Unknown = MakeShared<FJsonObject>();
		Unknown->SetStringField(TEXT("kind"), TEXT("action"));
		Unknown->SetStringField(TEXT("action_name"), TEXT("/Game/NoSuch/IA_Missing"));
		Unknown->SetNumberField(TEXT("at_ms"), 200.0);
		RunSequence({ MakeStep(TEXT("press"), 0.0, State->Point(0.5)), MakeShared<FJsonValueObject>(Unknown) });
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitFor(this, TEXT("the refused sequence answers"), [State]() { return State->SequenceAnswers.Num() > 0; }));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestEqual(TEXT("the unknown action refuses the sequence"), State->SequenceAnswers,
			TArray<FString>({ CortexErrorCodes::InputActionNotFound }));
		TestEqual(TEXT("the refusal releases the held button"), State->Probe->Ups, 1);
		return true;
	}));

	// The same for a single press; the game sees the button too.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		State->Probe->SetVisibility(EVisibility::Collapsed);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		const UWorld* const World = GEditor->PlayWorld;
		const TSharedPtr<SViewport> Viewport = World->GetGameViewport()->GetGameViewportWidget();
		const FGeometry& Geometry = Viewport->GetCachedGeometry();
		Mouse(*this, *State, MakeMouse(TEXT("press"), TEXT("pie_window"), Geometry.LocalToAbsolute(Geometry.GetLocalSize() * 0.5)));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitFor(this, TEXT("the game sees the button"), []() { return IsLeftButtonDownInGame(); }));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		State->Handler.OnTcpClientDisconnected(0);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitFor(this, TEXT("the disconnect releases the game's button"), []() { return !IsLeftButtonDownInGame(); }));

	// The end of PIE lets go of the button without a button up, so nothing is clicked or dropped.
	for (const TCHAR* const Target : { TEXT("auto"), TEXT("pie_window") })
	{
		if (FCString::Strcmp(Target, TEXT("pie_window")) == 0)
		{
			StartPIEWithProbe(*this, State);
		}
		else
		{
			ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
			{
				State->Probe->SetVisibility(EVisibility::Visible);
				// The game may keep the mouse it captured with the earlier press, as with a real mouse.
				FSlateApplication::Get().ReleaseAllPointerCapture();
				return true;
			}));
			ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
		}
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Target]()
		{
			State->Probe->Reset();
			// In front, the probe's request for raw mouse input is honoured.
			FSlateApplication::Get().OnApplicationActivationChanged(true);
			Mouse(*this, *State, MakeMouse(TEXT("press"), Target, State->Point(0.5)));
			TestTrue(TEXT("the probe has the mouse"), State->Probe->HasMouseCapture());
			return true;
		}));
		EndPIE(*this);
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
		{
			TestEqual(TEXT("PIE's end delivers no button up"), State->Probe->Ups, 0);
			TestFalse(TEXT("Slate has no button down"), FSlateApplication::Get().GetPressedMouseButtons().Contains(EKeys::LeftMouseButton));
			TestFalse(TEXT("the probe has no capture"), State->Probe->HasMouseCapture());
			TestFalse(TEXT("the real mouse is given back"),
				FSlateApplication::Get().GetPlatformApplication()->IsUsingHighPrecisionMouseMode());
			return true;
		}));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue506TakeoverTest,
	"Cortex.Editor.Input.PIE.HeldMouseButtonTakeover",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorIssue506TakeoverTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue506Test;

	const TSharedRef<FState> State = MakeShared<FState>();
	StartPIEWithProbe(*this, State);

	const auto Click = [this, State](const double HoldMs)
	{
		State->SequenceAnswers.Reset();
		const TSharedPtr<FJsonObject> Params = MakeMouse(TEXT("click"), TEXT("pie_window"), State->Point(0.5));
		Params->SetNumberField(TEXT("hold_ms"), HoldMs);
		const TWeakPtr<FState> WeakState = State;
		const FCortexCommandResult Result = State->Handler.Execute(TEXT("inject_mouse"), Params,
			[WeakState](FCortexCommandResult Reply)
			{
				if (const TSharedPtr<FState> Pinned = WeakState.Pin())
				{
					Pinned->SequenceAnswers.Add(Reply.bSuccess ? FString(TEXT("success")) : Reply.ErrorCode);
				}
			});
		TestTrue(FString::Printf(TEXT("the click is accepted: %s"), *Result.ErrorMessage), Result.bIsDeferred);
	};
	const auto WaitForAnswer = [this, State]()
	{
		ADD_LATENT_AUTOMATION_COMMAND(FWaitFor(this, TEXT("the command answers"), [State]() { return State->SequenceAnswers.Num() > 0; }));
	};

	// A table row selects on a release only while it holds the capture, also behind another application.
	const bool bWasActive = FSlateApplication::Get().IsActive();
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State, Click]()
	{
		FSlateApplication::Get().OnApplicationActivationChanged(false);
		Click(100.0);
		return true;
	}));
	WaitForAnswer();
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, bWasActive]()
	{
		TestTrue(TEXT("a click behind another application releases with the capture"), State->Probe->bCapturedOnUp);
		FSlateApplication::Get().OnApplicationActivationChanged(bWasActive);
		return true;
	}));

	// A press while a click still holds the button completes the click first; its release must not end the press.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Click]()
	{
		State->Probe->Reset();
		Click(500.0);
		Mouse(*this, *State, MakeMouse(TEXT("press"), TEXT("pie_window"), State->Point(0.5)));
		return true;
	}));
	WaitForAnswer();
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.3f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestEqual(TEXT("the click completes once, before the press"), State->Probe->Ups, 1);
		TestEqual(TEXT("the click is answered"), FString::Join(State->SequenceAnswers, TEXT(",")), FString(TEXT("success")));
		TestTrue(TEXT("the press keeps the capture"), State->Probe->HasMouseCapture());

		// A refused press leaves the held one alone.
		const FCortexCommandResult Refused = State->Handler.Execute(TEXT("inject_mouse"),
			MakeMouse(TEXT("press"), TEXT("pie_window"), FVector2D(-50000.0, -50000.0)));
		TestEqual(TEXT("a press outside PIE is refused"), Refused.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
		TestTrue(TEXT("the held press survives the refusal"), State->Probe->HasMouseCapture());
		Mouse(*this, *State, MakeMouse(TEXT("release"), TEXT("pie_window")));
		TestEqual(TEXT("the release ends the press"), State->Probe->Ups, 2);
		return true;
	}));

	// A release while a click holds the button is that click's release, and answers it.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Click]()
	{
		State->Probe->Reset();
		Click(500.0);
		Mouse(*this, *State, MakeMouse(TEXT("release"), TEXT("pie_window")));
		TestEqual(TEXT("the release answers the click"), FString::Join(State->SequenceAnswers, TEXT(",")), FString(TEXT("success")));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.7f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestEqual(TEXT("the click's own release does not follow"), State->Probe->Ups, 1);
		return true;
	}));

	// A sequence that fails lets go of its own presses only.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		State->Probe->Reset();
		State->SequenceAnswers.Reset();
		TArray<TSharedPtr<FJsonValue>> Steps;
		for (const TCHAR* const Action : { TEXT("press"), TEXT("release") })
		{
			const TSharedPtr<FJsonObject> Step = MakeMouse(Action, TEXT("pie_window"), State->Point(0.5));
			Step->SetStringField(TEXT("kind"), TEXT("mouse"));
			Step->SetNumberField(TEXT("at_ms"), Steps.Num() * 100.0);
			Steps.Add(MakeShared<FJsonValueObject>(Step));
		}
		const TSharedPtr<FJsonObject> Unknown = MakeShared<FJsonObject>();
		Unknown->SetStringField(TEXT("kind"), TEXT("action"));
		Unknown->SetStringField(TEXT("action_name"), TEXT("/Game/NoSuch/IA_Missing"));
		Unknown->SetNumberField(TEXT("at_ms"), 800.0);
		Steps.Add(MakeShared<FJsonValueObject>(Unknown));
		const TSharedPtr<FJsonObject> Sequence = MakeShared<FJsonObject>();
		Sequence->SetArrayField(TEXT("steps"), Steps);
		const TWeakPtr<FState> WeakState = State;
		State->Handler.Execute(TEXT("inject_input_sequence"), Sequence, [WeakState](FCortexCommandResult Reply)
		{
			if (const TSharedPtr<FState> Pinned = WeakState.Pin())
			{
				Pinned->SequenceAnswers.Add(Reply.ErrorCode);
			}
		});
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FWaitFor(this, TEXT("the sequence releases"), [State]() { return State->Probe->Ups == 1; }));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		Mouse(*this, *State, MakeMouse(TEXT("press"), TEXT("pie_window"), State->Point(0.5)));
		return true;
	}));
	WaitForAnswer();
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestEqual(TEXT("the refusal leaves a later press alone"), State->Probe->Ups, 1);
		TestTrue(TEXT("the later press keeps the capture"), State->Probe->HasMouseCapture());
		Mouse(*this, *State, MakeMouse(TEXT("release"), TEXT("pie_window")));
		return true;
	}));

	// The end of PIE lets go of a button that a click still holds.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State, Click]()
	{
		State->Probe->Reset();
		Click(2000.0);
		return true;
	}));
	EndPIE(*this);
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestEqual(TEXT("PIE's end delivers no button up for a click"), State->Probe->Ups, 0);
		TestFalse(TEXT("Slate has no button down"), FSlateApplication::Get().GetPressedMouseButtons().Contains(EKeys::LeftMouseButton));
		TestFalse(TEXT("the probe has no capture"), State->Probe->HasMouseCapture());
		return true;
	}));
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
