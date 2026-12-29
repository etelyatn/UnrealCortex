#include "Misc/AutomationTest.h"
#include "CortexEditorCommandHandler.h"
#include "Editor.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformProcess.h"
#include "RenderingThread.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "Widgets/SViewport.h"
#include <atomic>

namespace CortexEditorIssue520Test
{
	/** Makes the current frame at least Seconds long, then completes on the next frame. */
	class FSlowFrameCommand : public IAutomationLatentCommand
	{
	public:
		explicit FSlowFrameCommand(const float InSeconds)
			: Seconds(InSeconds)
		{
		}

		virtual bool Update() override
		{
			if (bSlept)
			{
				return true;
			}
			FPlatformProcess::Sleep(Seconds);
			bSlept = true;
			return false;
		}

	private:
		float Seconds;
		bool bSlept = false;
	};

	class FWaitFramesCommand : public IAutomationLatentCommand
	{
	public:
		explicit FWaitFramesCommand(const int32 InFrames)
			: Frames(InFrames)
		{
		}

		virtual bool Update() override
		{
			return Frames-- <= 0;
		}

	private:
		int32 Frames;
	};

	struct FHoldState
	{
		FCortexEditorCommandHandler Handler;
		bool bStarted = false;
		bool bMouseReplied = false;
		bool bSequenceReplied = false;
	};

	/** Ends the test only once PIE is gone, so its deferred cleanup does not run into the next test. */
	class FWaitForPIEStopped : public IAutomationLatentCommand
	{
	public:
		explicit FWaitForPIEStopped(FAutomationTestBase* InTest)
			: Test(InTest)
		{
		}

		virtual bool Update() override
		{
			if (Limit == 0.0)
			{
				Limit = FPlatformTime::Seconds() + 15.0;
				return false;
			}
			if (GEditor == nullptr || GEditor->PlayWorld == nullptr)
			{
				return true;
			}
			if (FPlatformTime::Seconds() > Limit)
			{
				Test->AddError(TEXT("Timed out waiting for PIE to stop"));
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase* Test;
		double Limit = 0.0;
	};

	bool IsKeyDownInGame(const FKey& Key)
	{
		const UWorld* const World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
		const APlayerController* const Controller = World != nullptr ? World->GetFirstPlayerController() : nullptr;
		return Controller != nullptr && Controller->IsInputKeyDown(Key);
	}
}

// The render thread pins the window's game viewport while it draws it, and ending in-viewport PIE checks that
// nothing else holds that viewport. A draw still in flight at that check ended the editor (UnrealCortex#520).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue520PIEEndDrainsRenderingTest,
	"Cortex.Editor.PIE.EndWaitsForRenderThread",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorIssue520PIEEndDrainsRenderingTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(1.0f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this]()
	{
		if (GEditor == nullptr || GEditor->PlayWorld == nullptr)
		{
			AddError(TEXT("PIE did not start"));
			return true;
		}
		const TSharedRef<std::atomic<bool>> bRendered = MakeShared<std::atomic<bool>>(false);
		bool bRenderedAtEnd = false;
		const FDelegateHandle Handle = FWorldDelegates::OnPIEEnded.AddLambda([bRendered, &bRenderedAtEnd](UGameInstance*)
		{
			bRenderedAtEnd = bRendered->load();
		});
		ENQUEUE_RENDER_COMMAND(CortexIssue520SlowRenderCommand)([bRendered](FRHICommandListImmediate&)
		{
			FPlatformProcess::Sleep(0.5f);
			bRendered->store(true);
		});
		GEditor->EndPlayMap();
		FWorldDelegates::OnPIEEnded.Remove(Handle);
		TestTrue(TEXT("rendering queued before the end of PIE has finished when the session tears down"), bRenderedAtEnd);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(CortexEditorIssue520Test::FWaitForPIEStopped(this));
	return true;
}

// A hold is counted by a ticker whose next tick carries the length of the frame before the command. After a slow
// frame that alone was longer than the hold, so the release landed in the press's own frame (UnrealCortex#520).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue520SlowFrameKeepsHoldsTest,
	"Cortex.Editor.Input.PIE.SlowFrameKeepsHolds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorIssue520SlowFrameKeepsHoldsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexEditorIssue520Test;

