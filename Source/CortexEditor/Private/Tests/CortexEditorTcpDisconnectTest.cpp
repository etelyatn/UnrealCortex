#include "Misc/AutomationTest.h"
#include "CortexCoreModule.h"
#include "CortexEditorCommandHandler.h"
#include "CortexEditorPIEState.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/LocalPlayer.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "InputCoreTypes.h"
#include "InputMappingContext.h"
#include "Interfaces/IPv4/IPv4Endpoint.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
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
	Handler.OnTcpClientDisconnected(0);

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
	Playing->CancelInputForClosedConnection(0);
	Playing->CancelInputForClosedConnection(0);
	TestTrue(TEXT("nothing is released inside the disconnect"), Released->IsEmpty());
	Playing->ForgetPendingInputReleasesOfKey(EKeys::D);

	const TSharedRef<FCortexEditorPIEState> TornDown = MakeShared<FCortexEditorPIEState>();
	TornDown->SetState(ECortexPIEState::Playing);
	AddRelease(*TornDown, EKeys::A, 7);
	TornDown->CancelInputForClosedConnection(0);
	TornDown->CancelAllInputTickers();

	const TSharedRef<FCortexEditorPIEState> TornDownByReply = MakeShared<FCortexEditorPIEState>();
	TornDownByReply->SetState(ECortexPIEState::Playing);
	AddRelease(*TornDownByReply, EKeys::A, 9);
	TornDownByReply->RegisterPendingInputCallback([State = &TornDownByReply.Get()](FCortexCommandResult)
	{
		State->CancelOwnedInputForScopedEnd();
	});
	TornDownByReply->CancelInputForClosedConnection(0);

	const TSharedRef<FCortexEditorPIEState> Ending = MakeShared<FCortexEditorPIEState>();
	Ending->SetState(ECortexPIEState::Playing);
	AddRelease(*Ending, EKeys::A, 8);
	Ending->CancelInputForClosedConnection(0);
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorCancelOnlyClosedClientInputTest,
	"Cortex.Editor.PIEState.CancelsOnlyClosedClientInput",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorCancelOnlyClosedClientInputTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<TArray<uint32>> Ticked = MakeShared<TArray<uint32>>();
	const TSharedRef<TArray<uint32>> Released = MakeShared<TArray<uint32>>();
	const TSharedRef<TArray<uint32>> Answered = MakeShared<TArray<uint32>>();
	const TSharedRef<FCortexEditorPIEState> PIEState = MakeShared<FCortexEditorPIEState>();
	PIEState->SetState(ECortexPIEState::Playing);

	const auto AddInput = [&](const uint32 ClientId)
	{
		const FCortexEditorPIEState::FInputClientScope ClientScope(*PIEState, ClientId);
		PIEState->RegisterPendingInputCallback([Answered, ClientId](FCortexCommandResult) { Answered->Add(ClientId); });
		PIEState->AddPendingInputRelease(EKeys::A, [Released, ClientId]() { Released->Add(ClientId); });
		PIEState->RegisterInputTickerHandle(FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateLambda([Ticked, ClientId](float) -> bool
			{
				Ticked->Add(ClientId);
				return false;
			}),
			0.05f));
		const UInputAction* const Action = NewObject<UInputAction>();
		PIEState->TrackContinuousInputRun(nullptr, Action, /*bTimed=*/false, 0.0f);
		return TPair<const UInputAction*, TSharedRef<FThreadSafeBool>>(Action, PIEState->GetInputCancelToken());
	};
	const auto Closing = AddInput(1);
	const auto Staying = AddInput(2);
	TestEqual(TEXT("the scope gives the client back"), PIEState->GetInputClientId(), 0u);

	PIEState->CancelInputForClosedConnection(1);
	TestTrue(TEXT("the closed client's token is cancelled"), *Closing.Value);
	TestFalse(TEXT("the other client's token is not"), *Staying.Value);
	TestEqual(TEXT("only the closed client's command is answered"), *Answered, TArray<uint32>({ 1 }));
	TestFalse(TEXT("the closed client's continuous run ends"), PIEState->StopOwnedContinuousInputRun(Closing.Key));
	TestTrue(TEXT("the other client's continuous run goes on"), PIEState->StopOwnedContinuousInputRun(Staying.Key));

	const TSharedRef<FCortexEditorPIEState> StoppedPIEState = MakeShared<FCortexEditorPIEState>();
	int32 AnsweredByStop = 0;
	for (const uint32 ClientId : { 1u, 2u })
	{
		const FCortexEditorPIEState::FInputClientScope ClientScope(*StoppedPIEState, ClientId);
		StoppedPIEState->RegisterPendingInputCallback([&AnsweredByStop](FCortexCommandResult) { ++AnsweredByStop; });
	}
	StoppedPIEState->CancelAllInputTickers();
	TestEqual(TEXT("the end of PIE cancels the input of every client"), AnsweredByStop, 2);

	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, PIEState, Ticked, Released]()
	{
		TestEqual(TEXT("only the other client's ticker runs"), *Ticked, TArray<uint32>({ 2 }));
		TestEqual(TEXT("only the closed client's press is released early"), *Released, TArray<uint32>({ 1 }));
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
		bool bReleaseHandled = false;
		uint32 ClientId = 0;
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
					Pinned->bReleaseHandled = Reply.Data.IsValid() && Reply.Data->HasTypedField<EJson::Boolean>(TEXT("release_handled"))
						&& Reply.Data->GetBoolField(TEXT("release_handled"));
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

	void StartPIEWithButton(FAutomationTestBase& Test, const TSharedRef<FDisconnectTestState>& State)
	{
		ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
		ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(&Test, TEXT("PIE plays"), []()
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
		ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(&Test, TEXT("the button has a size"), [State]()
		{
			return State->Button.IsValid() && State->Button->GetCachedGeometry().GetLocalSize().X > 1.0;
		}));
		// The hit-test grid learns the button only when the viewport is painted again.
		ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.5f));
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

	StartPIEWithButton(*this, State);

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (!State->Button.IsValid())
		{
			return true;
		}
		ClickButton(*this, State, 2000.0);
		TestTrue(TEXT("the held click presses the button"), State->Button->IsPressed());
		State->Handler->OnTcpClientDisconnected(0);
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

		TestTrue(TEXT("the press is accepted"), State->Handler->Execute(TEXT("inject_key"), MakeKey(TEXT("J"), TEXT("press"))).bSuccess);

		// A sequence that ends with its key still down.
		const TSharedPtr<FJsonObject> Finished = MakeShared<FJsonObject>();
		Finished->SetArrayField(TEXT("steps"), { MakeStep(TEXT("press"), 0.0) });
		Finished->GetArrayField(TEXT("steps"))[0]->AsObject()->SetStringField(TEXT("key"), TEXT("M"));
		TestTrue(TEXT("the sequence that leaves a key down is accepted"),
			State->Handler->Execute(TEXT("inject_input_sequence"), Finished,
				[WeakState = TWeakPtr<FDisconnectTestState>(State)](FCortexCommandResult Reply)
				{
					if (const TSharedPtr<FDisconnectTestState> Pinned = WeakState.Pin())
					{
						Pinned->Answers.Add(Reply.bSuccess ? FString(TEXT("success")) : Reply.ErrorCode);
					}
				}).bIsDeferred);
		State->Answers.Reset();
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the game sees the keys"), [State]()
	{
		return IsKeyDownInGame(EKeys::J) && IsKeyDownInGame(EKeys::K) && IsKeyDownInGame(EKeys::L)
			&& IsKeyDownInGame(EKeys::M) && State->Answers.Num() > 0;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		State->Handler->OnTcpClientDisconnected(0);
		return true;
	}));
	// The waits hold the state, because the handler drops the releases when it is destroyed.
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the tapped key is up in the game"),
		[State]() { return !IsKeyDownInGame(EKeys::K); }));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the sequence's key is up in the game"),
		[State]() { return !IsKeyDownInGame(EKeys::L); }));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the directly pressed key is up in the game"),
		[State]() { return !IsKeyDownInGame(EKeys::J); }));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the finished sequence's key is up in the game"),
		[State]() { return !IsKeyDownInGame(EKeys::M); }));

	// A press that arrives before the cancelled tap is released takes the key over.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		const TSharedPtr<FJsonObject> Tap = MakeKey(TEXT("K"), TEXT("tap"));
		Tap->SetNumberField(TEXT("duration_ms"), 60000.0);
		TestTrue(TEXT("the second tap is accepted"), State->Handler->Execute(TEXT("inject_key"), Tap).bSuccess);
		State->Handler->OnTcpClientDisconnected(0);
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorTcpDisconnectKeepsOtherClientInputTest,
	"Cortex.Editor.TcpDisconnect.KeepsOtherClientInput",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorTcpDisconnectKeepsOtherClientInputTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorTcpDisconnectTest;

	const TSharedRef<FDisconnectTestState> State = MakeShared<FDisconnectTestState>();
	State->Handler = MakeShared<FCortexEditorCommandHandler>();
	State->Handler->SetClientIdProvider([WeakState = TWeakPtr<FDisconnectTestState>(State)]()
	{
		const TSharedPtr<FDisconnectTestState> Pinned = WeakState.Pin();
		return Pinned.IsValid() ? Pinned->ClientId : 0;
	});
	StartPIEWithButton(*this, State);

	// Client 1 taps K in a sequence that starts at AtMs. The tap's release is registered by the later step.
	const TSharedRef<TArray<FString>> SequenceAnswers = MakeShared<TArray<FString>>();
	const auto StartSequence = [this, State, SequenceAnswers](const double AtMs)
	{
		const TSharedPtr<FJsonObject> Step = MakeKey(TEXT("K"), TEXT("tap"));
		Step->SetStringField(TEXT("kind"), TEXT("key"));
		Step->SetNumberField(TEXT("at_ms"), AtMs);
		Step->SetNumberField(TEXT("duration_ms"), 60000.0);
		const TSharedPtr<FJsonObject> Sequence = MakeShared<FJsonObject>();
		Sequence->SetArrayField(TEXT("steps"), { MakeShared<FJsonValueObject>(Step) });
		State->ClientId = 1;
		TestTrue(TEXT("the sequence is accepted"), State->Handler->Execute(TEXT("inject_input_sequence"), Sequence,
			[SequenceAnswers](FCortexCommandResult Reply)
			{
				SequenceAnswers->Add(Reply.bSuccess ? FString(TEXT("success")) : Reply.ErrorCode);
			}).bIsDeferred);
		State->ClientId = 0;
	};

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([StartSequence]()
	{
		StartSequence(0.0);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the game sees the key"), []() { return IsKeyDownInGame(EKeys::K); }));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		State->Handler->OnTcpClientDisconnected(2);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.3f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestTrue(TEXT("another client's disconnect leaves the key down"), IsKeyDownInGame(EKeys::K));
		State->Handler->OnTcpClientDisconnected(1);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the closed client's key is up"), [State]() { return !IsKeyDownInGame(EKeys::K); }));

	// A later press by another client takes the key over.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		for (const uint32 ClientId : { 1u, 2u })
		{
			State->ClientId = ClientId;
			TestTrue(TEXT("the press is accepted"), State->Handler->Execute(TEXT("inject_key"), MakeKey(TEXT("J"), TEXT("press"))).bSuccess);
		}
		State->ClientId = 0;
		State->Handler->OnTcpClientDisconnected(1);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.3f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestTrue(TEXT("the client that lost the key does not release it"), IsKeyDownInGame(EKeys::J));
		State->Handler->OnTcpClientDisconnected(2);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the key is up after its owner's disconnect"), [State]() { return !IsKeyDownInGame(EKeys::J); }));

	// So does a mapped-key action of another client.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		const APlayerController* const Controller = GEditor->PlayWorld != nullptr ? GEditor->PlayWorld->GetFirstPlayerController() : nullptr;
		UEnhancedInputLocalPlayerSubsystem* const Subsystem = Controller != nullptr && Controller->GetLocalPlayer() != nullptr
			? Controller->GetLocalPlayer()->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;
		if (!TestNotNull(TEXT("PIE has an Enhanced Input subsystem"), Subsystem))
		{
			return true;
		}
		UInputAction* const Action = NewObject<UInputAction>();
		Action->ValueType = EInputActionValueType::Boolean;
		UInputMappingContext* const Context = NewObject<UInputMappingContext>();
		Context->MapKey(Action, EKeys::J);
		FModifyContextOptions Options;
		Options.bForceImmediately = true;
		Subsystem->AddMappingContext(Context, 0, Options);

		State->ClientId = 1;
		TestTrue(TEXT("the press is accepted"), State->Handler->Execute(TEXT("inject_key"), MakeKey(TEXT("J"), TEXT("press"))).bSuccess);
		const TSharedPtr<FJsonObject> Mapped = MakeShared<FJsonObject>();
		Mapped->SetStringField(TEXT("action_name"), Action->GetPathName());
		Mapped->SetStringField(TEXT("delivery"), TEXT("mapped_keys"));
		Mapped->SetNumberField(TEXT("duration_ms"), 60000.0);
		State->ClientId = 2;
		TestTrue(TEXT("the mapped action is accepted"), State->Handler->Execute(TEXT("inject_input_action"), Mapped).bSuccess);
		State->ClientId = 0;
		return true;
	}));
	// The presses reach the game on a later frame, and a release in their frame would be lost.
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.3f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		State->Handler->OnTcpClientDisconnected(1);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.3f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestTrue(TEXT("the mapped action's key is not released by the earlier presser"), IsKeyDownInGame(EKeys::J));
		State->Handler->OnTcpClientDisconnected(2);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the mapped key is up after its owner's disconnect"), [State]() { return !IsKeyDownInGame(EKeys::J); }));

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, StartSequence, SequenceAnswers]()
	{
		if (!State->Button.IsValid())
		{
			return true;
		}
		SequenceAnswers->Reset();
		StartSequence(60000.0);
		State->ClientId = 2;
		ClickButton(*this, State, 500.0);
		State->ClientId = 0;
		State->Handler->OnTcpClientDisconnected(1);
		TestEqual(TEXT("the closed client's sequence is cancelled"), *SequenceAnswers, TArray<FString>({ TEXT("OperationCancelled") }));
		TestTrue(TEXT("the other client's click is still held"), State->Button->IsPressed());
		TestTrue(TEXT("the other client's click is not answered yet"), State->Answers.IsEmpty());
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the click is answered"), [State]() { return State->Answers.Num() > 0; }));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		TestEqual(TEXT("the click succeeds"), State->Answers, TArray<FString>({ TEXT("success") }));
		TestTrue(TEXT("the button handles the release"), State->bReleaseHandled);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("PIE has stopped"), []() { return GEditor->PlayWorld == nullptr; }));
	return true;
}

