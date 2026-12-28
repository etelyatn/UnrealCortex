#include "Misc/AutomationTest.h"
#include "CortexEditorCommandHandler.h"
#include "CortexEditorPIEState.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "Widgets/Input/SButton.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorTcpDisconnectTest,
	"Cortex.Editor.TcpDisconnect.CancelsInputTickers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorTcpDisconnectTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	// Create handler (which creates its own PIEState internally)
	FCortexEditorCommandHandler Handler;

	// Smoke test — verify OnTcpClientDisconnected() is callable and safe
	// even when PIE is not active. The actual cancel behaviour is covered by
	// Cortex.Editor.PIEState.CancelTokenInvalidatesOldToken.
	Handler.OnTcpClientDisconnected();

	// If we reach here without crashing, the wiring is correct.
	// Actual cancel-token behaviour is covered by CancelTokenInvalidatesOldToken.
	AddInfo(TEXT("Smoke test: OnTcpClientDisconnected with no active PIE session completed without crash"));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPendingInputReleaseTest,
	"Cortex.Editor.PIEState.PendingInputReleases",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorPendingInputReleaseTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<TArray<int32>> Released = MakeShared<TArray<int32>>();
	const auto AddRelease = [Released](FCortexEditorPIEState& PIEState, const FKey& Key, const int32 Number)
	{
		return PIEState.AddPendingInputRelease(Key, [Released, Number]() { Released->Add(Number); });
	};

	const TSharedRef<FCortexEditorPIEState> Playing = MakeShared<FCortexEditorPIEState>();
	Playing->SetState(ECortexPIEState::Playing);
	AddRelease(*Playing, EKeys::A, 1);
	const uint32 ForgottenId = AddRelease(*Playing, EKeys::B, 2);
	AddRelease(*Playing, EKeys::C, 3);
	AddRelease(*Playing, EKeys::C, 4);
	AddRelease(*Playing, EKeys::D, 5);
	AddRelease(*Playing, EKeys::Invalid, 6);
	Playing->ForgetPendingInputRelease(ForgottenId);
	Playing->CancelInputForClosedConnection();
	Playing->CancelInputForClosedConnection();
	TestTrue(TEXT("nothing is released inside the disconnect"), Released->IsEmpty());
	Playing->ForgetPendingInputReleasesOfKey(EKeys::D);

	const TSharedRef<FCortexEditorPIEState> TornDown = MakeShared<FCortexEditorPIEState>();
	TornDown->SetState(ECortexPIEState::Playing);
	AddRelease(*TornDown, EKeys::A, 7);
	TornDown->CancelInputForClosedConnection();
	TornDown->CancelAllInputTickers();

	const TSharedRef<FCortexEditorPIEState> TornDownByReply = MakeShared<FCortexEditorPIEState>();
	TornDownByReply->SetState(ECortexPIEState::Playing);
	AddRelease(*TornDownByReply, EKeys::A, 9);
	TornDownByReply->RegisterPendingInputCallback([State = &TornDownByReply.Get()](FCortexCommandResult)
	{
		State->CancelOwnedInputForScopedEnd();
	});
	TornDownByReply->CancelInputForClosedConnection();

	const TSharedRef<FCortexEditorPIEState> Ending = MakeShared<FCortexEditorPIEState>();
	Ending->SetState(ECortexPIEState::Playing);
	AddRelease(*Ending, EKeys::A, 8);
	Ending->CancelInputForClosedConnection();
	Ending->SetState(ECortexPIEState::Stopping);

	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.2f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Released, Playing, TornDown, TornDownByReply, Ending]()
	{
		Released->Sort();
		TestEqual(TEXT("each release runs once, but not a forgotten one or one of a session that ends"),
			*Released, TArray<int32>({ 1, 3, 4, 6 }));
		return true;
	}));
	return true;
}

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexEditorTcpDisconnectTest
{
	/** A button that fills the PIE viewport, and the answers of the cancelled commands. */
	struct FDisconnectTestState
	{
		TSharedPtr<FCortexEditorCommandHandler> Handler;
		TSharedPtr<SButton> Button;
		int32 Clicks = 0;
		TArray<FString> Answers;
	};

	UGameViewportClient* GetPIEViewportClient()
	{
		const UWorld* const World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
		return World != nullptr ? World->GetGameViewport() : nullptr;
	}

	bool IsKeyDownInGame(const FKey& Key)
	{
		const UWorld* const World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
		const APlayerController* const Controller = World != nullptr ? World->GetFirstPlayerController() : nullptr;
		return Controller != nullptr && Controller->IsInputKeyDown(Key);
	}

	/** Waits for a condition and fails the test when it does not come true. */
	class FCortexWaitFor : public IAutomationLatentCommand
	{
	public:
		FCortexWaitFor(FAutomationTestBase* const InTest, const FString& InWhat, TFunction<bool()> InCondition)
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
			if (FPlatformTime::Seconds() - StartTime > TimeoutSeconds)
			{
				Test->AddError(FString::Printf(TEXT("Timed out waiting until %s"), *What));
				return true;
			}
			return false;
		}

	private:
		static constexpr double TimeoutSeconds = 15.0;
		FAutomationTestBase* Test;
		FString What;
		TFunction<bool()> Condition;
		double StartTime = 0.0;
	};

	/** Moves over the button, because it clicks only while it is hovered, and clicks it for HoldMs. */
	void ClickButton(FAutomationTestBase& Test, const TSharedRef<FDisconnectTestState>& State, const double HoldMs)
	{
		const FGeometry& Geometry = State->Button->GetCachedGeometry();
		const FVector2D Center = Geometry.LocalToAbsolute(Geometry.GetLocalSize() * 0.5);
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("action"), TEXT("move"));
		Params->SetStringField(TEXT("target"), TEXT("pie_window"));
		Params->SetNumberField(TEXT("x"), Center.X);
		Params->SetNumberField(TEXT("y"), Center.Y);
		Test.TestTrue(TEXT("the move succeeds"), State->Handler->Execute(TEXT("inject_mouse"), Params).bSuccess);

		Params->SetStringField(TEXT("action"), TEXT("click"));
		Params->SetNumberField(TEXT("hold_ms"), HoldMs);
		// The state owns the handler, which owns the pending reply, so the reply must not own the state.
		const TWeakPtr<FDisconnectTestState> WeakState = State;
		const FCortexCommandResult Result = State->Handler->Execute(TEXT("inject_mouse"), Params,
			[WeakState](FCortexCommandResult Reply)
			{
				if (const TSharedPtr<FDisconnectTestState> Pinned = WeakState.Pin())
				{
					Pinned->Answers.Add(Reply.bSuccess ? FString(TEXT("success")) : Reply.ErrorCode);
				}
			});
		Test.TestTrue(TEXT("the click waits for its release"), Result.bIsDeferred);
	}

	TSharedPtr<FJsonObject> MakeKey(const TCHAR* const Key, const TCHAR* const Action)
	{
		const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("key"), Key);
		Params->SetStringField(TEXT("action"), Action);
		return Params;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorTcpDisconnectReleasesInputTest,
	"Cortex.Editor.TcpDisconnect.ReleasesHeldInput",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorTcpDisconnectReleasesInputTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorTcpDisconnectTest;

	const TSharedRef<FDisconnectTestState> State = MakeShared<FDisconnectTestState>();
	State->Handler = MakeShared<FCortexEditorCommandHandler>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("PIE plays"), []()
	{
		const UGameViewportClient* const Client = GetPIEViewportClient();
		return Client != nullptr && Client->GetGameViewportWidget().IsValid()
			&& GEditor->PlayWorld->HasBegunPlay() && GEditor->PlayWorld->GetFirstPlayerController() != nullptr;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		if (UGameViewportClient* const Client = GetPIEViewportClient())
		{
			const TWeakPtr<FDisconnectTestState> WeakState = State;
			SAssignNew(State->Button, SButton).OnClicked_Lambda([WeakState]()
			{
				if (const TSharedPtr<FDisconnectTestState> Pinned = WeakState.Pin())
				{
					++Pinned->Clicks;
				}
				return FReply::Handled();
			});
			Client->AddViewportWidgetContent(State->Button.ToSharedRef(), 100);
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the button has a size"), [State]()
	{
		return State->Button.IsValid() && State->Button->GetCachedGeometry().GetLocalSize().X > 1.0;
	}));
	// The hit-test grid learns the button only when the viewport is painted again.
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (!State->Button.IsValid())
		{
			return true;
		}
		ClickButton(*this, State, 2000.0);
		TestTrue(TEXT("the held click presses the button"), State->Button->IsPressed());
		State->Handler->OnTcpClientDisconnected();
		TestEqual(TEXT("the cancelled click is answered"), State->Answers, TArray<FString>({ TEXT("OperationCancelled") }));
		TestTrue(TEXT("the button is not released inside the disconnect"), State->Button->IsPressed());
		// A key event of the same button must not take the pointer's release away.
		const TSharedPtr<FJsonObject> KeyRelease = MakeKey(TEXT("LeftMouseButton"), TEXT("release"));
		KeyRelease->SetStringField(TEXT("focus"), TEXT("keep"));
		State->Handler->Execute(TEXT("inject_key"), KeyRelease);
		TestTrue(TEXT("the key event leaves the button pressed"), State->Button->IsPressed());
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the button is released"), [State]()
	{
		return State->Button.IsValid() && !State->Button->IsPressed();
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (!State->Button.IsValid())
		{
			return true;
		}
		TestFalse(TEXT("the button gives the mouse capture back"), State->Button->HasMouseCapture());
		TestEqual(TEXT("the release clicks the button under the pointer"), State->Clicks, 1);
		TestEqual(TEXT("the cancelled click is answered once"), State->Answers.Num(), 1);

		State->Clicks = 0;
		State->Answers.Reset();
		ClickButton(*this, State, 30.0);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the next click is answered"), [State]() { return State->Answers.Num() > 0; }));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestEqual(TEXT("the next click succeeds"), State->Answers, TArray<FString>({ TEXT("success") }));
		TestEqual(TEXT("the next click clicks the button once"), State->Clicks, 1);

		const TSharedPtr<FJsonObject> Tap = MakeKey(TEXT("K"), TEXT("tap"));
		Tap->SetNumberField(TEXT("duration_ms"), 60000.0);
		TestTrue(TEXT("the tap is accepted"), State->Handler->Execute(TEXT("inject_key"), Tap).bSuccess);

		const auto MakeStep = [](const TCHAR* const Action, const double AtMs)
		{
			const TSharedPtr<FJsonObject> Step = MakeKey(TEXT("L"), Action);
			Step->SetStringField(TEXT("kind"), TEXT("key"));
			Step->SetNumberField(TEXT("at_ms"), AtMs);
			return MakeShared<FJsonValueObject>(Step);
		};
		TArray<TSharedPtr<FJsonValue>> Steps;
		Steps.Add(MakeStep(TEXT("press"), 0.0));
		Steps.Add(MakeStep(TEXT("release"), 60000.0));
		const TSharedPtr<FJsonObject> Sequence = MakeShared<FJsonObject>();
		Sequence->SetArrayField(TEXT("steps"), Steps);
		TestTrue(TEXT("the sequence is accepted"),
			State->Handler->Execute(TEXT("inject_input_sequence"), Sequence, [](FCortexCommandResult) {}).bIsDeferred);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the game sees both keys"), []()
	{
		return IsKeyDownInGame(EKeys::K) && IsKeyDownInGame(EKeys::L);
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		State->Handler->OnTcpClientDisconnected();
		return true;
	}));
	// The waits hold the state, because the handler drops the releases when it is destroyed.
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the tapped key is up in the game"),
		[State]() { return !IsKeyDownInGame(EKeys::K); }));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the sequence's key is up in the game"),
		[State]() { return !IsKeyDownInGame(EKeys::L); }));

	// A press that arrives before the cancelled tap is released takes the key over.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		const TSharedPtr<FJsonObject> Tap = MakeKey(TEXT("K"), TEXT("tap"));
		Tap->SetNumberField(TEXT("duration_ms"), 60000.0);
		TestTrue(TEXT("the second tap is accepted"), State->Handler->Execute(TEXT("inject_key"), Tap).bSuccess);
		State->Handler->OnTcpClientDisconnected();
		TestTrue(TEXT("the hold is accepted"), State->Handler->Execute(TEXT("inject_key"), MakeKey(TEXT("K"), TEXT("press"))).bSuccess);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestTrue(TEXT("the newer hold survives the cancelled tap"), IsKeyDownInGame(EKeys::K));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("PIE has stopped"), []() { return GEditor->PlayWorld == nullptr; }));
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