	const TSharedRef<FHoldState> State = MakeShared<FHoldState>();

	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(1.0f));
	ADD_LATENT_AUTOMATION_COMMAND(FSlowFrameCommand(0.8f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		const TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
		Key->SetStringField(TEXT("key"), TEXT("K"));
		Key->SetStringField(TEXT("action"), TEXT("tap"));
		Key->SetNumberField(TEXT("duration_ms"), 500.0);
		const FCortexCommandResult KeyResult = State->Handler.Execute(TEXT("inject_key"), Key);
		TestTrue(FString::Printf(TEXT("the key tap is accepted: %s"), *KeyResult.ErrorMessage), KeyResult.bSuccess);

		const UWorld* const World = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
		UGameViewportClient* const Client = World != nullptr ? World->GetGameViewport() : nullptr;
		const TSharedPtr<SViewport> Viewport = Client != nullptr ? Client->GetGameViewportWidget() : nullptr;
		if (!Viewport.IsValid())
		{
			AddError(TEXT("PIE has no game viewport widget"));
			return true;
		}
		const FGeometry& Geometry = Viewport->GetCachedGeometry();
		const FVector2D Center = Geometry.LocalToAbsolute(Geometry.GetLocalSize() * 0.5);

		const TSharedPtr<FJsonObject> Click = MakeShared<FJsonObject>();
		Click->SetStringField(TEXT("action"), TEXT("click"));
		Click->SetStringField(TEXT("target"), TEXT("pie_window"));
		Click->SetNumberField(TEXT("x"), Center.X);
		Click->SetNumberField(TEXT("y"), Center.Y);
		Click->SetNumberField(TEXT("hold_ms"), 500.0);
		const FCortexCommandResult ClickResult = State->Handler.Execute(TEXT("inject_mouse"), Click,
			[State](FCortexCommandResult) { State->bMouseReplied = true; });
		TestTrue(FString::Printf(TEXT("the click is accepted: %s"), *ClickResult.ErrorMessage), ClickResult.bIsDeferred);

		const TSharedPtr<FJsonObject> Step = MakeShared<FJsonObject>();
		Step->SetStringField(TEXT("kind"), TEXT("key"));
		Step->SetNumberField(TEXT("at_ms"), 500.0);
		Step->SetStringField(TEXT("key"), TEXT("L"));
		Step->SetStringField(TEXT("action"), TEXT("tap"));
		const TSharedPtr<FJsonObject> Sequence = MakeShared<FJsonObject>();
		Sequence->SetArrayField(TEXT("steps"), { MakeShared<FJsonValueObject>(Step) });
		const FCortexCommandResult SequenceResult = State->Handler.Execute(TEXT("inject_input_sequence"), Sequence,
			[State](FCortexCommandResult) { State->bSequenceReplied = true; });
		TestTrue(FString::Printf(TEXT("the sequence is accepted: %s"), *SequenceResult.ErrorMessage), SequenceResult.bIsDeferred);

		State->bStarted = true;
		return true;
	}));
	// The next frame is the only one at which holds of any length are certainly still pending.
	ADD_LATENT_AUTOMATION_COMMAND(FWaitFramesCommand(1));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (State->bStarted)
		{
			TestTrue(TEXT("the tapped key is still held in the frame after a slow frame"), IsKeyDownInGame(EKeys::K));
			TestFalse(TEXT("the click is still held in the frame after a slow frame"), State->bMouseReplied);
			TestFalse(TEXT("the sequence step is still pending in the frame after a slow frame"), State->bSequenceReplied);
		}
		return true;
	}));
	// Holds count frame time, which lags the wall clock, so wait for the releases.
	const TSharedRef<double> ReleaseLimit = MakeShared<double>(0.0);
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State, ReleaseLimit]()
	{
		if (*ReleaseLimit == 0.0)
		{
			*ReleaseLimit = FPlatformTime::Seconds() + 15.0;
		}
		return !State->bStarted || (!IsKeyDownInGame(EKeys::K) && State->bMouseReplied && State->bSequenceReplied)
			|| FPlatformTime::Seconds() > *ReleaseLimit;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (State->bStarted)
		{
			TestFalse(TEXT("the tapped key is released after its duration"), IsKeyDownInGame(EKeys::K));
			TestTrue(TEXT("the click is released after its hold"), State->bMouseReplied);
			TestTrue(TEXT("the sequence completes after its step"), State->bSequenceReplied);
		}
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FWaitForPIEStopped(this));
	return true;
}
