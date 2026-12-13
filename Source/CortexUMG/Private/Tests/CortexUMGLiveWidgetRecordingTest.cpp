// umg.record_live_widgets: samples the live-widget readback every frame for a bounded window (or until a
// condition) and returns the timestamped transitions. The fixtures are the test-only native UserWidget of
// CortexUMGLiveWidgetTestTypes.h.

#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "CortexCommandRouter.h"
#include "CortexEngineCompat.h"
#include "CortexTypes.h"
#include "CortexUMGCommandHandler.h"
#include "CortexUMGLiveWidgetTestTypes.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/TextBlock.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Widgets/SWidget.h"

namespace
{
	constexpr double RecPIEWaitSeconds = 15.0;
	constexpr double RecResultWaitSeconds = 10.0;
	const TCHAR* const RecTitleTextPath = TEXT("[0].widgets.Title.text");

	struct FRecState
	{
		TWeakObjectPtr<UUserWidget> Widget;
		TSharedPtr<SWidget> SlateHold;
		bool bDone = false;
		FCortexCommandResult Result;
		FCortexCommandResult Immediate;
		int32 FramesSinceStart = 0;
		double WaitStart = 0.0;
	};

	FCortexCommandRouter RecRouter()
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("umg"), TEXT("Cortex UMG"), TEXT("1.0.1"), MakeShared<FCortexUMGCommandHandler>());
		return Router;
	}

	UWorld* RecPlayWorld()
	{
		return GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
	}

	TSharedPtr<FJsonObject> RecParams(const double Duration)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("widget_class"), TEXT("CortexUMGLiveWidgetTestWidget"));
		Params->SetNumberField(TEXT("duration"), Duration);
		return Params;
	}

	void RecSetPaths(const TSharedPtr<FJsonObject>& Params, const TCHAR* Path)
	{
		TArray<TSharedPtr<FJsonValue>> Paths;
		Paths.Add(MakeShared<FJsonValueString>(Path));
		Params->SetArrayField(TEXT("paths"), Paths);
	}

	/** Starts a recording whose deferred answer lands in State. */
	void RecStart(const TSharedRef<FRecState>& State, const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCommandRouter Router = RecRouter();
		State->Immediate = Router.Execute(TEXT("umg.record_live_widgets"), Params, [State](FCortexCommandResult Result)
		{
			State->Result = MoveTemp(Result);
			State->bDone = true;
		});
		if (!State->Immediate.bIsDeferred)
		{
			State->Result = State->Immediate;
			State->bDone = true;
		}
	}

	void RecSpawnWidget(FAutomationTestBase& Test, FRecState& State)
	{
		UWorld* World = RecPlayWorld();
		UUserWidget* Widget = World != nullptr
			? CreateWidget<UUserWidget>(World, TSubclassOf<UUserWidget>(UCortexUMGLiveWidgetTestWidget::StaticClass()))
			: nullptr;
		if (!Test.TestNotNull(TEXT("fixture widget created in the PIE world"), Widget))
		{
			return;
		}
		State.Widget = Widget;
		Widget->AddToViewport();
		State.SlateHold = Widget->TakeWidget();
	}

	void RecSetTitle(FRecState& State, const TCHAR* Text)
	{
		if (UUserWidget* Widget = State.Widget.Get())
		{
			if (UTextBlock* Title = Cast<UTextBlock>(Widget->WidgetTree->FindWidget(TEXT("Title"))))
			{
				Title->SetText(FText::FromString(Text));
			}
		}
	}

	void RecCleanup(FRecState& State)
	{
		if (UUserWidget* Widget = State.Widget.Get())
		{
			Widget->RemoveFromParent();
		}
		State.SlateHold.Reset();
		State.Widget.Reset();
	}

	TFunction<bool()> RecWaitForPIEPlaying(FAutomationTestBase* Test)
	{
		TSharedRef<double> StartTime = MakeShared<double>(0.0);
		return [Test, StartTime]()
		{
			if (*StartTime == 0.0)
			{
				*StartTime = FPlatformTime::Seconds();
			}
			const UWorld* PlayWorld = RecPlayWorld();
			if (PlayWorld != nullptr && PlayWorld->HasBegunPlay() && PlayWorld->GetFirstPlayerController() != nullptr)
			{
				return true;
			}
			if (FPlatformTime::Seconds() - *StartTime > RecPIEWaitSeconds)
			{
				Test->AddError(TEXT("Timed out waiting for PIE to begin play"));
				return true;
			}
			return false;
		};
	}

	TFunction<bool()> RecWaitForPIEStopped(FAutomationTestBase* Test)
	{
		TSharedRef<double> StartTime = MakeShared<double>(0.0);
		return [Test, StartTime]()
		{
			if (*StartTime == 0.0)
			{
				*StartTime = FPlatformTime::Seconds();
			}
			if (RecPlayWorld() == nullptr)
			{
				return true;
			}
			if (FPlatformTime::Seconds() - *StartTime > RecPIEWaitSeconds)
			{
				Test->AddError(TEXT("Timed out waiting for PIE to stop"));
				return true;
			}
			return false;
		};
	}

	/** True once the deferred answer arrived (or the wait timed out, which fails the test). */
	TFunction<bool()> RecWaitForResult(FAutomationTestBase* Test, TSharedRef<FRecState> State)
	{
		return [Test, State]()
		{
			if (State->bDone)
			{
				return true;
			}
			if (State->WaitStart == 0.0)
			{
				State->WaitStart = FPlatformTime::Seconds();
			}
			if (FPlatformTime::Seconds() - State->WaitStart > RecResultWaitSeconds)
			{
				Test->AddError(TEXT("Timed out waiting for the deferred umg.record_live_widgets answer"));
				return true;
			}
			return false;
		};
	}

	/** Start PIE, run Setup (spawn + start), Mutate (every frame until it returns true), wait for the answer, end PIE. */
	void RecRunInPIE(
		FAutomationTestBase* Test,
		TSharedRef<FRecState> State,
		TFunction<void(FAutomationTestBase&, const TSharedRef<FRecState>&)> Setup,
		TFunction<bool(FAutomationTestBase&, const TSharedRef<FRecState>&)> Mutate,
		TFunction<void(FAutomationTestBase&, const TSharedRef<FRecState>&)> Check)
	{
		ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(RecWaitForPIEPlaying(Test)));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Test, State, Setup]()
		{
			Setup(*Test, State);
			return true;
		}));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Test, State, Mutate]()
		{
			return State->bDone || Mutate(*Test, State);
		}));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(RecWaitForResult(Test, State)));
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Test, State, Check]()
		{
			Check(*Test, State);
			RecCleanup(*State);
			return true;
		}));
		ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(RecWaitForPIEStopped(Test)));
	}

	bool RecExpectSuccess(FAutomationTestBase& Test, const FCortexCommandResult& Result)
	{
		const bool bOk = Result.bSuccess && Result.Data.IsValid();
		Test.TestTrue(FString::Printf(TEXT("recording succeeds (%s: %s)"), *Result.ErrorCode, *Result.ErrorMessage), bOk);
		return bOk;
	}

	TArray<TSharedPtr<FJsonValue>> RecTransitions(const FCortexCommandResult& Result)
	{
		const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
		if (Result.Data.IsValid() && Result.Data->TryGetArrayField(TEXT("transitions"), Array) && Array != nullptr)
		{
			return *Array;
		}
		return {};
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGRecordLiveWidgetsTransitionsTest,
	"Cortex.UMG.RecordLiveWidgets.RecordsTransitions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGRecordLiveWidgetsTransitionsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RecRunInPIE(
		this,
		MakeShared<FRecState>(),
		[](FAutomationTestBase& Test, const TSharedRef<FRecState>& State)
		{
			RecSpawnWidget(Test, *State);
			TSharedPtr<FJsonObject> Params = RecParams(0.6);
			RecSetPaths(Params, RecTitleTextPath);
			RecStart(State, Params);
			Test.TestTrue(TEXT("the recording is deferred"), State->Immediate.bIsDeferred);
		},
		[](FAutomationTestBase&, const TSharedRef<FRecState>& State)
		{
			// Change the text a few frames into the window.
			if (++State->FramesSinceStart < 4)
			{
				return false;
			}
			RecSetTitle(*State, TEXT("Changed"));
			return true;
		},
		[](FAutomationTestBase& Test, const TSharedRef<FRecState>& State)
		{
			if (!RecExpectSuccess(Test, State->Result))
			{
				return;
			}
			FString StoppedBy;
			State->Result.Data->TryGetStringField(TEXT("stopped_by"), StoppedBy);
			Test.TestEqual(TEXT("the window ended the recording"), StoppedBy, FString(TEXT("duration")));
			double Samples = 0.0;
			State->Result.Data->TryGetNumberField(TEXT("sample_count"), Samples);
			Test.TestTrue(TEXT("sampled across frames, not once"), Samples >= 3.0);

			const TSharedPtr<FJsonObject>* Initial = nullptr;
			if (Test.TestTrue(TEXT("initial values are reported"), State->Result.Data->TryGetObjectField(TEXT("initial"), Initial) && Initial != nullptr))
			{
				FString Text;
				(*Initial)->TryGetStringField(RecTitleTextPath, Text);
				Test.TestEqual(TEXT("initial text"), Text, FString(TEXT("Hello")));
				bool bOnlyPrefixed = true;
				for (const auto& Pair : (*Initial)->Values)
				{
					bOnlyPrefixed &= CortexEngineCompat::JsonKeyToString(Pair.Key).StartsWith(RecTitleTextPath);
				}
				Test.TestTrue(TEXT("paths filter drops leaves outside the prefix (geometry, properties)"), bOnlyPrefixed);
			}

			const TArray<TSharedPtr<FJsonValue>> Transitions = RecTransitions(State->Result);
			if (Test.TestEqual(TEXT("one transition recorded"), Transitions.Num(), 1))
			{
				const TSharedPtr<FJsonObject> Transition = Transitions[0]->AsObject();
				FString Path, From, To;
				Transition->TryGetStringField(TEXT("path"), Path);
				Transition->TryGetStringField(TEXT("from"), From);
				Transition->TryGetStringField(TEXT("to"), To);
				Test.TestEqual(TEXT("transition path"), Path, FString(RecTitleTextPath));
				Test.TestEqual(TEXT("transition from"), From, FString(TEXT("Hello")));
				Test.TestEqual(TEXT("transition to"), To, FString(TEXT("Changed")));
				double Time = -1.0;
				double Frame = -1.0;
				Test.TestTrue(TEXT("transition time"), Transition->TryGetNumberField(TEXT("time"), Time) && Time > 0.0);
				Test.TestTrue(TEXT("transition frame"), Transition->TryGetNumberField(TEXT("frame"), Frame) && Frame >= 1.0);
			}
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGRecordLiveWidgetsUntilTest,
	"Cortex.UMG.RecordLiveWidgets.UntilConditionStopsEarly",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGRecordLiveWidgetsUntilTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RecRunInPIE(
		this,
		MakeShared<FRecState>(),
		[](FAutomationTestBase& Test, const TSharedRef<FRecState>& State)
		{
			RecSpawnWidget(Test, *State);
			TSharedPtr<FJsonObject> Params = RecParams(30.0);
			RecSetPaths(Params, RecTitleTextPath);
			TSharedPtr<FJsonObject> Until = MakeShared<FJsonObject>();
			Until->SetStringField(TEXT("path"), RecTitleTextPath);
			Until->SetStringField(TEXT("value"), TEXT("Done"));
			Params->SetObjectField(TEXT("until"), Until);
			RecStart(State, Params);
		},
		[](FAutomationTestBase&, const TSharedRef<FRecState>& State)
		{
			if (++State->FramesSinceStart < 4)
			{
				return false;
			}
			RecSetTitle(*State, TEXT("Done"));
			return true;
		},
		[](FAutomationTestBase& Test, const TSharedRef<FRecState>& State)
		{
			if (!RecExpectSuccess(Test, State->Result))
			{
				return;
			}
			FString StoppedBy;
			State->Result.Data->TryGetStringField(TEXT("stopped_by"), StoppedBy);
			Test.TestEqual(TEXT("the condition ended the recording"), StoppedBy, FString(TEXT("condition")));
			double Elapsed = 100.0;
			State->Result.Data->TryGetNumberField(TEXT("elapsed_seconds"), Elapsed);
			Test.TestTrue(TEXT("stopped well before the 30 s window"), Elapsed < 10.0);
			const TArray<TSharedPtr<FJsonValue>> Transitions = RecTransitions(State->Result);
			Test.TestEqual(TEXT("the transition that met the condition is included"), Transitions.Num(), 1);
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGRecordLiveWidgetsPIEEndedTest,
	"Cortex.UMG.RecordLiveWidgets.PIEEndAnswersWithPartialRecording",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGRecordLiveWidgetsPIEEndedTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	TSharedRef<FRecState> State = MakeShared<FRecState>();
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(RecWaitForPIEPlaying(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		RecSpawnWidget(*this, *State);
		RecStart(State, RecParams(30.0));
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		// Let a few samples land before PIE ends.
		return ++State->FramesSinceStart >= 4;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([State]()
	{
		RecCleanup(*State);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(RecWaitForPIEStopped(this)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(RecWaitForResult(this, State)));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		if (RecExpectSuccess(*this, State->Result))
		{
			FString StoppedBy;
			State->Result.Data->TryGetStringField(TEXT("stopped_by"), StoppedBy);
			TestEqual(TEXT("PIE ending is reported, not an error"), StoppedBy, FString(TEXT("pie_ended")));
			double Samples = 0.0;
			State->Result.Data->TryGetNumberField(TEXT("sample_count"), Samples);
			TestTrue(TEXT("samples taken before PIE ended are kept"), Samples >= 1.0);
		}
		return true;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGRecordLiveWidgetsValidationTest,
	"Cortex.UMG.RecordLiveWidgets.Validation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGRecordLiveWidgetsValidationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexCommandRouter Router = RecRouter();
	auto Run = [&Router](const TSharedPtr<FJsonObject>& Params)
	{
		return Router.Execute(TEXT("umg.record_live_widgets"), Params);
	};

	TSharedPtr<FJsonObject> NoDuration = MakeShared<FJsonObject>();
	NoDuration->SetStringField(TEXT("widget_class"), TEXT("CortexUMGLiveWidgetTestWidget"));
	FCortexCommandResult Result = Run(NoDuration);
	TestEqual(TEXT("duration is required"), Result.ErrorCode, CortexErrorCodes::InvalidField);

	for (const double Bad : {0.0, -1.0, 61.0})
	{
		Result = Run(RecParams(Bad));
		TestEqual(FString::Printf(TEXT("duration %g refused"), Bad), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	TSharedPtr<FJsonObject> BadUntil = RecParams(1.0);
	TSharedPtr<FJsonObject> UntilNoValue = MakeShared<FJsonObject>();
	UntilNoValue->SetStringField(TEXT("path"), RecTitleTextPath);
	BadUntil->SetObjectField(TEXT("until"), UntilNoValue);
	Result = Run(BadUntil);
	TestEqual(TEXT("until needs path and value"), Result.ErrorCode, CortexErrorCodes::InvalidField);

	// An until leaf the paths filter drops can never be observed, so the combination is refused, not run silently.
	TSharedPtr<FJsonObject> UntilOutsidePaths = RecParams(1.0);
	RecSetPaths(UntilOutsidePaths, TEXT("[0].geometry"));
	TSharedPtr<FJsonObject> OutsideUntil = MakeShared<FJsonObject>();
	OutsideUntil->SetStringField(TEXT("path"), RecTitleTextPath);
	OutsideUntil->SetStringField(TEXT("value"), TEXT("Done"));
	UntilOutsidePaths->SetObjectField(TEXT("until"), OutsideUntil);
	Result = Run(UntilOutsidePaths);
	TestEqual(TEXT("until.path must fall under a paths prefix"), Result.ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> BadPaths = RecParams(1.0);
	TArray<TSharedPtr<FJsonValue>> Paths;
	Paths.Add(MakeShared<FJsonValueNumber>(3));
	BadPaths->SetArrayField(TEXT("paths"), Paths);
	Result = Run(BadPaths);
	TestEqual(TEXT("paths must be strings"), Result.ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> BadMax = RecParams(1.0);
	BadMax->SetNumberField(TEXT("max_transitions"), 0);
	Result = Run(BadMax);
	TestEqual(TEXT("max_transitions must be >= 1"), Result.ErrorCode, CortexErrorCodes::InvalidField);

	if (RecPlayWorld() == nullptr)
	{
		Result = Run(RecParams(1.0));
		TestEqual(TEXT("recording outside PIE"), Result.ErrorCode, CortexErrorCodes::PIENotActive);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexUMGRecordLiveWidgetsNeedsDeferredTest,
	"Cortex.UMG.RecordLiveWidgets.RequiresDeferredContext",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexUMGRecordLiveWidgetsNeedsDeferredTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	RecRunInPIE(
		this,
		MakeShared<FRecState>(),
		[](FAutomationTestBase& Test, const TSharedRef<FRecState>& State)
		{
			FCortexCommandRouter Router = RecRouter();
			State->Immediate = Router.Execute(TEXT("umg.record_live_widgets"), RecParams(1.0));
			Test.TestFalse(TEXT("no deferred context is refused, not silently run"), State->Immediate.bSuccess);
			Test.TestEqual(TEXT("refusal code"), State->Immediate.ErrorCode, CortexErrorCodes::InvalidOperation);
			State->bDone = true;
		},
		[](FAutomationTestBase&, const TSharedRef<FRecState>&) { return true; },
		[](FAutomationTestBase&, const TSharedRef<FRecState>&) {});
	return true;
}
