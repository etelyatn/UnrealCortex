// Issue 475: inject_key must be able to keep focus on the currently focused widget in PIE
// (focus="keep") so keyboard navigation, Enter-click, and parent key bubbling work while
// leaving default focus="viewport" and PlayWorld shortcut refusal unchanged.

#include "Misc/AutomationTest.h"

#include "CortexEditorCommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Commands/UICommandInfo.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Kismet2/DebuggerCommands.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SViewport.h"
#include "Widgets/SWindow.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexEditorIssue475Test
{
	bool FindPlainPlayWorldShortcutKey(FKey& OutKey)
	{
		const FPlayWorldCommands& Commands = FPlayWorldCommands::Get();
		const TSharedPtr<FUICommandInfo> Candidates[] = {
			Commands.StopPlaySession,
			Commands.PossessEjectPlayer,
			Commands.SingleFrameAdvance,
			Commands.PausePlaySession,
			Commands.ResumePlaySession,
		};
		for (const TSharedPtr<FUICommandInfo>& Cmd : Candidates)
		{
			if (!Cmd.IsValid())
			{
				continue;
			}
			for (const EMultipleKeyBindingIndex Index : { EMultipleKeyBindingIndex::Primary, EMultipleKeyBindingIndex::Secondary })
			{
				const FInputChord Active = *Cmd->GetActiveChord(Index);
				if (Active.Key.IsValid() && !Active.bShift && !Active.bCtrl && !Active.bAlt && !Active.bCmd)
				{
					OutKey = Active.Key;
					return true;
				}
			}
		}
		return false;
	}

	class FCortexWaitForPIEPlaying : public IAutomationLatentCommand
	{
	public:
		explicit FCortexWaitForPIEPlaying(FAutomationTestBase* InTest)
			: Test(InTest)
			, StartTime(FPlatformTime::Seconds())
		{
		}

		virtual bool Update() override
		{
			if (GEditor != nullptr && GEditor->PlayWorld != nullptr
				&& GEditor->PlayWorld->HasBegunPlay()
				&& GEditor->PlayWorld->GetFirstPlayerController() != nullptr)
			{
				return true;
			}
			if (FPlatformTime::Seconds() - StartTime > 15.0)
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

	class FCortexWaitForPIEStopped : public IAutomationLatentCommand
	{
	public:
		explicit FCortexWaitForPIEStopped(FAutomationTestBase* InTest)
			: Test(InTest)
			, StartTime(FPlatformTime::Seconds())
		{
		}

		virtual bool Update() override
		{
			if (GEditor != nullptr && GEditor->PlayWorld == nullptr)
			{
				return true;
			}
			if (FPlatformTime::Seconds() - StartTime > 15.0)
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

	class FCortexWaitUntilCommand : public IAutomationLatentCommand
	{
	public:
		FCortexWaitUntilCommand(TFunction<bool()> InCondition, const double InTimeoutSeconds = 2.0)
			: Condition(MoveTemp(InCondition))
			, TimeoutSeconds(InTimeoutSeconds)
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
			return (FPlatformTime::Seconds() - StartTime) > TimeoutSeconds;
		}

	private:
		TFunction<bool()> Condition;
		double TimeoutSeconds;
		double StartTime = 0.0;
	};

	struct FSlateMenuState
	{
		TSharedPtr<FCortexEditorCommandHandler> Handler;
		TSharedPtr<SWidget> Container;
		TSharedPtr<SButton> FirstButton;
		TSharedPtr<SButton> SecondButton;
		int32 FirstClicks = 0;
		int32 SecondClicks = 0;
		bool bSkipped = false;
	};

	FString ReadFocusSlateType(const TSharedPtr<FJsonObject>& Data, const TCHAR* Field)
	{
		const TSharedPtr<FJsonValue> Value = Data.IsValid() ? Data->TryGetField(Field) : nullptr;
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			return FString();
		}
		FString SlateType;
		Value->AsObject()->TryGetStringField(TEXT("slate_type"), SlateType);
		return SlateType;
	}

	TSharedPtr<FJsonObject> MakeKeepKey(const TCHAR* const Key, const TCHAR* const Action)
	{
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("key"), Key);
		Params->SetStringField(TEXT("action"), Action);
		Params->SetStringField(TEXT("focus"), TEXT("keep"));
		return Params;
	}

	bool IsKeyDownInGame(const FKey& Key)
	{
		const UWorld* const World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
		const APlayerController* const Controller = World != nullptr ? World->GetFirstPlayerController() : nullptr;
		return Controller != nullptr && Controller->IsInputKeyDown(Key);
	}

	/** Shows a focusable button in the PIE viewport, so that keys it does not handle bubble to the game. */
	bool AddFocusedButton(FSlateMenuState& State)
	{
		UWorld* const World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
		UGameViewportClient* const ViewportClient = World != nullptr ? World->GetGameViewport() : nullptr;
		if (ViewportClient == nullptr || !ViewportClient->GetGameViewportWidget().IsValid() || !FSlateApplication::IsInitialized())
		{
			return false;
		}
		SAssignNew(State.FirstButton, SButton).IsFocusable(true);
		ViewportClient->AddViewportWidgetContent(State.FirstButton.ToSharedRef(), 100);
		FSlateApplication& Slate = FSlateApplication::Get();
		Slate.SetUserFocus(Slate.GetUserIndexForKeyboard(), State.FirstButton, EFocusCause::SetDirectly);
		return true;
	}

	/** The button, not the viewport, must lose the focus: a viewport that loses it releases every key by itself. */
	void MoveFocusOutOfPIE(FAutomationTestBase& Test, const FSlateMenuState& State)
	{
		FSlateApplication& Slate = FSlateApplication::Get();
		Test.TestEqual(TEXT("the button has the focus before it leaves PIE"),
			Slate.GetUserFocusedWidget(Slate.GetUserIndexForKeyboard()), StaticCastSharedPtr<SWidget>(State.FirstButton));
		Slate.ClearKeyboardFocus(EFocusCause::Cleared);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue475KeepFocusSlateNavTest,
	"Cortex.Editor.Issue475.InjectKey.FocusKeepSlateNavigationAndClick",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorIssue475KeepFocusSlateNavTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue475Test;

	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	const TSharedRef<FSlateMenuState> State = MakeShared<FSlateMenuState>();
	State->Handler = Handler;

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlaying(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.2f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		UWorld* World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
		UGameViewportClient* ViewportClient = World != nullptr ? World->GetGameViewport() : nullptr;
		if (ViewportClient == nullptr || !ViewportClient->GetGameViewportWidget().IsValid() || !FSlateApplication::IsInitialized())
		{
			AddInfo(TEXT("PIE has no game viewport widget - skipping Issue 475 Slate navigation test"));
			State->bSkipped = true;
			return true;
		}

		SAssignNew(State->FirstButton, SButton)
			.IsFocusable(true)
			.OnClicked_Lambda([State]() { ++State->FirstClicks; return FReply::Handled(); });
		SAssignNew(State->SecondButton, SButton)
			.IsFocusable(true)
			.OnClicked_Lambda([State]() { ++State->SecondClicks; return FReply::Handled(); });

		State->Container = SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				State->FirstButton.ToSharedRef()
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				State->SecondButton.ToSharedRef()
			];

		ViewportClient->AddViewportWidgetContent(State->Container.ToSharedRef(), 100);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.1f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Handler]()
	{
		if (State->bSkipped)
		{
			return true;
		}

		FSlateApplication& Slate = FSlateApplication::Get();
		const uint32 KeyboardUser = Slate.GetUserIndexForKeyboard();
		Slate.SetUserFocus(KeyboardUser, State->FirstButton, EFocusCause::SetDirectly);
		TestEqual(TEXT("FirstButton should start focused"), Slate.GetUserFocusedWidget(KeyboardUser), StaticCastSharedPtr<SWidget>(State->FirstButton));

		TSharedPtr<FJsonObject> DownParams = MakeShared<FJsonObject>();
		DownParams->SetStringField(TEXT("key"), TEXT("Down"));
		DownParams->SetStringField(TEXT("focus"), TEXT("keep"));
		DownParams->SetNumberField(TEXT("duration_ms"), 10.0);
		const FCortexCommandResult DownResult = Handler->Execute(TEXT("inject_key"), DownParams);
		TestTrue(TEXT("inject_key Down with focus=keep should succeed"), DownResult.bSuccess);
		if (DownResult.Data.IsValid())
		{
			TestTrue(TEXT("Down press_handled should be true"), DownResult.Data->GetBoolField(TEXT("press_handled")));
			TestEqual(TEXT("focused_before reports SButton"), ReadFocusSlateType(DownResult.Data, TEXT("focused_before")), FString(TEXT("SButton")));
			TestEqual(TEXT("focused_after reports SButton"), ReadFocusSlateType(DownResult.Data, TEXT("focused_after")), FString(TEXT("SButton")));
		}
		TestEqual(TEXT("Down moves focus to SecondButton"), Slate.GetUserFocusedWidget(KeyboardUser), StaticCastSharedPtr<SWidget>(State->SecondButton));
		return true;
	}));
	// Wait past the Down tap release (10ms) across multiple ticks and verify focus stays on SecondButton.
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitUntilCommand([]() { return false; }, 0.15));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Handler]()
	{
		if (State->bSkipped)
		{
			return true;
		}

		FSlateApplication& Slate = FSlateApplication::Get();
		const uint32 KeyboardUser = Slate.GetUserIndexForKeyboard();
		TestEqual(TEXT("SecondButton stays focused after Down release"), Slate.GetUserFocusedWidget(KeyboardUser), StaticCastSharedPtr<SWidget>(State->SecondButton));

		TSharedPtr<FJsonObject> EnterParams = MakeShared<FJsonObject>();
		EnterParams->SetStringField(TEXT("key"), TEXT("Enter"));
		EnterParams->SetStringField(TEXT("focus"), TEXT("keep"));
		EnterParams->SetNumberField(TEXT("duration_ms"), 10.0);
		const FCortexCommandResult EnterResult = Handler->Execute(TEXT("inject_key"), EnterParams);
		TestTrue(TEXT("inject_key Enter with focus=keep should succeed"), EnterResult.bSuccess);
		if (EnterResult.Data.IsValid())
		{
			TestTrue(TEXT("Enter press_handled should be true"), EnterResult.Data->GetBoolField(TEXT("press_handled")));
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitUntilCommand([State]()
	{
		return State->bSkipped || State->SecondClicks >= 1;
	}, 2.0));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (State->bSkipped)
		{
			return true;
		}

		TestEqual(TEXT("FirstButton was not clicked"), State->FirstClicks, 0);
		TestEqual(TEXT("SecondButton was clicked by Enter"), State->SecondClicks, 1);

		if (UWorld* World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr)
		{
			if (UGameViewportClient* ViewportClient = World->GetGameViewport())
			{
				if (State->Container.IsValid())
				{
					ViewportClient->RemoveViewportWidgetContent(State->Container.ToSharedRef());
				}
			}
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStopped(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue475DefaultFocusMovesToViewportTest,
	"Cortex.Editor.Issue475.InjectKey.DefaultFocusMovesToViewport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorIssue475DefaultFocusMovesToViewportTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue475Test;

	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	const TSharedRef<FSlateMenuState> State = MakeShared<FSlateMenuState>();
	State->Handler = Handler;

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlaying(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.2f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		UWorld* World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
		UGameViewportClient* ViewportClient = World != nullptr ? World->GetGameViewport() : nullptr;
		if (ViewportClient == nullptr || !ViewportClient->GetGameViewportWidget().IsValid() || !FSlateApplication::IsInitialized())
		{
			AddInfo(TEXT("PIE has no game viewport widget - skipping Issue 475 default focus test"));
			State->bSkipped = true;
			return true;
		}

		SAssignNew(State->FirstButton, SButton).IsFocusable(true);
		ViewportClient->AddViewportWidgetContent(State->FirstButton.ToSharedRef(), 100);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.1f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Handler]()
	{
		if (State->bSkipped)
		{
			return true;
		}

		FSlateApplication& Slate = FSlateApplication::Get();
		const uint32 KeyboardUser = Slate.GetUserIndexForKeyboard();
		Slate.SetUserFocus(KeyboardUser, State->FirstButton, EFocusCause::SetDirectly);

		// Omitted focus defaults to "viewport": moves focus from FirstButton to SViewport.
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("key"), TEXT("Down"));
		Params->SetStringField(TEXT("action"), TEXT("press"));
		const FCortexCommandResult Result = Handler->Execute(TEXT("inject_key"), Params);
		TestTrue(TEXT("default inject_key should succeed"), Result.bSuccess);
		if (Result.Data.IsValid())
		{
			TestEqual(TEXT("focused_before reports SButton"), ReadFocusSlateType(Result.Data, TEXT("focused_before")), FString(TEXT("SButton")));
			TestEqual(TEXT("focused_after reports SViewport"), ReadFocusSlateType(Result.Data, TEXT("focused_after")), FString(TEXT("SViewport")));
		}
		TestNotEqual(TEXT("default focus=viewport moves focus off FirstButton"),
			Slate.GetUserFocusedWidget(KeyboardUser), StaticCastSharedPtr<SWidget>(State->FirstButton));

		if (UWorld* World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr)
		{
			if (UGameViewportClient* ViewportClient = World->GetGameViewport())
			{
				if (State->FirstButton.IsValid())
				{
					ViewportClient->RemoveViewportWidgetContent(State->FirstButton.ToSharedRef());
				}
			}
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStopped(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue475KeepFocusRefusesPlayWorldShortcutTest,
	"Cortex.Editor.Issue475.InjectKey.FocusKeepRefusesPlayWorldShortcut",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorIssue475KeepFocusRefusesPlayWorldShortcutTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue475Test;

	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlaying(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.2f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Handler]()
	{
		FKey ShortcutKey;
		if (!FindPlainPlayWorldShortcutKey(ShortcutKey))
		{
			AddInfo(TEXT("No plain PlayWorld shortcut is bound on this machine; shortcut refusal check skipped"));
			return true;
		}
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("key"), ShortcutKey.ToString());
		Params->SetStringField(TEXT("focus"), TEXT("keep"));
		const FCortexCommandResult Result = Handler->Execute(TEXT("inject_key"), Params);
		TestFalse(TEXT("inject_key PlayWorld shortcut with focus=keep is still refused"), Result.bSuccess);
		TestEqual(TEXT("refusal code is INVALID_OPERATION"), Result.ErrorCode, CortexErrorCodes::InvalidOperation);
		TestTrue(TEXT("PIE remains active after refused shortcut"), GEditor != nullptr && GEditor->PlayWorld != nullptr);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStopped(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue475KeepFocusRefusesOutsidePIETest,
	"Cortex.Editor.Issue475.InjectKey.FocusKeepRefusesFocusOutsidePIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorIssue475KeepFocusRefusesOutsidePIETest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue475Test;

	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	const TSharedRef<TSharedPtr<SWindow>> OutsideWindow = MakeShared<TSharedPtr<SWindow>>();
	const TSharedRef<TSharedPtr<SButton>> OutsideButton = MakeShared<TSharedPtr<SButton>>();
	const TSharedRef<bool> bSkipped = MakeShared<bool>(false);

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlaying(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.2f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, OutsideWindow, OutsideButton, bSkipped]()
	{
		if (!FSlateApplication::IsInitialized())
		{
			AddInfo(TEXT("SlateApplication not initialized - skipping outside-PIE focus guard test"));
			*bSkipped = true;
			return true;
		}
		FSlateApplication& Slate = FSlateApplication::Get();
		SAssignNew(*OutsideButton, SButton).IsFocusable(true);
		*OutsideWindow = SNew(SWindow)
			.ScreenPosition(FVector2D(40.0, 40.0))
			.ClientSize(FVector2D(120.0, 80.0))
			.FocusWhenFirstShown(false)
			.ActivationPolicy(EWindowActivationPolicy::Never)
			.UseOSWindowBorder(false)
			.CreateTitleBar(false)
			[
				(*OutsideButton).ToSharedRef()
			];
		Slate.AddWindow((*OutsideWindow).ToSharedRef(), true);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.1f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Handler, OutsideWindow, OutsideButton, bSkipped]()
	{
		if (*bSkipped)
		{
			return true;
		}
		FSlateApplication& Slate = FSlateApplication::Get();
		const uint32 KeyboardUser = Slate.GetUserIndexForKeyboard();
		Slate.SetUserFocus(KeyboardUser, *OutsideButton, EFocusCause::SetDirectly);
		TestEqual(TEXT("OutsideButton holds keyboard focus"),
			Slate.GetUserFocusedWidget(KeyboardUser), StaticCastSharedPtr<SWidget>(*OutsideButton));

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("key"), TEXT("Delete"));
		Params->SetStringField(TEXT("focus"), TEXT("keep"));
		const FCortexCommandResult Result = Handler->Execute(TEXT("inject_key"), Params);
		TestFalse(TEXT("inject_key focus=keep refuses when keyboard focus is outside PIE"), Result.bSuccess);
		TestEqual(TEXT("refusal code is INVALID_OPERATION"), Result.ErrorCode, CortexErrorCodes::InvalidOperation);

		if (OutsideWindow->IsValid())
		{
			(*OutsideWindow)->RequestDestroyWindow();
			OutsideWindow->Reset();
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStopped(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue475KeepFocusReleasesOutsidePIETest,
	"Cortex.Editor.Issue475.InjectKey.FocusKeepReleasesKeyAfterFocusLeftPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorIssue475KeepFocusReleasesOutsidePIETest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue475Test;

	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	const TSharedRef<FSlateMenuState> State = MakeShared<FSlateMenuState>();
	State->Handler = Handler;

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlaying(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.2f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Handler]()
	{
		if (!AddFocusedButton(*State))
		{
			AddInfo(TEXT("PIE has no game viewport widget - skipping key release test"));
			State->bSkipped = true;
			return true;
		}
		TestTrue(TEXT("press succeeds"), Handler->Execute(TEXT("inject_key"), MakeKeepKey(TEXT("K"), TEXT("press"))).bSuccess);
		const TSharedPtr<FJsonObject> Tap = MakeKeepKey(TEXT("L"), TEXT("tap"));
		Tap->SetNumberField(TEXT("duration_ms"), 300.0);
		TestTrue(TEXT("tap succeeds"), Handler->Execute(TEXT("inject_key"), Tap).bSuccess);
		// In the same frame, so that no tap release can run before the focus is outside PIE.
		const FViewport* const Viewport = GEditor->PlayWorld->GetGameViewport()->Viewport;
		TestTrue(TEXT("the viewport has the tapped key down"), Viewport != nullptr && Viewport->KeyState(EKeys::L));
		MoveFocusOutOfPIE(*this, *State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitUntilCommand([State]() { return State->bSkipped || IsKeyDownInGame(EKeys::K); }, 5.0));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Handler]()
	{
		if (State->bSkipped)
		{
			return true;
		}
		TestTrue(TEXT("the game sees the pressed key"), IsKeyDownInGame(EKeys::K));
		TestTrue(TEXT("a release is accepted while the focus is outside PIE"),
			Handler->Execute(TEXT("inject_key"), MakeKeepKey(TEXT("K"), TEXT("release"))).bSuccess);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitUntilCommand([State]()
	{
		return State->bSkipped || (!IsKeyDownInGame(EKeys::K) && !IsKeyDownInGame(EKeys::L));
	}, 5.0));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (!State->bSkipped)
		{
			TestFalse(TEXT("the released key is up in the game"), IsKeyDownInGame(EKeys::K));
			TestFalse(TEXT("the tapped key is up in the game"), IsKeyDownInGame(EKeys::L));
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStopped(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue475SequenceReleasesAfterRefusalTest,
	"Cortex.Editor.Issue475.InjectInputSequence.ReleasesKeysAfterRefusedStep",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorIssue475SequenceReleasesAfterRefusalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue475Test;

	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	const TSharedRef<FSlateMenuState> State = MakeShared<FSlateMenuState>();
	State->Handler = Handler;
	const TSharedRef<FString> ErrorCode = MakeShared<FString>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlaying(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.2f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Handler, ErrorCode]()
	{
		if (!AddFocusedButton(*State))
		{
			AddInfo(TEXT("PIE has no game viewport widget - skipping sequence release test"));
			State->bSkipped = true;
			return true;
		}
		const auto MakeStep = [](const TSharedPtr<FJsonObject>& Step, const double AtMs)
		{
			Step->SetStringField(TEXT("kind"), TEXT("key"));
			Step->SetNumberField(TEXT("at_ms"), AtMs);
			return MakeShared<FJsonValueObject>(Step);
		};
		TArray<TSharedPtr<FJsonValue>> Steps;
		Steps.Add(MakeStep(MakeKeepKey(TEXT("K"), TEXT("press")), 0.0));
		Steps.Add(MakeStep(MakeKeepKey(TEXT("L"), TEXT("tap")), 3000.0));
		Steps.Add(MakeStep(MakeKeepKey(TEXT("K"), TEXT("release")), 20000.0));
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetArrayField(TEXT("steps"), Steps);
		const FCortexCommandResult Result = Handler->Execute(TEXT("inject_input_sequence"), Params,
			[this, ErrorCode](FCortexCommandResult Reply)
			{
				*ErrorCode = Reply.ErrorCode;
				const UWorld* const World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
				const UGameViewportClient* const Client = World != nullptr ? World->GetGameViewport() : nullptr;
				TestTrue(TEXT("the held key is released before the reply"),
					Client != nullptr && Client->Viewport != nullptr && !Client->Viewport->KeyState(EKeys::K));
			});
		TestTrue(TEXT("the sequence is accepted"), Result.bIsDeferred);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitUntilCommand([State]() { return State->bSkipped || IsKeyDownInGame(EKeys::K); }, 2.0));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (!State->bSkipped)
		{
			TestTrue(TEXT("the game sees the pressed key"), IsKeyDownInGame(EKeys::K));
			MoveFocusOutOfPIE(*this, *State);
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitUntilCommand([State, ErrorCode]()
	{
		return State->bSkipped || (!ErrorCode->IsEmpty() && !IsKeyDownInGame(EKeys::K));
	}, 10.0));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, ErrorCode]()
	{
		if (!State->bSkipped)
		{
			TestEqual(TEXT("the refused tap ends the sequence"), *ErrorCode, FString(CortexErrorCodes::InvalidOperation));
			TestFalse(TEXT("the key pressed before it is up in the game"), IsKeyDownInGame(EKeys::K));
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStopped(this));
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
