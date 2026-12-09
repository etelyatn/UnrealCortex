#include "Misc/AutomationTest.h"
#include "CortexEditorCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Input/Events.h"
#include "InputCoreTypes.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

namespace
{
class FCortexWaitForPIEPlayingCommand : public IAutomationLatentCommand
{
public:
	explicit FCortexWaitForPIEPlayingCommand(FAutomationTestBase* InTest)
		: Test(InTest)
		, StartTime(FPlatformTime::Seconds())
	{
	}

	virtual bool Update() override
	{
		if (!GEditor)
		{
			Test->AddError(TEXT("GEditor is null while waiting for PIE to start"));
			return true;
		}

		if (GEditor->PlayWorld != nullptr &&
			GEditor->PlayWorld->HasBegunPlay() &&
			GEditor->PlayWorld->GetFirstPlayerController() != nullptr)
		{
			return true;
		}

		if ((FPlatformTime::Seconds() - StartTime) > 15.0)
		{
			Test->AddError(TEXT("Timed out waiting for PIE to begin play"));
			return true;
		}

		return false;
	}

private:
	FAutomationTestBase* Test;
	double StartTime;
};

class FCortexWaitForPIEStoppedCommand : public IAutomationLatentCommand
{
public:
	explicit FCortexWaitForPIEStoppedCommand(FAutomationTestBase* InTest)
		: Test(InTest)
		, StartTime(FPlatformTime::Seconds())
	{
	}

	virtual bool Update() override
	{
		if (!GEditor)
		{
			Test->AddError(TEXT("GEditor is null while waiting for PIE to stop"));
			return true;
		}

		if (GEditor->PlayWorld == nullptr)
		{
			return true;
		}

		if ((FPlatformTime::Seconds() - StartTime) > 15.0)
		{
			Test->AddError(TEXT("Timed out waiting for PIE to stop"));
			return true;
		}

		return false;
	}

private:
	FAutomationTestBase* Test;
	double StartTime;
};

class FCortexRunEditorCommandAndExpectSuccess : public IAutomationLatentCommand
{
public:
	FCortexRunEditorCommandAndExpectSuccess(
		FAutomationTestBase* InTest,
		FString InLabel,
		TFunction<FCortexCommandResult()> InCommand)
		: Test(InTest)
		, Label(MoveTemp(InLabel))
		, Command(MoveTemp(InCommand))
	{
	}

	virtual bool Update() override
	{
		const FCortexCommandResult Result = Command();
		Test->TestTrue(*FString::Printf(TEXT("%s should succeed"), *Label), Result.bSuccess);

		if (!Result.bSuccess)
		{
			Test->AddError(FString::Printf(
				TEXT("%s failed with %s: %s"),
				*Label,
				*Result.ErrorCode,
				*Result.ErrorMessage));
		}

		return true;
	}

private:
	FAutomationTestBase* Test;
	FString Label;
	TFunction<FCortexCommandResult()> Command;
};

class FCortexRunDeferredCommandAndExpectSuccess : public IAutomationLatentCommand
{
public:
	FCortexRunDeferredCommandAndExpectSuccess(
		FAutomationTestBase* InTest,
		FString InLabel,
		TFunction<FCortexCommandResult(FDeferredResponseCallback)> InCommand)
		: Test(InTest)
		, Label(MoveTemp(InLabel))
		, Command(MoveTemp(InCommand))
	{
	}

	virtual bool Update() override
	{
		if (bIssued)
		{
			if (bAnswered)
			{
				return true;
			}
			if (++FramesWaited > 180)
			{
				Test->AddError(FString::Printf(TEXT("%s never answered its deferred reply"), *Label));
				return true;
			}
			return false;
		}

		bIssued = true;
		const FCortexCommandResult Issued = Command(
			[this](FCortexCommandResult CallbackResult)
			{
				bAnswered = true;
				Test->TestTrue(*FString::Printf(TEXT("%s should succeed"), *Label), CallbackResult.bSuccess);
				if (!CallbackResult.bSuccess)
				{
					Test->AddError(FString::Printf(TEXT("%s failed with %s: %s"),
						*Label, *CallbackResult.ErrorCode, *CallbackResult.ErrorMessage));
					return;
				}
				Test->TestTrue(*FString::Printf(TEXT("%s reports press_handled and release_handled"), *Label),
					CallbackResult.Data.IsValid()
					&& CallbackResult.Data->HasTypedField<EJson::Boolean>(TEXT("press_handled"))
					&& CallbackResult.Data->HasTypedField<EJson::Boolean>(TEXT("release_handled")));
			});
		Test->TestTrue(*FString::Printf(TEXT("%s answers after its release tick"), *Label), Issued.bIsDeferred);
		return false;
	}

private:
	FAutomationTestBase* Test;
	FString Label;
	TFunction<FCortexCommandResult(FDeferredResponseCallback)> Command;
	bool bIssued = false;
	bool bAnswered = false;
	int32 FramesWaited = 0;
};

/**
 * Shared state of the hover persistence test: the PIE viewport widget under the cursor, the
 * screen-space target at its center, the cursor before the injection and the command result.
 */
struct FInjectMouseHoverState
{
	TSharedPtr<SWidget> ViewportWidget;
	FVector2D Target = FVector2D::ZeroVector;
	FVector2D AwayPoint = FVector2D::ZeroVector;
	FVector2D OriginalCursor = FVector2D::ZeroVector;
	FCortexCommandResult Result;
	bool bSkipped = false;
};

/** Resolves the PIE viewport widget, records the cursor and moves it off that widget. */
class FCortexInjectMouseHoverSetup : public IAutomationLatentCommand
{
public:
	FCortexInjectMouseHoverSetup(FAutomationTestBase* InTest, TSharedRef<FInjectMouseHoverState> InState)
		: Test(InTest)
		, State(MoveTemp(InState))
	{
	}

