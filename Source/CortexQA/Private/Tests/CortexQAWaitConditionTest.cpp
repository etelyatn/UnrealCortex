#include "Misc/AutomationTest.h"

#include "Blueprint/UserWidget.h"
#include "Components/TextBlock.h"
#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "CortexQACommandHandler.h"
#include "CortexQAModule.h"
#include "CortexSerializer.h"
#include "CortexQAWidgetTestTypes.h"
#include "CortexTypes.h"
#include "Editor.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Modules/ModuleManager.h"
#include "UObject/UObjectIterator.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace CortexQAWaitTest
{
	constexpr double PIEWaitSeconds = 15.0;

	/** One qa.wait_for in flight: the answer arrives from the core ticker on a later frame. */
	struct FWait
	{
		FCortexCommandResult Immediate;
		TOptional<FCortexCommandResult> Final;

		/** The answer, or the synchronous refusal. */
		const FCortexCommandResult& Get() const
		{
			return Immediate.bIsDeferred ? Final.GetValue() : Immediate;
		}

		bool IsDone() const
		{
			return !Immediate.bIsDeferred || Final.IsSet();
		}

		bool Met() const
		{
			const FCortexCommandResult& Result = Get();
			return Result.bSuccess && Result.Data.IsValid() && Result.Data->GetBoolField(TEXT("condition_met"));
		}
	};

	TSharedRef<FWait> StartWait(const TSharedRef<FJsonObject>& Params)
	{
		TSharedRef<FWait> Wait = MakeShared<FWait>();
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("qa"), TEXT("Cortex QA"), TEXT("1.0.1"), MakeShared<FCortexQACommandHandler>());
		Wait->Immediate = Router.Execute(TEXT("qa.wait_for"), Params, [Wait](FCortexCommandResult Result)
		{
			Wait->Final = MoveTemp(Result);
		});
		return Wait;
	}

	TSharedRef<FJsonObject> Condition(const TCHAR* Type, double TimeoutSeconds = 5.0)
	{
		TSharedRef<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("type"), Type);
		Params->SetNumberField(TEXT("timeout"), TimeoutSeconds);
		return Params;
	}

	double LatestLogCursor()
	{
		TSharedRef<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetBoolField(TEXT("count_only"), true);
		Params->SetNumberField(TEXT("since_seconds"), -1);
		const FCortexCommandResult Result = FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
			.GetCommandRouter()
			.Execute(TEXT("editor.get_recent_logs"), Params);
		return Result.bSuccess ? Result.Data->GetNumberField(TEXT("latest_cursor")) : -1.0;
	}

	UWorld* PlayWorld()
	{
		return GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
	}

	/** Runs Work once, and not at all when PIE never started (BeginPIE has already failed the test). */
	void Then(TFunction<void()> Work)
	{
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Work = MoveTemp(Work)]()
		{
			if (PlayWorld() != nullptr && PlayWorld()->GetFirstPlayerController() != nullptr)
			{
				Work();
			}
			return true;
		}));
	}

	/** Starts a wait, lets Work run on a later frame, then checks the answer. */
	void Expect(
		FAutomationTestBase* Test,
		TFunction<TSharedRef<FJsonObject>()> MakeParams,
		TFunction<void()> Work,
		TFunction<void(const FWait&)> Check)
	{
		TSharedRef<TSharedPtr<FWait>> Holder = MakeShared<TSharedPtr<FWait>>();
		Then([Holder, MakeParams = MoveTemp(MakeParams)]() { *Holder = StartWait(MakeParams()); });
		if (Work)
		{
			ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(0.3f));
			Then(MoveTemp(Work));
		}
		TSharedRef<double> Start = MakeShared<double>(0.0);
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Test, Holder, Start, Check = MoveTemp(Check)]()
		{
			if (*Start == 0.0)
			{
				*Start = FPlatformTime::Seconds();
			}
			if (!Holder->IsValid())
			{
				return true;
			}
			if (!(*Holder)->IsDone())
			{
				if (FPlatformTime::Seconds() - *Start < PIEWaitSeconds)
				{
					return false;
				}
				Test->AddError(TEXT("qa.wait_for did not answer"));
				return true;
			}
			Check(**Holder);
			return true;
		}));
	}

	void BeginPIE(FAutomationTestBase* Test)
	{
		ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
		const TSharedRef<double> Start = MakeShared<double>(0.0);
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([Test, Start]()
		{
			if (*Start == 0.0)
			{
				*Start = FPlatformTime::Seconds();
			}
			UWorld* World = PlayWorld();
			if (World != nullptr && World->HasBegunPlay() && World->GetFirstPlayerController() != nullptr)
			{
				return true;
			}
			if (FPlatformTime::Seconds() - *Start > PIEWaitSeconds)
			{
				Test->AddError(TEXT("Timed out waiting for PIE"));
				return true;
			}
			return false;
		}));
	}

	void EndPIE()
	{
		ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([]() { return PlayWorld() == nullptr; }));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQAWaitCheckOnlyTest,
	"Cortex.QA.PIE.WaitFor.CheckOnly",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQAWaitCheckOnlyTest::RunTest(const FString& Parameters)
{
	using namespace CortexQAWaitTest;
	BeginPIE(this);
	Then([this]()
	{
		const auto Check = [](const TSharedRef<FJsonObject>& Params)
		{
			Params->SetBoolField(TEXT("_check_only"), true);
			return StartWait(Params)->Immediate;
		};

		const FCortexCommandResult Unknown = Check(Condition(TEXT("nonsense")));
		TestEqual(TEXT("An unknown type is refused"), Unknown.ErrorCode, CortexErrorCodes::InvalidCondition);
		TestFalse(TEXT("And answers at once"), Unknown.bIsDeferred);

		const TSharedRef<FJsonObject> Log = Condition(TEXT("log_contains"));
		Log->SetStringField(TEXT("text"), TEXT("never"));
		const FCortexCommandResult Valid = Check(Log);
		TestTrue(TEXT("A valid condition passes without waiting"), Valid.bSuccess && !Valid.bIsDeferred);

		TestTrue(TEXT("delay passes"), Check(Condition(TEXT("delay"))).bSuccess);

		// The actor may not exist yet, but a missing field stays missing.
		const TSharedRef<FJsonObject> NoProperty = Condition(TEXT("actor_property"));
		NoProperty->SetStringField(TEXT("actor"), TEXT("NoSuchActor"));
		TestEqual(TEXT("A missing field is refused though the actor is absent"),
			Check(NoProperty).ErrorCode, CortexErrorCodes::InvalidCondition);
		TestEqual(TEXT("player_near without actor is refused before the pawn is looked for"),
			Check(Condition(TEXT("player_near"))).ErrorCode, CortexErrorCodes::InvalidCondition);
	});
	EndPIE();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQAWaitLogContainsTest,
	"Cortex.QA.PIE.WaitFor.LogContains",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQAWaitLogContainsTest::RunTest(const FString& Parameters)
{
	using namespace CortexQAWaitTest;
	BeginPIE(this);

	// A line logged while the wait is pending.
	Expect(this,
		[]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("log_contains"));
			Params->SetStringField(TEXT("text"), TEXT("cortexwait-alpha"));
			return Params;
		},
		[]() { UE_LOG(LogCortexQA, Log, TEXT("CortexWait-Alpha happened")); },
		[this](const FWait& Wait)
		{
			if (TestTrue(TEXT("A later line satisfies the wait"), Wait.Met()))
			{
				TestTrue(TEXT("The matched line is returned"),
					Wait.Get().Data->GetStringField(TEXT("actual_value")).Contains(TEXT("CortexWait-Alpha happened")));
			}
		});

	// The server's own request line names the text and must not satisfy the wait.
	Expect(this,
		[]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("log_contains"), 1.0);
			Params->SetStringField(TEXT("text"), TEXT("cortexwait-beta"));
			return Params;
		},
		[]() { UE_LOG(LogCortexQA, Log, TEXT("[Cortex] <- qa.wait_for CortexWait-Beta")); },
		[this](const FWait& Wait)
		{
			TestTrue(TEXT("The wait answers"), Wait.Get().bSuccess);
			TestFalse(TEXT("A request line is ignored"), Wait.Met());
		});

	// Without a cursor, older lines do not count; with one, lines after it do.
	const TSharedRef<double> Cursor = MakeShared<double>(0.0);
	Then([Cursor]()
	{
		*Cursor = LatestLogCursor();
		UE_LOG(LogCortexQA, Log, TEXT("CortexWait-Gamma already happened"));
	});
	Expect(this,
		[]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("log_contains"), 0.5);
			Params->SetStringField(TEXT("text"), TEXT("cortexwait-gamma"));
			return Params;
		},
		nullptr,
		[this](const FWait& Wait) { TestFalse(TEXT("A line before the call does not count"), Wait.Met()); });
	Expect(this,
		[Cursor]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("log_contains"), 2.0);
			Params->SetStringField(TEXT("text"), TEXT("cortexwait-gamma"));
			Params->SetNumberField(TEXT("since_cursor"), *Cursor);
			return Params;
		},
		nullptr,
		[this](const FWait& Wait) { TestTrue(TEXT("since_cursor reaches back"), Wait.Met()); });

	// Lines that left the log buffer before the cursor could be read are reported.
	const TSharedRef<double> OldCursor = MakeShared<double>(0.0);
	Then([OldCursor]()
	{
		*OldCursor = LatestLogCursor();
		for (int32 Line = 0; Line < 5100; ++Line)
		{
			UE_LOG(LogCortexQA, Log, TEXT("CortexWait-Filler"));
		}
	});
	Expect(this,
		[OldCursor]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("log_contains"), 0.5);
			Params->SetStringField(TEXT("text"), TEXT("cortexwait-evicted"));
			Params->SetNumberField(TEXT("since_cursor"), *OldCursor);
			return Params;
		},
		nullptr,
		[this](const FWait& Wait)
		{
			bool bLost = false;
			TestTrue(TEXT("Evicted lines are reported"), Wait.Get().Data.IsValid()
				&& Wait.Get().Data->TryGetBoolField(TEXT("log_lines_lost"), bLost) && bLost);
		});

	Expect(this,
		[]() { return Condition(TEXT("log_contains")); },
		nullptr,
		[this](const FWait& Wait)
		{
			TestEqual(TEXT("text is required"), Wait.Get().ErrorCode, CortexErrorCodes::InvalidCondition);
		});

	EndPIE();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQAWaitWidgetTest,
	"Cortex.QA.PIE.WaitFor.Widget",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQAWaitWidgetTest::RunTest(const FString& Parameters)
{
	using namespace CortexQAWaitTest;
	BeginPIE(this);

	Expect(this,
		[]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("widget_exists"), 0.5);
			Params->SetStringField(TEXT("name"), TEXT("PassiveLabel"));
			return Params;
		},
		nullptr,
		[this](const FWait& Wait)
		{
			TestTrue(TEXT("The wait answers"), Wait.Get().bSuccess);
			TestFalse(TEXT("No widget yet"), Wait.Met());
		});

	// The widget appears while the wait is pending.
	Expect(this,
		[]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("widget_visible"));
			Params->SetStringField(TEXT("name"), TEXT("PassiveLabel"));
			Params->SetStringField(TEXT("text"), TEXT("passi"));
			return Params;
		},
		[this]()
		{
			APlayerController* Controller = PlayWorld() != nullptr ? PlayWorld()->GetFirstPlayerController() : nullptr;
			UCortexQAWorldTestWidget* Widget = Controller != nullptr
				? CreateWidget<UCortexQAWorldTestWidget>(Controller, UCortexQAWorldTestWidget::StaticClass())
				: nullptr;
			if (TestNotNull(TEXT("Test widget"), Widget))
			{
				Widget->AddToViewport();
			}
		},
		[this](const FWait& Wait) { TestTrue(TEXT("The widget with that text is visible"), Wait.Met()); });

	Expect(this,
		[]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("widget_exists"), 0.5);
			Params->SetStringField(TEXT("name"), TEXT("PassiveLabel"));
			Params->SetStringField(TEXT("text"), TEXT("nothing says this"));
			return Params;
		},
		nullptr,
		[this](const FWait& Wait) { TestFalse(TEXT("Text filters"), Wait.Met()); });

	// A collapsed widget exists but is not visible.
	Then([this]()
	{
		int32 Collapsed = 0;
		for (TObjectIterator<UCortexQAWorldTestWidget> It; It; ++It)
		{
			if (It->GetWorld() == PlayWorld())
			{
				It->SetVisibility(ESlateVisibility::Collapsed);
				++Collapsed;
			}
		}
		TestTrue(TEXT("The test widget was collapsed"), Collapsed > 0);
	});
	Expect(this,
		[]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("widget_visible"), 0.3);
			Params->SetStringField(TEXT("name"), TEXT("PassiveLabel"));
			return Params;
		},
		nullptr,
		[this](const FWait& Wait) { TestFalse(TEXT("A collapsed widget is not visible"), Wait.Met()); });
	Expect(this,
		[]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("widget_exists"), 2.0);
			Params->SetStringField(TEXT("name"), TEXT("PassiveLabel"));
			return Params;
		},
		nullptr,
		[this](const FWait& Wait) { TestTrue(TEXT("A collapsed widget still exists"), Wait.Met()); });
	Then([]()
	{
		for (TObjectIterator<UCortexQAWorldTestWidget> It; It; ++It)
		{
			if (It->GetWorld() == PlayWorld())
			{
				It->SetVisibility(ESlateVisibility::Visible);
			}
		}
	});

	// A pause menu appears while the game is paused, so widget waits keep polling then.
	Then([]() { PlayWorld()->GetFirstPlayerController()->SetPause(true); });
	Expect(this,
		[]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("widget_visible"), 1.0);
			Params->SetStringField(TEXT("name"), TEXT("PassiveLabel"));
			return Params;
		},
		nullptr,
		[this](const FWait& Wait) { TestTrue(TEXT("A widget wait answers while paused"), Wait.Met()); });
	Expect(this,
		[]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("widget_exists"), 0.3);
			Params->SetStringField(TEXT("name"), TEXT("NoSuchWidget"));
			return Params;
		},
		nullptr,
		[this](const FWait& Wait)
		{
			TestTrue(TEXT("It times out on the wall clock while paused"), Wait.Get().bSuccess);
			TestFalse(TEXT("Not met"), Wait.Met());
		});
	Then([]() { PlayWorld()->GetFirstPlayerController()->SetPause(false); });

	Expect(this,
		[]() { return Condition(TEXT("widget_exists")); },
		nullptr,
		[this](const FWait& Wait)
		{
			TestEqual(TEXT("A widget filter is required"), Wait.Get().ErrorCode, CortexErrorCodes::InvalidCondition);
		});

	EndPIE();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQAWaitPausedTest,
	"Cortex.QA.PIE.WaitFor.Paused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQAWaitPausedTest::RunTest(const FString& Parameters)
{
	using namespace CortexQAWaitTest;
	BeginPIE(this);

	const auto MouseCursor = [](bool bExpected, double TimeoutSeconds)
	{
		TSharedRef<FJsonObject> Params = Condition(TEXT("actor_property"), TimeoutSeconds);
		Params->SetStringField(TEXT("actor"), PlayWorld()->GetFirstPlayerController()->GetName());
		Params->SetStringField(TEXT("property"), TEXT("bShowMouseCursor"));
		Params->SetBoolField(TEXT("value"), bExpected);
		return Params;
	};

	// The editor's pause and the game's own pause stop game time the same way.
	for (const bool bEditorPause : { false, true })
	{
		const auto SetPaused = [bEditorPause](bool bPaused)
		{
			if (bEditorPause)
			{
				GEditor->SetPIEWorldsPaused(bPaused);
			}
			else
			{
				PlayWorld()->GetFirstPlayerController()->SetPause(bPaused);
			}
		};
		Then([this, SetPaused]()
		{
			SetPaused(true);
			TestTrue(TEXT("The game is paused"), PlayWorld()->IsPaused());
		});

		Expect(this,
			[]() { return Condition(TEXT("delay"), 0.5); },
			nullptr,
			[this](const FWait& Wait)
			{
				TestTrue(TEXT("A delay completes while paused"), Wait.Met());
				TestTrue(TEXT("Still paused when the delay answered"), PlayWorld()->IsPaused());
			});

		Expect(this,
			[MouseCursor]() { return MouseCursor(true, 0.5); },
			nullptr,
			[this](const FWait& Wait)
			{
				bool bTimedOut = false;
				TestTrue(TEXT("An unmet actor wait times out while paused"), Wait.Get().bSuccess
					&& Wait.Get().Data->TryGetBoolField(TEXT("timed_out"), bTimedOut) && bTimedOut);
				TestFalse(TEXT("Not met"), Wait.Met());
				TestTrue(TEXT("Still paused when the wait timed out"), PlayWorld()->IsPaused());
			});

		Expect(this,
			[MouseCursor]() { return MouseCursor(false, 5.0); },
			nullptr,
			[this](const FWait& Wait) { TestTrue(TEXT("An actor condition that holds answers while paused"), Wait.Met()); });

		Then([SetPaused]() { SetPaused(false); });
	}

	EndPIE();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexQAWaitObjectPropertyTest,
	"Cortex.QA.PIE.WaitFor.ObjectProperty",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQAWaitObjectPropertyTest::RunTest(const FString& Parameters)
{
	using namespace CortexQAWaitTest;
	BeginPIE(this);

	const auto OnController = [](const TCHAR* Property, double TimeoutSeconds)
	{
		TSharedRef<FJsonObject> Params = Condition(TEXT("object_property"), TimeoutSeconds);
		Params->SetStringField(TEXT("object_path"),
			PlayWorld() != nullptr ? PlayWorld()->GetFirstPlayerController()->GetPathName() : FString());
		Params->SetStringField(TEXT("property"), Property);
		Params->SetBoolField(TEXT("value"), true);
		return Params;
	};

	// A property of a non-actor-label object changes while the wait is pending.
	Expect(this,
		[OnController]() { return OnController(TEXT("bShowMouseCursor"), 5.0); },
		[]() { PlayWorld()->GetFirstPlayerController()->bShowMouseCursor = true; },
		[this](const FWait& Wait) { TestTrue(TEXT("The change satisfies the wait"), Wait.Met()); });

	// An object that does not exist yet keeps the wait open.
	Expect(this,
		[]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("object_property"));
			Params->SetStringField(TEXT("object_path"),
				PlayWorld()->PersistentLevel->GetPathName() + TEXT(".CortexWaitActor"));
			Params->SetStringField(TEXT("property"), TEXT("bHidden"));
			Params->SetBoolField(TEXT("value"), false);
			return Params;
		},
		[]()
		{
			FActorSpawnParameters Spawn;
			Spawn.Name = TEXT("CortexWaitActor");
			PlayWorld()->SpawnActor<AStaticMeshActor>(FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
		},
		[this](const FWait& Wait) { TestTrue(TEXT("The spawned object satisfies the wait"), Wait.Met()); });

	Expect(this,
		[]()
		{
			TSharedRef<FJsonObject> Params = Condition(TEXT("object_property"), 0.5);
			Params->SetStringField(TEXT("object_path"), TEXT("/Temp/CortexNoSuchObject.Missing"));
			Params->SetStringField(TEXT("property"), TEXT("bHidden"));
			Params->SetBoolField(TEXT("value"), true);
			return Params;
		},
		nullptr,
		[this](const FWait& Wait)
		{
			TestTrue(TEXT("A missing object times out, not errors"), Wait.Get().bSuccess);
			TestFalse(TEXT("Not met"), Wait.Met());
		});

	Expect(this,
		[OnController]() { return OnController(TEXT("CortexNoSuchProperty"), 2.0); },
		nullptr,
		[this](const FWait& Wait)
		{
			TestEqual(TEXT("A wrong property is an error"), Wait.Get().ErrorCode, CortexErrorCodes::PropertyNotFound);
		});

	// A struct value compares member by member.
	Expect(this,
		[]()
		{
			APlayerController* Controller = PlayWorld()->GetFirstPlayerController();
			FProperty* Property = AActor::StaticClass()->FindPropertyByName(TEXT("PrimaryActorTick"));
			TSharedRef<FJsonObject> Params = Condition(TEXT("object_property"), 2.0);
			Params->SetStringField(TEXT("object_path"), Controller->GetPathName());
			Params->SetStringField(TEXT("property"), TEXT("PrimaryActorTick"));
			Params->SetField(TEXT("value"), FCortexSerializer::PropertyToJson(
				Property, Property->ContainerPtrToValuePtr<void>(Controller)));
			return Params;
		},
		nullptr,
		[this](const FWait& Wait) { TestTrue(TEXT("An equal struct satisfies the wait"), Wait.Met()); });

	Expect(this,
		[]() { return Condition(TEXT("object_property")); },
		nullptr,
		[this](const FWait& Wait)
		{
			TestEqual(TEXT("object_path is required"), Wait.Get().ErrorCode, CortexErrorCodes::InvalidCondition);
		});

	// The issue's chain: act, then wait on an object, in one call through the registered domains.
	const TSharedRef<TOptional<FCortexCommandResult>> ChainResult = MakeShared<TOptional<FCortexCommandResult>>();
	Then([this, ChainResult]()
	{
		APlayerController* Controller = PlayWorld()->GetFirstPlayerController();
		TSharedPtr<FJsonObject> Act = MakeShared<FJsonObject>();
		Act->SetStringField(TEXT("command"), TEXT("qa.set_actor_property"));
		TSharedPtr<FJsonObject> ActParams = MakeShared<FJsonObject>();
		ActParams->SetStringField(TEXT("actor"), Controller->GetName());
		ActParams->SetStringField(TEXT("property"), TEXT("bShowMouseCursor"));
		ActParams->SetBoolField(TEXT("value"), false);
		Act->SetObjectField(TEXT("params"), ActParams);

		TSharedPtr<FJsonObject> WaitStep = MakeShared<FJsonObject>();
		TSharedRef<FJsonObject> WaitParams = Condition(TEXT("object_property"));
		WaitParams->SetStringField(TEXT("object_path"), Controller->GetPathName());
		WaitParams->SetStringField(TEXT("property"), TEXT("bShowMouseCursor"));
		WaitParams->SetBoolField(TEXT("value"), false);
		WaitStep->SetObjectField(TEXT("wait"), WaitParams);

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetArrayField(TEXT("steps"),
			{ MakeShared<FJsonValueObject>(Act), MakeShared<FJsonValueObject>(WaitStep) });
		const FCortexCommandResult Accepted = FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
			.GetCommandRouter()
			.Execute(TEXT("run_steps"), Params, [ChainResult](FCortexCommandResult Result)
			{
				*ChainResult = MoveTemp(Result);
			});
		TestTrue(TEXT("run_steps is accepted"), Accepted.bIsDeferred);
	});
	ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(1.0f));
	Then([this, ChainResult]()
	{
		if (TestTrue(TEXT("The chain answers"), ChainResult->IsSet()) && (*ChainResult)->bSuccess)
		{
			TestTrue(TEXT("Both steps pass"), (*ChainResult)->Data->GetBoolField(TEXT("succeeded")));
		}
	});

	EndPIE();
	return true;
}

#endif
