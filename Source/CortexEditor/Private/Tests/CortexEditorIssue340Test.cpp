// Issue 340 readback and click gaps: a click must be a real move/press/release sequence whose release lands on a
// later tick (so a table row selects on the release of a press it captured), the reply must separate the press from
// the release handling, inject_mouse must accept viewport pixels, and get_viewport_info must describe the PIE
// viewport (size, camera, client-area origin) instead of the level editor viewport while PIE runs.

#include "Misc/AutomationTest.h"

#include "Camera/PlayerCameraManager.h"
#include "CortexEditorCommandHandler.h"
#include "CortexEditorPIEState.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "IAssetViewport.h"
#include "LevelEditor.h"
#include "Modules/ModuleManager.h"
#include "Slate/SceneViewport.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "Types/ReflectionMetadata.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/SListView.h"
#include "Widgets/Views/STableRow.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexEditorIssue340Test
{
	FSceneViewport* GetPIEViewport()
	{
		return GEditor != nullptr ? static_cast<FSceneViewport*>(GEditor->GetPIEViewport()) : nullptr;
	}

	/** The PIE viewport widget whose cached geometry is the screen-space client area the screenshots show. */
	TSharedPtr<SWidget> GetPIEViewportWidget()
	{
		FSceneViewport* Viewport = GetPIEViewport();
		return Viewport != nullptr ? Viewport->GetViewportWidget().Pin() : nullptr;
	}

	class FCortexWaitFrames340 : public IAutomationLatentCommand
	{
	public:
		explicit FCortexWaitFrames340(const int32 InFrames)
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

	class FCortexStartNewWindowPIE340 : public IAutomationLatentCommand
	{
	public:
		FCortexStartNewWindowPIE340(FAutomationTestBase* InTest, TSharedRef<FCortexEditorCommandHandler> InHandler)
			: Test(InTest)
			, Handler(MoveTemp(InHandler))
		{
		}

		virtual bool Update() override
		{
			const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("mode"), TEXT("new_window"));
			const FCortexCommandResult Result = Handler->Execute(
				TEXT("start_pie"), Params,
				[](FCortexCommandResult) {});
			Test->TestTrue(TEXT("start_pie new_window is accepted"), Result.bIsDeferred);
			return true;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FCortexEditorCommandHandler> Handler;
	};

	class FCortexWaitForPIEPlaying340 : public IAutomationLatentCommand
	{
	public:
		explicit FCortexWaitForPIEPlaying340(FAutomationTestBase* InTest)
			: Test(InTest)
			, StartTime(FPlatformTime::Seconds())
		{
		}

		virtual bool Update() override
		{
			FSceneViewport* Viewport = GetPIEViewport();
			if (GEditor != nullptr
				&& GEditor->PlayWorld != nullptr
				&& GEditor->PlayWorld->HasBegunPlay()
				&& GEditor->PlayWorld->GetFirstPlayerController() != nullptr
				&& Viewport != nullptr
				&& GetPIEViewportWidget().IsValid())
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
		double StartTime;
	};

	class FCortexEndPIEIfRunning340 : public IAutomationLatentCommand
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

	class FCortexWaitForPIEStopped340 : public IAutomationLatentCommand
	{
	public:
		explicit FCortexWaitForPIEStopped340(FAutomationTestBase* InTest)
			: Test(InTest)
			, StartTime(FPlatformTime::Seconds())
		{
		}

		virtual bool Update() override
		{
			if (GEditor == nullptr || GEditor->PlayWorld == nullptr)
			{
				return true;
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
		double StartTime;
	};

	/** "slate_type name class" of one handler object, or empty when the reply has none. */
	FString DescribeHandler(const FJsonObject& Data, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Handler = nullptr;
		if (!Data.TryGetObjectField(Field, Handler))
		{
			return FString();
		}
		FString SlateType;
		FString Name;
		FString Class;
		(*Handler)->TryGetStringField(TEXT("slate_type"), SlateType);
		(*Handler)->TryGetStringField(TEXT("name"), Name);
		(*Handler)->TryGetStringField(TEXT("class"), Class);
		return FString::Printf(TEXT("%s %s %s"), *SlateType, *Name, *Class);
	}

	/** Shared state of the click test: the topmost list window, its item and the deferred reply. */
	struct FClickTestState
	{
		/** Keeps the handler (and its PIE state, which owns the pending click reply) alive for the whole test. */
		TSharedPtr<FCortexEditorCommandHandler> Handler;
		TSharedPtr<SWindow> Window;
		TArray<TSharedPtr<FString>> Items;
		TSharedPtr<SListView<TSharedPtr<FString>>> ListView;

		bool bInsideExecute = false;
		bool bSelectedDuringCall = false;
		bool bSelected = false;

		FString PressHandler;
		FString ReleaseHandler;
		bool bAnswered = false;
		bool bAnswerSuccess = false;
		bool bAnswerHasData = false;
		FString AnswerErrorCode;
		FString AnswerErrorMessage;
		int32 ReplyFramesWaited = 0;
		bool bPressHandled = false;
		bool bReleaseHandled = false;
		bool bHasPressHandled = false;
		bool bHasReleaseHandled = false;
	};

	/** A topmost window holding a one-row list, so a click can be observed at the table-row level. */
	class FCortexCreateClickList340 : public IAutomationLatentCommand
	{
	public:
		FCortexCreateClickList340(FAutomationTestBase* InTest, TSharedRef<FClickTestState> InState)
			: Test(InTest)
			, State(MoveTemp(InState))
		{
		}

		virtual bool Update() override
		{
			FSceneViewport* Viewport = GetPIEViewport();
			const TSharedPtr<SWidget> ViewportWidget = GetPIEViewportWidget();
			if (Viewport == nullptr || !ViewportWidget.IsValid())
			{
				Test->AddError(TEXT("PIE has no viewport widget to anchor the list window"));
				return true;
			}
			const FVector2D Center = ViewportWidget->GetCachedGeometry().LocalToAbsolute(
				ViewportWidget->GetCachedGeometry().GetLocalSize() * 0.5);

			State->Items.Add(MakeShared<FString>(TEXT("Row")));
			// The row delegate must not own the state: the state owns the list, and the cycle would outlive the test.
			const TWeakPtr<FClickTestState> WeakState = State;
			State->Window = SNew(SWindow)
				.ScreenPosition(Center - FVector2D(150.0, 30.0))
				.ClientSize(FVector2D(300.0, 60.0))
				.FocusWhenFirstShown(false)
				.ActivationPolicy(EWindowActivationPolicy::Never)
				.IsTopmostWindow(true)
				.UseOSWindowBorder(true)
				.HasCloseButton(false)
				.CreateTitleBar(false);
			State->Window->SetContent(
				SNew(SBox)
				.Padding(FMargin(2.0f))
				[
					SAssignNew(State->ListView, SListView<TSharedPtr<FString>>)
					// What UMG puts on the Slate widget of a UWidget; the row below it has none of its own (issue 474).
					.AddMetaData(MakeShared<FReflectionMetaData>(
						FName(TEXT("CortexClickList")), UObject::StaticClass(), nullptr, nullptr))
					.ListItemsSource(&State->Items)
					.SelectionMode(ESelectionMode::Single)
					.OnGenerateRow_Lambda([](TSharedPtr<FString> Item, const TSharedRef<STableViewBase>& OwnerTable)
					{
						return SNew(STableRow<TSharedPtr<FString>>, OwnerTable)
						[
							SNew(STextBlock).Text(FText::FromString(*Item))
						];
					})
					.OnSelectionChanged_Lambda([WeakState](TSharedPtr<FString>, ESelectInfo::Type)
					{
						if (const TSharedPtr<FClickTestState> InState = WeakState.Pin())
						{
							InState->bSelected = true;
							if (InState->bInsideExecute)
							{
								InState->bSelectedDuringCall = true;
							}
						}
					})
				]);
			FSlateApplication::Get().AddWindow(State->Window.ToSharedRef(), true);
			TArray<TSharedRef<SWindow>> TopLevelWindows = FSlateApplication::Get().GetInteractiveTopLevelWindows();
			FSlateApplication::Get().ArrangeWindowToFrontVirtual(TopLevelWindows, State->Window.ToSharedRef());
			return true;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FClickTestState> State;
	};

	/**
	 * Clicks the list row through editor.inject_mouse. The reply is deferred until the release tick, so the row can
	 * only select when the press and the release are separated by a tick.
	 */
	class FCortexClickListRow340 : public IAutomationLatentCommand
	{
	public:
		FCortexClickListRow340(
			FAutomationTestBase* InTest,
			TSharedRef<FCortexEditorCommandHandler> InHandler,
			TSharedRef<FClickTestState> InState)
			: Test(InTest)
			, Handler(MoveTemp(InHandler))
			, State(MoveTemp(InState))
		{
		}

		virtual bool Update() override
		{
			if (!State->ListView.IsValid() || State->Items.Num() == 0)
			{
				Test->AddError(TEXT("The list window was not created"));
				return true;
			}
			const TSharedPtr<ITableRow> Row = State->ListView->WidgetFromItem(State->Items[0]);
			if (!Row.IsValid())
			{
				Test->AddError(TEXT("The list row widget was not generated"));
				return true;
			}
			const TSharedPtr<STableRow<TSharedPtr<FString>>> RowWidget =
				StaticCastSharedPtr<STableRow<TSharedPtr<FString>>>(Row);
			if (!RowWidget.IsValid())
			{
				Test->AddError(TEXT("The list row widget has an unexpected type"));
				return true;
			}
			const FGeometry RowGeometry = RowWidget->GetCachedGeometry();
			if (RowGeometry.GetLocalSize().X <= 1.0 || RowGeometry.GetLocalSize().Y <= 1.0)
			{
				Test->AddError(TEXT("The list row has no laid-out geometry"));
				return true;
			}
			const FVector2D RowCenter = RowGeometry.GetAbsolutePosition() + RowGeometry.GetLocalSize() * 0.5;

			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("action"), TEXT("click"));
			Params->SetStringField(TEXT("button"), TEXT("left"));
			Params->SetNumberField(TEXT("x"), RowCenter.X);
			Params->SetNumberField(TEXT("y"), RowCenter.Y);
			Params->SetNumberField(TEXT("hold_ms"), 30.0);

			State->bInsideExecute = true;
			const FCortexCommandResult Result = Handler->Execute(
				TEXT("inject_mouse"), Params,
				[InState = State](FCortexCommandResult CallbackResult)
				{
					InState->bAnswered = true;
					InState->bAnswerSuccess = CallbackResult.bSuccess;
					InState->bAnswerHasData = CallbackResult.Data.IsValid();
					InState->AnswerErrorCode = CallbackResult.ErrorCode;
					InState->AnswerErrorMessage = CallbackResult.ErrorMessage;
					InState->bPressHandled = CallbackResult.Data.IsValid()
						&& CallbackResult.Data->TryGetBoolField(TEXT("press_handled"), InState->bPressHandled)
						&& CallbackResult.Data->GetBoolField(TEXT("press_handled"));
					InState->bHasPressHandled = CallbackResult.Data.IsValid()
						&& CallbackResult.Data->HasTypedField<EJson::Boolean>(TEXT("press_handled"));
					InState->bHasReleaseHandled = CallbackResult.Data.IsValid()
						&& CallbackResult.Data->HasTypedField<EJson::Boolean>(TEXT("release_handled"));
					if (CallbackResult.Data.IsValid())
					{
						InState->PressHandler = DescribeHandler(*CallbackResult.Data, TEXT("press_handler"));
						InState->ReleaseHandler = DescribeHandler(*CallbackResult.Data, TEXT("release_handler"));
					}
					if (CallbackResult.Data.IsValid() && InState->bHasReleaseHandled)
					{
						InState->bReleaseHandled = CallbackResult.Data->GetBoolField(TEXT("release_handled"));
					}
				});
			State->bInsideExecute = false;

			Test->TestTrue(TEXT("a click answers after its release tick"), Result.bIsDeferred);
			return true;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FCortexEditorCommandHandler> Handler;
		TSharedRef<FClickTestState> State;
	};

	class FCortexAwaitDeferredAnswer340 : public IAutomationLatentCommand
	{
	public:
		FCortexAwaitDeferredAnswer340(FAutomationTestBase* InTest, TSharedRef<FClickTestState> InState)
			: Test(InTest)
			, State(MoveTemp(InState))
		{
		}

		virtual bool Update() override
		{
			if (State->bAnswered)
			{
				return true;
			}
			if (++State->ReplyFramesWaited > 180)
			{
				Test->AddError(TEXT("Timed out waiting for the deferred click reply"));
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FClickTestState> State;
	};

	class FCortexAssertClickListRow340 : public IAutomationLatentCommand
	{
	public:
		FCortexAssertClickListRow340(FAutomationTestBase* InTest, TSharedRef<FClickTestState> InState)
			: Test(InTest)
			, State(MoveTemp(InState))
		{
		}

		virtual bool Update() override
		{
			Test->TestTrue(TEXT("the click reply arrived"), State->bAnswered);
			Test->TestTrue(TEXT("the click reply succeeded"), State->bAnswerSuccess);
			Test->TestTrue(TEXT("the reply reports press_handled"), State->bHasPressHandled);
			Test->TestTrue(TEXT("the reply reports release_handled"), State->bHasReleaseHandled);
			Test->TestTrue(TEXT("the press was handled"), State->bPressHandled);
			Test->TestTrue(TEXT("the release was handled"), State->bReleaseHandled);
			for (const FString& Handled : { State->PressHandler, State->ReleaseHandler })
			{
				Test->TestTrue(FString::Printf(TEXT("the handler is the clicked row: '%s'"), *Handled),
					Handled.StartsWith(TEXT("STableRow")));
				Test->TestTrue(FString::Printf(TEXT("the handler carries the nearest widget name and class: '%s'"), *Handled),
					Handled.EndsWith(TEXT(" CortexClickList Object")));
			}
			Test->TestFalse(TEXT("the row selected after the command returned, not during it (release on a later tick)"),
				State->bSelectedDuringCall);
			Test->TestTrue(TEXT("the release selected the clicked row"), State->bSelected);
			if (State->ListView.IsValid())
			{
				Test->TestEqual(TEXT("exactly the clicked row is selected"), State->ListView->GetSelectedItems().Num(), 1);
			}

			if (State->Window.IsValid())
			{
				FSlateApplication::Get().DestroyWindowImmediately(State->Window.ToSharedRef());
				State->Window.Reset();
			}
			State->ListView.Reset();
			State->Items.Reset();
			return true;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FClickTestState> State;
	};

	/** get_viewport_info must describe the PIE viewport, and inject_mouse must accept its pixels. */
	class FCortexCheckPIEViewportReadback340 : public IAutomationLatentCommand
	{
	public:
		FCortexCheckPIEViewportReadback340(
			FAutomationTestBase* InTest,
			TSharedRef<FCortexEditorCommandHandler> InHandler)
			: Test(InTest)
			, Handler(MoveTemp(InHandler))
		{
		}

		virtual bool Update() override
		{
			FSceneViewport* Viewport = GetPIEViewport();
			const TSharedPtr<SWidget> ViewportWidget = GetPIEViewportWidget();
			if (Viewport == nullptr || !ViewportWidget.IsValid())
			{
				Test->AddError(TEXT("PIE has no viewport to read back"));
				return true;
			}
			const FGeometry ViewportGeometry = ViewportWidget->GetCachedGeometry();
			const FIntPoint ViewportSize = Viewport->GetSizeXY();
			if (ViewportSize.X <= 0 || ViewportSize.Y <= 0)
			{
				Test->AddError(TEXT("The PIE viewport has no pixel size"));
				return true;
			}

			// 1. Default target follows the running PIE session, like capture_screenshot auto.
			const FCortexCommandResult PIEResult = Handler->Execute(
				TEXT("get_viewport_info"), MakeShared<FJsonObject>());
			if (Test->TestTrue(TEXT("get_viewport_info succeeds during PIE"), PIEResult.bSuccess)
				&& Test->TestTrue(TEXT("get_viewport_info has data"), PIEResult.Data.IsValid()))
			{
				const TSharedPtr<FJsonObject>& Data = PIEResult.Data;
				Test->TestEqual(TEXT("the reported source is the PIE viewport"),
					Data->GetStringField(TEXT("source")), FString(TEXT("pie")));
				Test->TestTrue(TEXT("pie_active is reported"), Data->GetBoolField(TEXT("pie_active")));

				const TSharedPtr<FJsonObject>* Resolution = nullptr;
				if (Test->TestTrue(TEXT("resolution is reported"),
					Data->TryGetObjectField(TEXT("resolution"), Resolution) && Resolution != nullptr))
				{
					Test->TestEqual(TEXT("resolution x is the PIE viewport width"),
						static_cast<int32>((*Resolution)->GetNumberField(TEXT("x"))), ViewportSize.X);
					Test->TestEqual(TEXT("resolution y is the PIE viewport height"),
						static_cast<int32>((*Resolution)->GetNumberField(TEXT("y"))), ViewportSize.Y);
				}

				const TSharedPtr<FJsonObject>* Origin = nullptr;
				if (Test->TestTrue(TEXT("viewport_origin is reported"),
					Data->TryGetObjectField(TEXT("viewport_origin"), Origin) && Origin != nullptr))
				{
					const FVector2D ExpectedOrigin = ViewportGeometry.GetAbsolutePosition();
					Test->TestTrue(TEXT("viewport_origin is the client-area origin in screen space"),
						FMath::Abs((*Origin)->GetNumberField(TEXT("x")) - ExpectedOrigin.X) <= 1.0
						&& FMath::Abs((*Origin)->GetNumberField(TEXT("y")) - ExpectedOrigin.Y) <= 1.0);
				}

				Test->TestTrue(TEXT("the PIE camera is reported as available"),
					Data->GetBoolField(TEXT("camera_available")));

				UWorld* PIEWorld = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
				APlayerController* PlayerController = PIEWorld != nullptr ? PIEWorld->GetFirstPlayerController() : nullptr;
				APlayerCameraManager* CameraManager = PlayerController != nullptr ? PlayerController->PlayerCameraManager : nullptr;
				if (Test->TestTrue(TEXT("PIE has a player camera manager"), CameraManager != nullptr))
				{
					const TSharedPtr<FJsonObject>* CameraLocation = nullptr;
					const TSharedPtr<FJsonObject>* CameraRotation = nullptr;
					if (Test->TestTrue(TEXT("camera_location is reported"),
						Data->TryGetObjectField(TEXT("camera_location"), CameraLocation) && CameraLocation != nullptr)
						&& Test->TestTrue(TEXT("camera_rotation is reported"),
							Data->TryGetObjectField(TEXT("camera_rotation"), CameraRotation) && CameraRotation != nullptr))
					{
						const FVector ExpectedLocation = CameraManager->GetCameraLocation();
						const FRotator ExpectedRotation = CameraManager->GetCameraRotation();
						Test->TestTrue(TEXT("camera_location is the PIE player camera"),
							FVector::Distance(FVector(
								(*CameraLocation)->GetNumberField(TEXT("x")),
								(*CameraLocation)->GetNumberField(TEXT("y")),
								(*CameraLocation)->GetNumberField(TEXT("z"))), ExpectedLocation) <= 1.0);
						Test->TestTrue(TEXT("camera_rotation is the PIE player camera"),
							FMath::Abs((*CameraRotation)->GetNumberField(TEXT("pitch")) - ExpectedRotation.Pitch) <= 0.5
							&& FMath::Abs((*CameraRotation)->GetNumberField(TEXT("yaw")) - ExpectedRotation.Yaw) <= 0.5);
					}
				}
			}

			// 2. An explicit editor target still reads the level editor viewport while PIE runs.
			const TSharedPtr<FJsonObject> EditorParams = MakeShared<FJsonObject>();
			EditorParams->SetStringField(TEXT("target"), TEXT("editor"));
			const FCortexCommandResult EditorResult = Handler->Execute(TEXT("get_viewport_info"), EditorParams);
			if (Test->TestTrue(TEXT("get_viewport_info target=editor succeeds during PIE"), EditorResult.bSuccess)
				&& Test->TestTrue(TEXT("target=editor has data"), EditorResult.Data.IsValid()))
			{
				Test->TestEqual(TEXT("target=editor reports the editor source"),
					EditorResult.Data->GetStringField(TEXT("source")), FString(TEXT("editor")));
				Test->TestTrue(TEXT("target=editor still reports pie_active"),
					EditorResult.Data->GetBoolField(TEXT("pie_active")));
			}

			// 3. inject_mouse space=viewport maps a screenshot pixel to the screen point inject_mouse uses.
			const TSharedPtr<FJsonObject> MoveParams = MakeShared<FJsonObject>();
			MoveParams->SetStringField(TEXT("action"), TEXT("move"));
			MoveParams->SetStringField(TEXT("target"), TEXT("pie_window"));
			MoveParams->SetStringField(TEXT("space"), TEXT("viewport"));
			MoveParams->SetNumberField(TEXT("x"), ViewportSize.X * 0.5);
			MoveParams->SetNumberField(TEXT("y"), ViewportSize.Y * 0.5);
			const FCortexCommandResult MoveResult = Handler->Execute(TEXT("inject_mouse"), MoveParams);
			if (Test->TestTrue(TEXT("inject_mouse space=viewport succeeds"), MoveResult.bSuccess)
				&& Test->TestTrue(TEXT("the viewport-space move has data"), MoveResult.Data.IsValid()))
			{
				const FVector2D ExpectedScreen = ViewportGeometry.LocalToAbsolute(
					ViewportGeometry.GetLocalSize() * 0.5);
				Test->TestTrue(TEXT("the resolved screen x is the viewport center"),
					FMath::Abs(MoveResult.Data->GetNumberField(TEXT("x")) - ExpectedScreen.X) <= 1.0);
				Test->TestTrue(TEXT("the resolved screen y is the viewport center"),
					FMath::Abs(MoveResult.Data->GetNumberField(TEXT("y")) - ExpectedScreen.Y) <= 1.0);
				Test->TestEqual(TEXT("the requested viewport pixel x is echoed"),
					static_cast<int32>(MoveResult.Data->GetNumberField(TEXT("viewport_x"))), ViewportSize.X / 2);
				Test->TestTrue(TEXT("the move reports handled"),
					MoveResult.Data->HasTypedField<EJson::Boolean>(TEXT("handled")));
			}

			// 4. A public click without a deferred callback (the core.batch_query shape) is refused, not half-run.
			const TSharedPtr<FJsonObject> BatchClick = MakeShared<FJsonObject>();
			BatchClick->SetStringField(TEXT("action"), TEXT("click"));
			BatchClick->SetNumberField(TEXT("x"), ViewportGeometry.GetAbsolutePosition().X + 40.0);
			BatchClick->SetNumberField(TEXT("y"), ViewportGeometry.GetAbsolutePosition().Y + 40.0);
			const FCortexCommandResult BatchClickResult = Handler->Execute(TEXT("inject_mouse"), BatchClick);
			Test->TestFalse(TEXT("a callback-less click is refused"), BatchClickResult.bSuccess);
			Test->TestEqual(TEXT("the callback-less click refusal code"), BatchClickResult.ErrorCode,
				CortexErrorCodes::InvalidOperation);

			// 5. A pixel outside the viewport is refused instead of being clamped onto the window.
			const TSharedPtr<FJsonObject> OutsideParams = MakeShared<FJsonObject>();
			OutsideParams->SetStringField(TEXT("action"), TEXT("move"));
			OutsideParams->SetStringField(TEXT("space"), TEXT("viewport"));
			OutsideParams->SetNumberField(TEXT("x"), ViewportSize.X);
			OutsideParams->SetNumberField(TEXT("y"), 0.0);
			const FCortexCommandResult OutsideResult = Handler->Execute(TEXT("inject_mouse"), OutsideParams);
			Test->TestFalse(TEXT("a pixel outside the viewport is refused"), OutsideResult.bSuccess);
			Test->TestEqual(TEXT("the out-of-range refusal code"), OutsideResult.ErrorCode,
				CortexErrorCodes::InvalidField);
			return true;
		}

	private:
		FAutomationTestBase* Test;
		TSharedRef<FCortexEditorCommandHandler> Handler;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue340ClickListRowTest,
	"Cortex.Editor.PIEInput.ClickListRow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue340ClickListRowTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue340Test;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	const TSharedRef<FClickTestState> State = MakeShared<FClickTestState>();
	State->Handler = Handler;

	ADD_LATENT_AUTOMATION_COMMAND(FCortexStartNewWindowPIE340(this, Handler));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlaying340(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexCreateClickList340(this, State));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFrames340(4));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexClickListRow340(this, Handler, State));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexAwaitDeferredAnswer340(this, State));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFrames340(2));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexAssertClickListRow340(this, State));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexEndPIEIfRunning340());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStopped340(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue340PIEViewportReadbackTest,
	"Cortex.Editor.PIEInput.ViewportReadback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue340PIEViewportReadbackTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue340Test;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	ADD_LATENT_AUTOMATION_COMMAND(FCortexStartNewWindowPIE340(this, Handler));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEPlaying340(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexCheckPIEViewportReadback340(this, Handler));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexEndPIEIfRunning340());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitForPIEStopped340(this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue340ViewportInfoWithoutPIETest,
	"Cortex.Editor.ViewportInfo.PIETargetWithoutPIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue340ViewportInfoWithoutPIETest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (GEditor == nullptr || GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
	{
		AddInfo(TEXT("This test requires an editor with no PIE session; skipping"));
		return true;
	}
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	const TSharedPtr<FJsonObject> PIEParams = MakeShared<FJsonObject>();
	PIEParams->SetStringField(TEXT("target"), TEXT("pie"));
	const FCortexCommandResult PIEResult = Handler->Execute(TEXT("get_viewport_info"), PIEParams);
	TestFalse(TEXT("target=pie is refused without PIE"), PIEResult.bSuccess);
	TestEqual(TEXT("target=pie refusal code"), PIEResult.ErrorCode, CortexErrorCodes::PIENotActive);

	const TSharedPtr<FJsonObject> InvalidParams = MakeShared<FJsonObject>();
	InvalidParams->SetStringField(TEXT("target"), TEXT("game"));
	const FCortexCommandResult InvalidResult = Handler->Execute(TEXT("get_viewport_info"), InvalidParams);
	TestFalse(TEXT("an unknown target is refused"), InvalidResult.bSuccess);
	TestEqual(TEXT("an unknown target refusal code"), InvalidResult.ErrorCode, CortexErrorCodes::InvalidField);

	const FCortexCommandResult DefaultResult = Handler->Execute(
		TEXT("get_viewport_info"), MakeShared<FJsonObject>());
	TestTrue(TEXT("get_viewport_info succeeds without PIE"), DefaultResult.bSuccess);
	TestTrue(TEXT("the default target reports the editor source"),
		DefaultResult.Data.IsValid() && DefaultResult.Data->GetStringField(TEXT("source")) == TEXT("editor"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue340InjectMouseFieldValidationTest,
	"Cortex.Editor.PIEInput.InjectMouseFieldValidation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue340InjectMouseFieldValidationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	const auto ExpectInvalidField = [this, Handler](const TCHAR* Label, const TSharedPtr<FJsonObject>& Params)
	{
		const FCortexCommandResult Result = Handler->Execute(TEXT("inject_mouse"), Params);
		TestFalse(FString::Printf(TEXT("%s is refused"), Label), Result.bSuccess);
		TestEqual(FString::Printf(TEXT("%s refusal code"), Label), Result.ErrorCode,
			CortexErrorCodes::InvalidField);
	};

	TSharedPtr<FJsonObject> NegativeHold = MakeShared<FJsonObject>();
	NegativeHold->SetStringField(TEXT("action"), TEXT("click"));
	NegativeHold->SetNumberField(TEXT("hold_ms"), -1.0);
	ExpectInvalidField(TEXT("a negative hold_ms"), NegativeHold);

	TSharedPtr<FJsonObject> HugeHold = MakeShared<FJsonObject>();
	HugeHold->SetStringField(TEXT("action"), TEXT("click"));
	HugeHold->SetNumberField(TEXT("hold_ms"), 5000.0);
	ExpectInvalidField(TEXT("a hold_ms above the cap"), HugeHold);

	TSharedPtr<FJsonObject> MoveHold = MakeShared<FJsonObject>();
	MoveHold->SetStringField(TEXT("action"), TEXT("move"));
	MoveHold->SetNumberField(TEXT("hold_ms"), 30.0);
	ExpectInvalidField(TEXT("hold_ms on a move"), MoveHold);

	TSharedPtr<FJsonObject> BadSpace = MakeShared<FJsonObject>();
	BadSpace->SetStringField(TEXT("action"), TEXT("move"));
	BadSpace->SetStringField(TEXT("space"), TEXT("window"));
	ExpectInvalidField(TEXT("an unknown space"), BadSpace);

	TSharedPtr<FJsonObject> ViewportSpaceWithoutHold = MakeShared<FJsonObject>();
	ViewportSpaceWithoutHold->SetStringField(TEXT("action"), TEXT("click"));
	ViewportSpaceWithoutHold->SetStringField(TEXT("space"), TEXT("viewport"));
	ViewportSpaceWithoutHold->SetNumberField(TEXT("x"), 10.0);
	ViewportSpaceWithoutHold->SetNumberField(TEXT("y"), 10.0);
	const FCortexCommandResult NoPIEResult = Handler->Execute(TEXT("inject_mouse"), ViewportSpaceWithoutHold);
	TestFalse(TEXT("a viewport-space click without PIE is refused"), NoPIEResult.bSuccess);
	TestEqual(TEXT("the no-PIE viewport-space refusal code"), NoPIEResult.ErrorCode,
		CortexErrorCodes::PIENotActive);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