	virtual bool Update() override
	{
		UWorld* World = GEditor ? GEditor->PlayWorld.Get() : nullptr;
		UGameViewportClient* ViewportClient = World ? World->GetGameViewport() : nullptr;
		if (!ViewportClient || !ViewportClient->GetGameViewportWidget().IsValid())
		{
			Test->AddError(TEXT("PIE has no game viewport widget for the hover test"));
			State->bSkipped = true;
			return true;
		}

		const TSharedPtr<GenericApplication> PlatformApplication = FSlateApplication::IsInitialized()
			? FSlateApplication::Get().GetPlatformApplication()
			: nullptr;
		if (!PlatformApplication.IsValid() || !PlatformApplication->Cursor.IsValid())
		{
			Test->AddInfo(TEXT("No platform cursor - skipping the inject_mouse hover test"));
			State->bSkipped = true;
			return true;
		}

		FSlateApplication& Slate = FSlateApplication::Get();
		if (!State->ViewportWidget.IsValid())
		{
			State->ViewportWidget = ViewportClient->GetGameViewportWidget();
			State->OriginalCursor = Slate.GetCursorPos();
		}

		// The test needs the viewport widget to start unhovered so a re-sample can be observed.
		const FGeometry Geometry = State->ViewportWidget->GetCachedGeometry();
		if (Geometry.GetLocalSize().X <= 0.0 || Geometry.GetLocalSize().Y <= 0.0)
		{
			if (++Attempts > 120)
			{
				Test->AddError(TEXT("The PIE viewport widget has no laid-out geometry"));
				State->bSkipped = true;
				return true;
			}
			return false;
		}
		const TSharedPtr<SWindow> Window = Slate.FindWidgetWindow(State->ViewportWidget.ToSharedRef());
		if (!Window.IsValid())
		{
			Test->AddError(TEXT("The PIE viewport widget is not in a Slate window"));
			State->bSkipped = true;
			return true;
		}
		const FVector2D AwayPoint = Window->GetPositionInScreen() + FVector2D(5.0, 5.0);
		const FVector2D AwayLocal = Geometry.AbsoluteToLocal(AwayPoint);
		const FVector2D ViewportSize = Geometry.GetLocalSize();
		if (AwayLocal.X >= 0.0 && AwayLocal.Y >= 0.0
			&& AwayLocal.X <= ViewportSize.X && AwayLocal.Y <= ViewportSize.Y)
		{
			Test->AddInfo(TEXT("The editor window corner is inside the PIE viewport - skipping the hover test"));
			State->bSkipped = true;
			return true;
		}
		State->AwayPoint = AwayPoint;
		Slate.SetCursorPos(AwayPoint);
		return true;
	}

private:
	FAutomationTestBase* Test;
	TSharedRef<FInjectMouseHoverState> State;
	int32 Attempts = 0;
};

/** Waits a fixed number of frames so Slate has laid out and painted the viewport. */
class FCortexWaitForFrames : public IAutomationLatentCommand
{
public:
	explicit FCortexWaitForFrames(const int32 InFrames)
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

/** Injects the move at the viewport center, then verifies placement, hover and the platform re-sample. */
class FCortexInjectMouseHoverVerify : public IAutomationLatentCommand
{
public:
	FCortexInjectMouseHoverVerify(
		FAutomationTestBase* InTest,
		TSharedRef<FInjectMouseHoverState> InState,
		TSharedRef<FCortexEditorCommandHandler> InHandler)
		: Test(InTest)
		, State(MoveTemp(InState))
		, Handler(MoveTemp(InHandler))
	{
	}

