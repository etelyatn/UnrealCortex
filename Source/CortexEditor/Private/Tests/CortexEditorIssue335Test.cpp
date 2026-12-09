// Issue 335 PIE input gaps: inject_input_action must be able to deliver through the keys a CommonUI action
// binding is driven by, inject_key must not silently execute the editor's stop-PIE shortcut, and inject_mouse must
// offer a direct PIE-window route that works while another window covers the point.

#include "Misc/AutomationTest.h"

#include "CortexEditorCommandHandler.h"
#include "Operations/CortexEditorInputOps.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "InputCoreTypes.h"
#include "InputMappingContext.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "Widgets/SViewport.h"
#include "Widgets/SWindow.h"
#include "Framework/Commands/UICommandInfo.h"
#include "Kismet2/DebuggerCommands.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexEditorIssue335Test
{
	bool IsPlainEscapeBoundToStop()
	{
		const FPlayWorldCommands& Commands = FPlayWorldCommands::Get();
		if (!Commands.StopPlaySession.IsValid())
		{
			return false;
		}
		const FInputChord Active = *Commands.StopPlaySession->GetActiveChord(EMultipleKeyBindingIndex::Primary);
		return Active.Key == EKeys::Escape && !Active.bShift && !Active.bCtrl && !Active.bAlt && !Active.bCmd;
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

	class FCortexWaitFrames : public IAutomationLatentCommand
	{
	public:
		explicit FCortexWaitFrames(const int32 InFrames)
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

	class FCortexEndPIEIfRunning : public IAutomationLatentCommand
	{
	public:
		virtual bool Update() override
		{
			if (GEditor != nullptr && GEditor->PlayWorld != nullptr)
			{
				GEditor->RequestEndPlayMap();
			}
			return true;
		}
	};

	/** Starts PIE, calls inject_key Escape, and requires a refusal instead of the editor's stop-PIE shortcut. */
	class FCortexEscapeShortcutGuard : public IAutomationLatentCommand
	{
	public:
		FCortexEscapeShortcutGuard(
			FAutomationTestBase* InTest,
			TSharedRef<FCortexEditorCommandHandler> InHandler)
			: Test(InTest)
			, Handler(MoveTemp(InHandler))
		{
		}

		virtual bool Update() override
		{
			if (!IsPlainEscapeBoundToStop())
			{
				Test->AddInfo(TEXT("StopPlaySession is not bound to plain Escape on this machine; dispatch check skipped"));
				return true;
			}
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("key"), TEXT("Escape"));
			const FCortexCommandResult Result = Handler->Execute(TEXT("inject_key"), Params);
			Test->TestFalse(TEXT("inject_key Escape is refused while PIE runs"), Result.bSuccess);
			Test->TestEqual(TEXT("the refusal names an editor shortcut"),
				Result.ErrorCode, CortexErrorCodes::InvalidOperation);
			Test->TestTrue(TEXT("PIE is still running after the refused key"),
				GEditor != nullptr && GEditor->PlayWorld != nullptr);

			// The explicit override still dispatches the key; PIE teardown is the operator's choice.
			TSharedPtr<FJsonObject> Allowed = MakeShared<FJsonObject>();
			Allowed->SetStringField(TEXT("key"), TEXT("Escape"));
			Allowed->SetBoolField(TEXT("allow_editor_shortcut"), true);
			const FCortexCommandResult AllowedResult = Handler->Execute(TEXT("inject_key"), Allowed);
			Test->TestTrue(TEXT("the explicit editor-shortcut override dispatches"), AllowedResult.bSuccess);
			return true;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FCortexEditorCommandHandler> Handler;
	};

	/** Injects a click through the PIE window while a cover window owns the point. */
	class FCortexCoveredViewportClick : public IAutomationLatentCommand
	{
	public:
		FCortexCoveredViewportClick(
			FAutomationTestBase* InTest,
			TSharedRef<FCortexEditorCommandHandler> InHandler)
			: Test(InTest)
			, Handler(MoveTemp(InHandler))
		{
		}

		virtual bool Update() override
		{
			if (Phase == 0)
			{
				UWorld* World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
				UGameViewportClient* ViewportClient = World != nullptr ? World->GetGameViewport() : nullptr;
				if (ViewportClient == nullptr || !ViewportClient->GetGameViewportWidget().IsValid())
				{
					Test->AddInfo(TEXT("PIE has no game viewport widget - skipping the covered-window click"));
					return true;
				}
				const TSharedPtr<SWidget> ViewportWidget = ViewportClient->GetGameViewportWidget();
				const FGeometry Geometry = ViewportWidget->GetCachedGeometry();
				const FVector2D Size = Geometry.GetLocalSize();
				if (Size.X <= 1.0 || Size.Y <= 1.0)
				{
					// Slate can expose the game viewport before its first layout pass; wait a few frames.
					if (++GeometryWaitFrames < 60)
					{
						return false;
					}
					Test->AddError(TEXT("The PIE viewport widget has no laid-out geometry"));
					return true;
				}
				Target = Geometry.GetAbsolutePosition() + Size * 0.5;
				FSlateApplication& Slate = FSlateApplication::Get();
				CoverWindow = SNew(SWindow)
					.ScreenPosition(Target - FVector2D(60.0, 60.0))
					.ClientSize(FVector2D(120.0, 120.0))
					.FocusWhenFirstShown(false)
					.ActivationPolicy(EWindowActivationPolicy::Never)
					.IsTopmostWindow(true)
					.UseOSWindowBorder(true)
					.HasCloseButton(false)
					.CreateTitleBar(false);
				Slate.AddWindow(CoverWindow.ToSharedRef(), true);
				TArray<TSharedRef<SWindow>> TopLevelWindows = Slate.GetInteractiveTopLevelWindows();
				Slate.ArrangeWindowToFrontVirtual(TopLevelWindows, CoverWindow.ToSharedRef());
				++Phase;
				return false;
			}

			// Let Slate lay out and position the new window before probing it.
			if (Phase < 3)
			{
				++Phase;
				return false;
			}

			FSlateApplication& Slate = FSlateApplication::Get();
			const FVector2D CursorBefore = Slate.GetCursorPos();

			// Prove the cover owns the point: normal hit testing cannot reach the PIE viewport there.
			TSharedPtr<FJsonObject> ProbeParams = MakeShared<FJsonObject>();
			ProbeParams->SetStringField(TEXT("action"), TEXT("scroll"));
			ProbeParams->SetNumberField(TEXT("x"), Target.X);
			ProbeParams->SetNumberField(TEXT("y"), Target.Y);
			ProbeParams->SetNumberField(TEXT("delta"), 0.0);
			const FCortexCommandResult ProbeResult = Handler->Execute(TEXT("inject_mouse"), ProbeParams);
			if (Test->TestTrue(TEXT("the covered point probe succeeds"), ProbeResult.bSuccess)
				&& Test->TestTrue(TEXT("the probe has data"), ProbeResult.Data.IsValid()))
			{
				if (ProbeResult.Data->GetBoolField(TEXT("hover_possible")))
				{
					// Slate/OS z-order can change between runs; the direct route assertions below still run.
					Test->AddInfo(TEXT("The cover window did not own the point in this run; cover assertion skipped"));
				}
				else
				{
					Test->TestEqual(TEXT("the refusal names the covered window"),
						ProbeResult.Data->GetStringField(TEXT("reason")), FString(TEXT("pie_window_not_under_cursor")));
				}
			}

			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("action"), TEXT("click"));
			Params->SetStringField(TEXT("button"), TEXT("left"));
			Params->SetNumberField(TEXT("x"), Target.X);
			Params->SetNumberField(TEXT("y"), Target.Y);
			Params->SetStringField(TEXT("target"), TEXT("pie_window"));
			Params->SetNumberField(TEXT("hold_ms"), 30.0);
			if (!bClickIssued)
			{
				bClickIssued = true;
				const FCortexCommandResult Issued = Handler->Execute(
					TEXT("inject_mouse"), Params,
					[this](FCortexCommandResult CallbackResult)
					{
						bAnswered = true;
						bAnswerSuccess = CallbackResult.bSuccess;
						ErrorCode = CallbackResult.ErrorCode;
						ErrorMessage = CallbackResult.ErrorMessage;
						if (CallbackResult.Data.IsValid())
						{
							AnswerData = CallbackResult.Data;
						}
					});
				Test->TestTrue(TEXT("a covered-window click answers after its release tick"), Issued.bIsDeferred);
				Test->TestTrue(TEXT("the direct route does not move the OS cursor"),
					FVector2D::Distance(Slate.GetCursorPos(), CursorBefore) <= 2.0);
				return false;
			}

			// The reply arrives on the release tick; wait for it before asserting the halves.
			if (!bAnswered)
			{
				if (++FramesWaiting > 180)
				{
					Test->AddError(TEXT("Timed out waiting for the deferred covered-window click reply"));
					return true;
				}
				return false;
			}

			Test->TestTrue(*FString::Printf(TEXT("covered-window click succeeds (%s: %s)"),
				*ErrorCode, *ErrorMessage), bAnswerSuccess);
			if (bAnswerSuccess && AnswerData.IsValid())
			{
				Test->TestEqual(TEXT("the routed target is echoed"),
					AnswerData->GetStringField(TEXT("target")), FString(TEXT("pie_window")));
				Test->TestTrue(TEXT("the direct PIE-window route handled the press"),
					AnswerData->HasTypedField<EJson::Boolean>(TEXT("press_handled"))
					&& AnswerData->GetBoolField(TEXT("press_handled")));
				Test->TestTrue(TEXT("the direct PIE-window route reports the release separately"),
					AnswerData->HasTypedField<EJson::Boolean>(TEXT("release_handled")));
			}
			Test->TestTrue(TEXT("the direct route leaves the OS cursor untouched"),
				FVector2D::Distance(Slate.GetCursorPos(), CursorBefore) <= 2.0);

			if (CoverWindow.IsValid())
			{
				Slate.DestroyWindowImmediately(CoverWindow.ToSharedRef());
				CoverWindow.Reset();
			}
			return true;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FCortexEditorCommandHandler> Handler;
		TSharedPtr<SWindow> CoverWindow;
		FVector2D Target = FVector2D::ZeroVector;
		int32 Phase = 0;
		int32 GeometryWaitFrames = 0;
		bool bClickIssued = false;
		bool bAnswered = false;
		bool bAnswerSuccess = false;
		int32 FramesWaiting = 0;
		FString ErrorCode;
		FString ErrorMessage;
		TSharedPtr<FJsonObject> AnswerData;
	};

	/** A mapped action whose only key is Escape must be refused by the same PlayWorld guard as inject_key. */
	class FCortexMappedEscapeGuard : public IAutomationLatentCommand
	{
	public:
		FCortexMappedEscapeGuard(
			FAutomationTestBase* InTest,
			TSharedRef<FCortexEditorCommandHandler> InHandler)
			: Test(InTest)
			, Handler(MoveTemp(InHandler))
		{
		}

		virtual bool Update() override
		{
			if (!IsPlainEscapeBoundToStop())
			{
				Test->AddInfo(TEXT("StopPlaySession is not bound to plain Escape on this machine; mapped key check skipped"));
				return true;
			}
			UWorld* World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
			APlayerController* PlayerController = World != nullptr ? World->GetFirstPlayerController() : nullptr;
			ULocalPlayer* LocalPlayer = PlayerController != nullptr ? PlayerController->GetLocalPlayer() : nullptr;
			UEnhancedInputLocalPlayerSubsystem* Subsystem = LocalPlayer != nullptr
				? LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>()
				: nullptr;
			if (Subsystem == nullptr)
			{
				Test->AddInfo(TEXT("PIE has no Enhanced Input subsystem - skipping mapped Escape guard"));
				return true;
			}

			UInputAction* Action = NewObject<UInputAction>(GetTransientPackage(), FName(TEXT("IA_CortexIssue335Escape")));
			Action->ValueType = EInputActionValueType::Boolean;
			UInputMappingContext* MappingContext = NewObject<UInputMappingContext>(
				GetTransientPackage(), FName(TEXT("IMC_CortexIssue335Escape")));
			MappingContext->MapKey(Action, EKeys::Escape);
			FModifyContextOptions Options;
			Options.bForceImmediately = true;
			Subsystem->AddMappingContext(MappingContext, 0, Options);

			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("action_name"), Action->GetPathName());
			Params->SetStringField(TEXT("delivery"), TEXT("mapped_keys"));
			const FCortexCommandResult Result = Handler->Execute(TEXT("inject_input_action"), Params);
			Test->TestFalse(TEXT("a mapped Escape is refused"), Result.bSuccess);
			Test->TestEqual(TEXT("mapped Escape refusal code"), Result.ErrorCode, CortexErrorCodes::InvalidOperation);
			Test->TestTrue(TEXT("PIE survives the refused mapped Escape"),
				GEditor != nullptr && GEditor->PlayWorld != nullptr);

			Subsystem->RemoveMappingContext(MappingContext);
			Action->MarkAsGarbage();
			MappingContext->MarkAsGarbage();
			return true;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FCortexEditorCommandHandler> Handler;
	};

	/** Delivers a mapped Enhanced Input action through the keys a CommonUI binding listens to. */
	class FCortexMappedActionDelivery : public IAutomationLatentCommand
	{
	public:
		FCortexMappedActionDelivery(
			FAutomationTestBase* InTest,
			TSharedRef<FCortexEditorCommandHandler> InHandler)
			: Test(InTest)
			, Handler(MoveTemp(InHandler))
			, TriggeredCount(MakeShared<int32, ESPMode::ThreadSafe>(0))
		{
		}

		virtual bool Update() override
		{
			if (bIssued)
			{
				if (++FramesSinceIssue < 3)
				{
					return false;
				}
				Test->TestTrue(TEXT("the mapped key reached the Enhanced Input action"), *TriggeredCount > 0);
				if (Action != nullptr && Subsystem != nullptr && MappingContext != nullptr)
				{
					Subsystem->RemoveMappingContext(MappingContext);
				}
				if (Action != nullptr)
				{
					Action->MarkAsGarbage();
				}
				if (MappingContext != nullptr)
				{
					MappingContext->MarkAsGarbage();
				}
				return true;
			}

			UWorld* World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
			APlayerController* PlayerController = World != nullptr ? World->GetFirstPlayerController() : nullptr;
			ULocalPlayer* LocalPlayer = PlayerController != nullptr ? PlayerController->GetLocalPlayer() : nullptr;
			Subsystem = LocalPlayer != nullptr
				? LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>()
				: nullptr;
			UEnhancedInputComponent* InputComponent = PlayerController != nullptr
				? Cast<UEnhancedInputComponent>(PlayerController->InputComponent)
				: nullptr;
			if (Subsystem == nullptr || InputComponent == nullptr)
			{
				Test->AddInfo(TEXT("PIE has no Enhanced Input subsystem/component - skipping mapped-key delivery"));
				return true;
			}

			Action = NewObject<UInputAction>(GetTransientPackage(), FName(TEXT("IA_CortexIssue335Mapped")));
			Action->ValueType = EInputActionValueType::Boolean;
			MappingContext = NewObject<UInputMappingContext>(
				GetTransientPackage(), FName(TEXT("IMC_CortexIssue335Mapped")));
			MappingContext->MapKey(Action, EKeys::SpaceBar);
			FModifyContextOptions Options;
			Options.bForceImmediately = true;
			Subsystem->AddMappingContext(MappingContext, 0, Options);
			InputComponent->BindActionValueLambda(
				Action, ETriggerEvent::Triggered,
				[Counter = TriggeredCount](const FInputActionValue&) { ++(*Counter); });

			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("action_name"), Action->GetPathName());
			Params->SetStringField(TEXT("delivery"), TEXT("mapped_keys"));
			const FCortexCommandResult Result = Handler->Execute(TEXT("inject_input_action"), Params);
			bIssued = true;
			Test->TestTrue(*FString::Printf(TEXT("mapped-key action delivery succeeds (%s: %s)"),
				*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess);
			if (Result.bSuccess && Result.Data.IsValid())
			{
				Test->TestEqual(TEXT("the delivery mode is echoed"),
					Result.Data->GetStringField(TEXT("delivery")), FString(TEXT("mapped_keys")));
				const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
				Test->TestTrue(TEXT("the mapped keys are reported"),
					Result.Data->TryGetArrayField(TEXT("mapped_keys"), Keys) && Keys != nullptr);
				bool bFoundSpaceBar = false;
				if (Keys != nullptr)
				{
					for (const TSharedPtr<FJsonValue>& Value : *Keys)
					{
						bFoundSpaceBar |= Value->AsString() == TEXT("SpaceBar");
					}
				}
				Test->TestTrue(TEXT("SpaceBar is the reported mapped key"), bFoundSpaceBar);
			}
			return false;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FCortexEditorCommandHandler> Handler;
		UInputAction* Action = nullptr;
		UInputMappingContext* MappingContext = nullptr;
		UEnhancedInputLocalPlayerSubsystem* Subsystem = nullptr;
		TSharedRef<int32, ESPMode::ThreadSafe> TriggeredCount;
		bool bIssued = false;
		int32 FramesSinceIssue = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorEscapeShortcutGuardTest,
	"Cortex.Editor.PIEInput.EscapeEditorShortcut",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorEscapeShortcutGuardTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue335Test;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlaying(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.3f));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexEscapeShortcutGuard(this, Handler));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexEndPIEIfRunning());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStopped(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorCoveredViewportClickTest,
	"Cortex.Editor.PIEInput.CoveredViewportClick",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorCoveredViewportClickTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue335Test;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlaying(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexCoveredViewportClick(this, Handler));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexEndPIEIfRunning());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStopped(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPlayWorldChordBindingTest,
	"Cortex.Editor.PIEInput.PlayWorldChordBinding",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorPlayWorldChordBindingTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FPlayWorldCommands& Commands = FPlayWorldCommands::Get();
	if (!TestTrue(TEXT("StopPlaySession is registered"), Commands.StopPlaySession.IsValid()))
	{
		return false;
	}
	const FInputChord Active = *Commands.StopPlaySession->GetActiveChord(EMultipleKeyBindingIndex::Primary);
	const FInputChord Default = Commands.StopPlaySession->GetDefaultChord(EMultipleKeyBindingIndex::Primary);
	TestEqual(TEXT("StopPlaySession active chord key is Escape"), Active.Key, EKeys::Escape);
	TestEqual(TEXT("StopPlaySession default chord key is Escape"), Default.Key, EKeys::Escape);

	FString CommandName;
	TestTrue(TEXT("the active StopPlaySession chord is recognized as a PlayWorld shortcut"),
		FCortexEditorInputOps::IsEditorPlayWorldChordForTest(Active, CommandName));
	TestEqual(TEXT("the recognized command is StopPlaySession"), CommandName, FString(TEXT("StopPlaySession")));
	TestFalse(TEXT("an unbound chord is not a PlayWorld shortcut"),
		FCortexEditorInputOps::IsEditorPlayWorldChordForTest(FInputChord(EKeys::F12), CommandName));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorMappedEscapeGuardTest,
	"Cortex.Editor.PIEInput.MappedEscapeGuard",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorMappedEscapeGuardTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue335Test;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlaying(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexMappedEscapeGuard(this, Handler));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexEndPIEIfRunning());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStopped(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorMappedActionDeliveryTest,
	"Cortex.Editor.PIEInput.ActionMappedKeys",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorMappedActionDeliveryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue335Test;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlaying(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexMappedActionDelivery(this, Handler));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFrames(5));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexEndPIEIfRunning());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStopped(this));
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