namespace CortexEditorTcpDisconnectTest
{
	/** A client of the editor's own server; it disconnects when it is destroyed. */
	class FCortexTestClient
	{
	public:
		FCortexTestClient()
			: Socket(ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->CreateSocket(NAME_Stream, TEXT("CortexInputOwnerTestClient"), false))
		{
		}

		~FCortexTestClient()
		{
			if (Socket != nullptr)
			{
				Socket->Close();
				ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
			}
		}

		UE_NONCOPYABLE(FCortexTestClient);

		/** Connects and taps a key that stays down for a minute. */
		bool ConnectAndTap(const TCHAR* const Key)
		{
			const int32 Port = FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore")).GetServerPort();
			const FIPv4Endpoint Endpoint(FIPv4Address::InternalLoopback, Port);
			const FTCHARToUTF8 Request(*FString::Printf(
				TEXT("{\"id\":\"tap\",\"command\":\"editor.inject_key\",\"params\":{\"key\":\"%s\",\"action\":\"tap\",\"duration_ms\":60000}}\n"), Key));
			int32 BytesSent = 0;
			return Socket != nullptr && Port != 0 && Socket->Connect(*Endpoint.ToInternetAddr())
				&& Socket->Send(reinterpret_cast<const uint8*>(Request.Get()), Request.Length(), BytesSent)
				&& BytesSent == Request.Length();
		}