	virtual bool Update() override
	{
		if (State->bSkipped)
		{
			return true;
		}

		FSlateApplication& Slate = FSlateApplication::Get();
		const FGeometry Geometry = State->ViewportWidget->GetCachedGeometry();
		const FVector2D Size = Geometry.GetLocalSize();
		if (Size.X <= 0.0 || Size.Y <= 0.0)
		{
			Test->AddError(TEXT("The PIE viewport widget has no laid-out geometry"));
			return true;
		}

		State->Target = Geometry.GetAbsolutePosition() + Size * 0.5;
		if (FVector2D::Distance(Slate.GetCursorPos(), State->Target) <= 20.0)
		{
			Test->AddInfo(TEXT("The real cursor already sits on the viewport center - skipping the hover test"));
			return true;
		}

		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("action"), TEXT("move"));
		Params->SetNumberField(TEXT("x"), State->Target.X);
		Params->SetNumberField(TEXT("y"), State->Target.Y);
		State->Result = Handler->Execute(TEXT("inject_mouse"), Params);

		if (!Test->TestTrue(TEXT("inject_mouse move succeeds"), State->Result.bSuccess))
		{
			Test->AddError(FString::Printf(TEXT("inject_mouse move failed with %s: %s"),
				*State->Result.ErrorCode, *State->Result.ErrorMessage));
			return true;
		}
		if (Test->TestTrue(TEXT("inject_mouse move has data"), State->Result.Data.IsValid()))
		{
			Test->TestTrue(TEXT("inject_mouse move reports the real cursor moved"),
				State->Result.Data->GetBoolField(TEXT("cursor_moved")));
		}

		const FVector2D Cursor = Slate.GetCursorPos();
		Test->TestTrue(TEXT("The OS cursor is at the injected point"),
			FVector2D::Distance(Cursor, State->Target) <= 2.0);
		Test->TestTrue(TEXT("The viewport widget is hovered right after the injected move"),
			State->ViewportWidget->IsHovered());

		// The engine re-samples the real platform cursor on its next mouse message; do the same.
		const FPointerEvent ReSample(
			Slate.GetUserIndexForMouse(),
			FSlateApplicationBase::CursorPointerIndex,
			Cursor,
			Cursor,
			TSet<FKey>(),
			EKeys::Invalid,
			0.0f,
			Slate.GetModifierKeys());
		Slate.ProcessMouseMoveEvent(ReSample);
		Test->TestTrue(TEXT("The viewport widget stays hovered after the real-cursor re-sample"),
			State->ViewportWidget->IsHovered());

		// Outside the PIE viewport the move keeps the Slate-only fallback and must not claim a cursor move.
		const TSharedPtr<FJsonObject> FallbackParams = MakeShared<FJsonObject>();
		FallbackParams->SetStringField(TEXT("action"), TEXT("move"));
		FallbackParams->SetNumberField(TEXT("x"), State->AwayPoint.X);
		FallbackParams->SetNumberField(TEXT("y"), State->AwayPoint.Y);
		const FCortexCommandResult Fallback = Handler->Execute(TEXT("inject_mouse"), FallbackParams);
		if (Test->TestTrue(TEXT("the outside-viewport move succeeds"), Fallback.bSuccess)
			&& Test->TestTrue(TEXT("the outside-viewport move has data"), Fallback.Data.IsValid()))
		{
			Test->TestFalse(TEXT("the outside-viewport move reports no real cursor move"),
				Fallback.Data->GetBoolField(TEXT("cursor_moved")));
			Test->TestTrue(TEXT("the outside-viewport move reports handled"),
				Fallback.Data->HasTypedField<EJson::Boolean>(TEXT("handled")));
			Test->TestEqual(TEXT("the outside-viewport move echoes the requested x"),
				Fallback.Data->GetNumberField(TEXT("x")), State->AwayPoint.X);
			Test->TestEqual(TEXT("the outside-viewport move echoes the requested y"),
				Fallback.Data->GetNumberField(TEXT("y")), State->AwayPoint.Y);
		}
		Test->TestTrue(TEXT("the outside-viewport move leaves the OS cursor at the injected point"),
			FVector2D::Distance(Slate.GetCursorPos(), State->Target) <= 2.0);

		if (FVector2D::Distance(Slate.GetCursorPos(), State->Target) <= 2.0)
		{
			Slate.SetCursorPos(State->OriginalCursor);
		}
		State->ViewportWidget.Reset();
		return true;
	}

private:
	FAutomationTestBase* Test;
	TSharedRef<FInjectMouseHoverState> State;
	TSharedRef<FCortexEditorCommandHandler> Handler;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPIEInjectKeyPressAndReleaseTest,
	"Cortex.Editor.Input.PIE.InjectKey.PressAndRelease",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPIEInjectKeyPressAndReleaseTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	const TSharedPtr<FJsonObject> PressParams = MakeShared<FJsonObject>();
	PressParams->SetStringField(TEXT("key"), TEXT("W"));
	PressParams->SetStringField(TEXT("action"), TEXT("press"));