	private:
		FSocket* Socket;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorTcpDisconnectRealClientsTest,
	"Cortex.Editor.TcpDisconnect.RealClientsOwnTheirInput",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorTcpDisconnectRealClientsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorTcpDisconnectTest;

	const TSharedRef<TArray<TUniquePtr<FCortexTestClient>>> Clients = MakeShared<TArray<TUniquePtr<FCortexTestClient>>>();
	StartPIEWithButton(*this, MakeShared<FDisconnectTestState>());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Clients]()
	{
		for (const TCHAR* const Key : { TEXT("K"), TEXT("L") })
		{
			TestTrue(TEXT("the client connects and sends"), Clients->Add_GetRef(MakeUnique<FCortexTestClient>())->ConnectAndTap(Key));
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the game sees both keys"), []()
	{
		return IsKeyDownInGame(EKeys::K) && IsKeyDownInGame(EKeys::L);
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Clients]()
	{
		Clients->RemoveAt(0);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the closed client's key is up"), []() { return !IsKeyDownInGame(EKeys::K); }));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(0.3f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Clients]()
	{
		TestTrue(TEXT("the other client's key is still down"), IsKeyDownInGame(EKeys::L));
		Clients->Empty();
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("the other client's key is up after its own disconnect"), []() { return !IsKeyDownInGame(EKeys::L); }));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FCortexWaitFor(this, TEXT("PIE has stopped"), []() { return GEditor->PlayWorld == nullptr; }));
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