	const TSharedPtr<FJsonObject> ReleaseParams = MakeShared<FJsonObject>();
	ReleaseParams->SetStringField(TEXT("key"), TEXT("W"));
	ReleaseParams->SetStringField(TEXT("action"), TEXT("release"));

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlayingCommand(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexRunEditorCommandAndExpectSuccess(this, TEXT("inject_key press"), [Handler, PressParams]()
	{
		return Handler->Execute(TEXT("inject_key"), PressParams);
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexRunEditorCommandAndExpectSuccess(this, TEXT("inject_key release"), [Handler, ReleaseParams]()
	{
		return Handler->Execute(TEXT("inject_key"), ReleaseParams);
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStoppedCommand(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPIEInjectKeyTapTest,
	"Cortex.Editor.Input.PIE.InjectKey.Tap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPIEInjectKeyTapTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	const TSharedPtr<FJsonObject> ParamsObj = MakeShared<FJsonObject>();
	ParamsObj->SetStringField(TEXT("key"), TEXT("SpaceBar"));
	ParamsObj->SetStringField(TEXT("action"), TEXT("tap"));
	ParamsObj->SetNumberField(TEXT("duration_ms"), 200.0);

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlayingCommand(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexRunEditorCommandAndExpectSuccess(this, TEXT("inject_key tap"), [Handler, ParamsObj]()
	{
		return Handler->Execute(TEXT("inject_key"), ParamsObj);
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStoppedCommand(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPIEInjectMouseClickTest,
	"Cortex.Editor.Input.PIE.InjectMouse.Click",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPIEInjectMouseClickTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	const TSharedPtr<FJsonObject> ParamsObj = MakeShared<FJsonObject>();
	ParamsObj->SetStringField(TEXT("action"), TEXT("click"));
	ParamsObj->SetStringField(TEXT("button"), TEXT("left"));
	ParamsObj->SetNumberField(TEXT("x"), 960.0);
	ParamsObj->SetNumberField(TEXT("y"), 540.0);

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlayingCommand(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexRunDeferredCommandAndExpectSuccess(this, TEXT("inject_mouse click"), [Handler, ParamsObj](FDeferredResponseCallback Callback)
	{
		return Handler->Execute(TEXT("inject_mouse"), ParamsObj, MoveTemp(Callback));
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStoppedCommand(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPIEInjectMouseMoveTest,
	"Cortex.Editor.Input.PIE.InjectMouse.Move",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPIEInjectMouseMoveTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	const TSharedPtr<FJsonObject> ParamsObj = MakeShared<FJsonObject>();
	ParamsObj->SetStringField(TEXT("action"), TEXT("move"));
	ParamsObj->SetNumberField(TEXT("x"), 1000.0);
	ParamsObj->SetNumberField(TEXT("y"), 600.0);

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlayingCommand(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexRunEditorCommandAndExpectSuccess(this, TEXT("inject_mouse move"), [Handler, ParamsObj]()
	{
		return Handler->Execute(TEXT("inject_mouse"), ParamsObj);
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStoppedCommand(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPIEInjectMouseScrollTest,
	"Cortex.Editor.Input.PIE.InjectMouse.Scroll",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPIEInjectMouseScrollTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	const TSharedPtr<FJsonObject> ParamsObj = MakeShared<FJsonObject>();
	ParamsObj->SetStringField(TEXT("action"), TEXT("scroll"));
	ParamsObj->SetNumberField(TEXT("delta"), 1.0);
	ParamsObj->SetNumberField(TEXT("x"), 960.0);
	ParamsObj->SetNumberField(TEXT("y"), 540.0);

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlayingCommand(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexRunEditorCommandAndExpectSuccess(this, TEXT("inject_mouse scroll"), [Handler, ParamsObj]()
	{
		return Handler->Execute(TEXT("inject_mouse"), ParamsObj);
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStoppedCommand(this));
	return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPIEInjectMouseMoveHoverPersistsTest,
	"Cortex.Editor.Input.PIE.InjectMouse.MoveHoverPersists",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/** #305 item 1: a move places the real cursor, so the platform re-sample no longer discards hover. */
bool FCortexEditorPIEInjectMouseMoveHoverPersistsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	const TSharedRef<FInjectMouseHoverState> State = MakeShared<FInjectMouseHoverState>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlayingCommand(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexInjectMouseHoverSetup(this, State));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForFrames(3));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexInjectMouseHoverVerify(this, State, Handler));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStoppedCommand(this));
	return true;
}
