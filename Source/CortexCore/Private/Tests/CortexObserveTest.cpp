#include "Misc/AutomationTest.h"
#include "Containers/Ticker.h"
#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "CortexObserve.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "ICortexDomainHandler.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	TSharedPtr<FJsonObject> ObserveJson(const FString& Json)
	{
		TSharedPtr<FJsonObject> Object;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
		FJsonSerializer::Deserialize(Reader, Object);
		return Object;
	}

	/** Stands in for the action commands, the live screen, the editor log and qa.wait_for. */
	class FCortexObserveTestHandler : public ICortexDomainHandler
	{
	public:
		TArray<FString> Calls;
		TArray<TSharedPtr<FJsonObject>> CallParams;
		/** One compact live tree per read; the last one repeats. */
		TArray<FString> Screens;
		/** Log entries with cursor above LogCursorAtStart, served to a page read. */
		TArray<FString> LogEntries;
		int32 LogCursor = 100;
		int64 PageReadFrom = -1;
		int32 ScreenReads = 0;
		/** When the real (not check-only) wait was dispatched. */
		TOptional<double> WaitedAt;
		TArray<FDeferredResponseCallback> Deferred;
		FString WaitReply = TEXT("{\"condition_met\":true}");
		bool bWaitFails = false;
		bool bScreenFailsAfterAction = false;

		virtual FCortexCommandResult Execute(
			const FString& Command,
			const TSharedPtr<FJsonObject>& Params,
			FDeferredResponseCallback DeferredCallback) override
		{
			if (Command == TEXT("get_recent_logs"))
			{
				TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
				bool bCountOnly = false;
				if (Params->TryGetBoolField(TEXT("count_only"), bCountOnly) && bCountOnly)
				{
					Data->SetNumberField(TEXT("latest_cursor"), LogCursor);
					return FCortexCommandRouter::Success(Data);
				}
				double Since = -1.0;
				Params->TryGetNumberField(TEXT("since_cursor"), Since);
				PageReadFrom = static_cast<int64>(Since);
				TArray<TSharedPtr<FJsonValue>> Entries;
				for (const FString& Entry : LogEntries)
				{
					Entries.Add(MakeShared<FJsonValueObject>(ObserveJson(Entry)));
				}
				Data->SetArrayField(TEXT("entries"), Entries);
				Data->SetNumberField(TEXT("window_end_cursor"), LogCursor + LogEntries.Num());
				Data->SetNumberField(TEXT("next_cursor"), LogCursor + LogEntries.Num());
				Data->SetBoolField(TEXT("has_more"), false);
				Data->SetBoolField(TEXT("lost_before_cursor"), false);
				return FCortexCommandRouter::Success(Data);
			}

			Calls.Add(Command);
			CallParams.Add(Params);

			if (Command == TEXT("get_live_tree"))
			{
				if (bScreenFailsAfterAction && ScreenReads > 0)
				{
					return FCortexCommandRouter::Error(CortexErrorCodes::PIENotActive, TEXT("PIE is not running"));
				}
				const int32 Read = FMath::Min(ScreenReads++, Screens.Num() - 1);
				return FCortexCommandRouter::Success(
					Screens.IsValidIndex(Read) ? ObserveJson(Screens[Read]) : ObserveJson(TEXT("{\"screens\":[]}")));
			}
			if (Command == TEXT("wait_for"))
			{
				bool bCheckOnly = false;
				if (Params->TryGetBoolField(TEXT("_check_only"), bCheckOnly) && bCheckOnly)
				{
					return Params->GetStringField(TEXT("type")) == TEXT("nonsense")
						? FCortexCommandRouter::Error(CortexErrorCodes::InvalidCondition, TEXT("Unsupported condition type"))
						: FCortexCommandRouter::Success(ObserveJson(TEXT("{}")));
				}
				WaitedAt = FPlatformTime::Seconds();
				if (bWaitFails)
				{
					return FCortexCommandRouter::Error(CortexErrorCodes::ActorNotFound, TEXT("Actor not found"));
				}
				return FCortexCommandRouter::Success(ObserveJson(WaitReply));
			}
			if (Command == TEXT("fail"))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue, TEXT("action failed on purpose"));
			}
			if (Command == TEXT("refuse"))
			{
				return FCortexCommandRouter::Success(ObserveJson(TEXT("{\"refused\":true,\"reason\":\"covered\"}")));
			}
			if (Command == TEXT("later"))
			{
				Deferred.Add(MoveTemp(DeferredCallback));
				FCortexCommandResult Result;
				Result.bIsDeferred = true;
				return Result;
			}
			FCortexCommandResult Result = FCortexCommandRouter::Success(ObserveJson(TEXT("{\"value\":7}")));
			Result.Warnings.Add(TEXT("kept warning"));
			return Result;
		}

		virtual TArray<FCortexCommandInfo> GetSupportedCommands() const override
		{
			TArray<FCortexCommandInfo> Infos;
			for (const TCHAR* Name : { TEXT("act"), TEXT("fail"), TEXT("refuse"), TEXT("later"), TEXT("inject_key") })
			{
				Infos.Add(FCortexCommandInfo{ Name, TEXT("Test action") }
					.Optional(TEXT("data"), TEXT("object"), TEXT("Unused"))
					.Optional(TEXT("duration_ms"), TEXT("number"), TEXT("Press length"))
					.Optional(TEXT("action"), TEXT("string"), TEXT("tap, press or release"))
					.Optional(TEXT("observe"), TEXT("object"), TEXT("Report what changed")));
			}
			Infos.Add(FCortexCommandInfo{ TEXT("plain"), TEXT("Takes no observe") }
				.Optional(TEXT("data"), TEXT("object"), TEXT("Unused")));
			return Infos;
		}
	};

	struct FCortexObserveHarness
	{
		FCortexCommandRouter Router;
		TSharedRef<FCortexObserveTestHandler> Handler = MakeShared<FCortexObserveTestHandler>();
		TOptional<FCortexCommandResult> Final;
		int32 Answers = 0;

		FCortexObserveHarness()
		{
			for (const TCHAR* Domain : { TEXT("t"), TEXT("umg"), TEXT("editor"), TEXT("qa") })
			{
				Router.RegisterDomain(Domain, Domain, TEXT("1.0.0"), Handler);
			}
		}

		FCortexCommandResult Run(const TCHAR* Command, const FString& ParamsJson)
		{
			return Router.Execute(Command, ObserveJson(ParamsJson), [this](FCortexCommandResult Result)
			{
				++Answers;
				Final = MoveTemp(Result);
			});
		}

		void Tick(int32 Count = 1)
		{
			for (int32 Index = 0; Index < Count; ++Index)
			{
				FTSTicker::GetCoreTicker().Tick(0.016f);
			}
		}

		/** The settle is real time, so ticking alone does not finish it. */
		bool TickUntilAnswered()
		{
			const double Deadline = FPlatformTime::Seconds() + 3.0;
			while (!Final.IsSet() && FPlatformTime::Seconds() < Deadline)
			{
				Tick();
				FPlatformProcess::Sleep(0.005f);
			}
			return Final.IsSet();
		}

		TSharedPtr<FJsonObject> Changes() const
		{
			const TSharedPtr<FJsonObject>* Changes = nullptr;
			return Final.IsSet() && Final->Data.IsValid() && Final->Data->TryGetObjectField(TEXT("changes"), Changes)
				? *Changes : nullptr;
		}
	};

	const TCHAR* const HudBefore = TEXT("{\"screens\":[{\"class\":\"WBP_Hud_C\",\"widgets\":["
		"{\"ref\":\"w1\",\"name\":\"Ammo\",\"class\":\"TextBlock\",\"text\":\"10\"},"
		"{\"ref\":\"w2\",\"name\":\"Hint\",\"class\":\"TextBlock\",\"text\":\"Press E\"},"
		"{\"ref\":\"w4\",\"name\":\"Fire\",\"class\":\"Button\"}]}]}");

	const TCHAR* const HudAfter = TEXT("{\"screens\":[{\"class\":\"WBP_Hud_C\",\"widgets\":["
		"{\"ref\":\"w1\",\"name\":\"Ammo\",\"class\":\"TextBlock\",\"text\":\"9\"},"
		"{\"ref\":\"w4\",\"name\":\"Fire\",\"class\":\"Button\",\"enabled\":false,\"focused\":true}]},"
		"{\"class\":\"WBP_Pause_C\",\"widgets\":[{\"ref\":\"w3\",\"name\":\"Resume\",\"class\":\"Button\",\"text\":\"Resume\"}]}]}");

	TSharedPtr<FJsonObject> FirstOf(const TSharedPtr<FJsonObject>& Changes, const TCHAR* Field)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		return Changes.IsValid() && Changes->TryGetArrayField(Field, Values) && !Values->IsEmpty()
			? (*Values)[0]->AsObject() : nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveDiffTest,
	"Cortex.Core.Observe.ReportsAddedRemovedAndChanged",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveDiffTest::RunTest(const FString& Parameters)
{
	FCortexObserveHarness Harness;
	Harness.Handler->Screens = { HudBefore, HudAfter };
	const FCortexCommandResult Accepted = Harness.Run(TEXT("t.act"), TEXT("{\"observe\":{\"settle\":0}}"));
	TestTrue(TEXT("The observed command answers later"), Accepted.bIsDeferred);
	if (!TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
	{
		return true;
	}

	TestTrue(TEXT("Screen read, command, screen read"),
		Harness.Handler->Calls == TArray<FString>({ TEXT("get_live_tree"), TEXT("act"), TEXT("get_live_tree") }));
	TestFalse(TEXT("The command does not see observe"), Harness.Handler->CallParams[1]->HasField(TEXT("observe")));
	TestTrue(TEXT("The screen is read compact"), Harness.Handler->CallParams[0]->GetBoolField(TEXT("compact")));
	TestTrue(TEXT("Succeeds"), Harness.Final->bSuccess);
	TestEqual(TEXT("The command's reply is kept"), Harness.Final->Data->GetIntegerField(TEXT("value")), 7);
	TestTrue(TEXT("The command's warnings are kept"), Harness.Final->Warnings.Contains(TEXT("kept warning")));

	const TSharedPtr<FJsonObject> Changes = Harness.Changes();
	if (!TestNotNull(TEXT("changes"), Changes.Get()))
	{
		return true;
	}
	const TSharedPtr<FJsonObject> Added = FirstOf(Changes, TEXT("added"));
	const TSharedPtr<FJsonObject> Removed = FirstOf(Changes, TEXT("removed"));
	if (TestNotNull(TEXT("added"), Added.Get()) && TestNotNull(TEXT("removed"), Removed.Get()))
	{
		TestEqual(TEXT("Added widget"), Added->GetStringField(TEXT("name")), FString(TEXT("Resume")));
		TestEqual(TEXT("Added keeps its ref"), Added->GetStringField(TEXT("ref")), FString(TEXT("w3")));
		TestEqual(TEXT("Added names its screen"), Added->GetStringField(TEXT("screen")), FString(TEXT("WBP_Pause_C")));
		TestEqual(TEXT("Removed widget"), Removed->GetStringField(TEXT("name")), FString(TEXT("Hint")));
		TestFalse(TEXT("A removed widget has no usable ref"), Removed->HasField(TEXT("ref")));
	}
	const TArray<TSharedPtr<FJsonValue>>* Changed = nullptr;
	if (TestTrue(TEXT("changed"), Changes->TryGetArrayField(TEXT("changed"), Changed)) && TestEqual(TEXT("Two changed"), Changed->Num(), 2))
	{
		const TSharedPtr<FJsonObject> Ammo = (*Changed)[0]->AsObject();
		const TSharedPtr<FJsonObject> Fire = (*Changed)[1]->AsObject();
		TestEqual(TEXT("Old text"), Ammo->GetObjectField(TEXT("text"))->GetStringField(TEXT("from")), FString(TEXT("10")));
		TestEqual(TEXT("New text"), Ammo->GetObjectField(TEXT("text"))->GetStringField(TEXT("to")), FString(TEXT("9")));
		TestFalse(TEXT("Unchanged fields are left out"), Ammo->HasField(TEXT("enabled")));
		TestTrue(TEXT("Was enabled"), Fire->GetObjectField(TEXT("enabled"))->GetBoolField(TEXT("from")));
		TestFalse(TEXT("Now disabled"), Fire->GetObjectField(TEXT("enabled"))->GetBoolField(TEXT("to")));
		TestTrue(TEXT("Now focused"), Fire->GetObjectField(TEXT("focused"))->GetBoolField(TEXT("to")));
	}
	TestFalse(TEXT("No log lines, no logs"), Changes->HasField(TEXT("logs")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveNoChangeTest,
	"Cortex.Core.Observe.NothingChangedIsEmpty",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveNoChangeTest::RunTest(const FString& Parameters)
{
	// List entries have no ref; equal names must pair up in order instead of reporting churn.
	const TCHAR* const Rows = TEXT("{\"screens\":[{\"class\":\"WBP_List_C\",\"widgets\":["
		"{\"name\":\"Row\",\"class\":\"TextBlock\",\"text\":\"one\"},"
		"{\"name\":\"Row\",\"class\":\"TextBlock\",\"text\":\"two\"}]}]}");
	FCortexObserveHarness Harness;
	Harness.Handler->Screens = { Rows, Rows };
	Harness.Run(TEXT("t.act"), TEXT("{\"observe\":{\"settle\":0}}"));
	if (!TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
	{
		return true;
	}
	const TSharedPtr<FJsonObject> Changes = Harness.Changes();
	if (TestNotNull(TEXT("changes"), Changes.Get()))
	{
		TestEqual(TEXT("Nothing to report"), Changes->Values.Num(), 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObservePassThroughTest,
	"Cortex.Core.Observe.FailedAndRefusedActionsAnswerUnchanged",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObservePassThroughTest::RunTest(const FString& Parameters)
{
	{
		FCortexObserveHarness Harness;
		Harness.Handler->Screens = { HudBefore, HudAfter };
		Harness.Run(TEXT("t.fail"), TEXT("{\"observe\":{}}"));
		if (TestTrue(TEXT("Failure answers"), Harness.TickUntilAnswered()))
		{
			TestFalse(TEXT("Still a failure"), Harness.Final->bSuccess);
			TestEqual(TEXT("Its code"), Harness.Final->ErrorCode, CortexErrorCodes::InvalidValue);
			TestEqual(TEXT("The screen is not read again"), Harness.Handler->ScreenReads, 1);
		}
	}
	{
		FCortexObserveHarness Harness;
		Harness.Handler->Screens = { HudBefore, HudAfter };
		Harness.Run(TEXT("t.refuse"), TEXT("{\"observe\":{}}"));
		if (TestTrue(TEXT("Refusal answers"), Harness.TickUntilAnswered()))
		{
			TestTrue(TEXT("Still a success envelope"), Harness.Final->bSuccess);
			TestTrue(TEXT("refused is kept"), Harness.Final->Data->GetBoolField(TEXT("refused")));
			TestFalse(TEXT("No changes"), Harness.Final->Data->HasField(TEXT("changes")));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveParamsTest,
	"Cortex.Core.Observe.RefusesBadParamsBeforeTheAction",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveParamsTest::RunTest(const FString& Parameters)
{
	// A wrong shape is INVALID_FIELD, a wrong value INVALID_VALUE.
	const TPair<const TCHAR*, FString> BadParams[] = {
		{ TEXT("{\"observe\":true}"), CortexErrorCodes::InvalidField },
		{ TEXT("{\"observe\":{\"delay\":1}}"), CortexErrorCodes::InvalidField },
		{ TEXT("{\"observe\":{\"settle\":1,\"wait\":{\"type\":\"delay\"}}}"), CortexErrorCodes::InvalidField },
		{ TEXT("{\"observe\":{\"settle\":-1}}"), CortexErrorCodes::InvalidValue },
		{ TEXT("{\"observe\":{\"settle\":11}}"), CortexErrorCodes::InvalidValue },
		{ TEXT("{\"observe\":{\"settle\":\"1\"}}"), CortexErrorCodes::InvalidValue },
		{ TEXT("{\"observe\":{\"wait\":\"log\"}}"), CortexErrorCodes::InvalidField },
		{ TEXT("{\"observe\":{\"wait\":{\"name\":\"Menu\"}}}"), CortexErrorCodes::InvalidField },
		{ TEXT("{\"observe\":{\"wait\":{\"type\":\"delay\",\"timeout\":121}}}"), CortexErrorCodes::InvalidValue },
	};
	for (const TPair<const TCHAR*, FString>& Bad : BadParams)
	{
		FCortexObserveHarness Harness;
		const FCortexCommandResult Result = Harness.Run(TEXT("t.act"), Bad.Key);
		TestFalse(FString::Printf(TEXT("Refused: %s"), Bad.Key), Result.bSuccess || Result.bIsDeferred);
		TestEqual(FString::Printf(TEXT("Code: %s"), Bad.Key), Result.ErrorCode, Bad.Value);
		TestEqual(FString::Printf(TEXT("Nothing runs: %s"), Bad.Key), Harness.Handler->Calls.Num(), 0);
	}

	{
		// A condition that cannot be evaluated is refused before the input is sent.
		FCortexObserveHarness Checked;
		const FCortexCommandResult Result = Checked.Run(TEXT("t.act"), TEXT("{\"observe\":{\"wait\":{\"type\":\"nonsense\"}}}"));
		TestEqual(TEXT("The condition's own code"), Result.ErrorCode, CortexErrorCodes::InvalidCondition);
		TestFalse(TEXT("The action does not run"), Checked.Handler->Calls.Contains(TEXT("act")));
	}

	FCortexObserveHarness Harness;
	const FCortexCommandResult Undeclared = Harness.Run(TEXT("t.plain"), TEXT("{\"observe\":{}}"));
	TestFalse(TEXT("A command without observe refuses it"), Undeclared.bSuccess);
	TestEqual(TEXT("Nothing runs"), Harness.Handler->Calls.Num(), 0);

	const FCortexCommandResult NoCallback = Harness.Router.Execute(TEXT("t.act"), ObserveJson(TEXT("{\"observe\":{}}")));
	TestEqual(TEXT("A route without a deferred answer refuses it"), NoCallback.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("Nothing runs without a callback"), Harness.Handler->Calls.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveWaitTest,
	"Cortex.Core.Observe.WaitsForTheCondition",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveWaitTest::RunTest(const FString& Parameters)
{
	{
		FCortexObserveHarness Harness;
		Harness.Handler->Screens = { HudBefore, HudBefore };
		Harness.Handler->WaitReply = TEXT("{\"condition_met\":false}");
		Harness.Run(TEXT("t.act"), TEXT("{\"observe\":{\"wait\":{\"type\":\"widget_visible\",\"name\":\"Menu\"}}}"));
		if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
		{
			const int32 Wait = Harness.Handler->Calls.FindLast(TEXT("wait_for"));
			if (TestTrue(TEXT("The condition is waited for after the action"), Wait > Harness.Handler->Calls.Find(TEXT("act"))))
			{
				TestEqual(TEXT("Its params"), Harness.Handler->CallParams[Wait]->GetStringField(TEXT("name")), FString(TEXT("Menu")));
			}
			const TSharedPtr<FJsonObject> Changes = Harness.Changes();
			if (TestNotNull(TEXT("changes"), Changes.Get()))
			{
				TestFalse(TEXT("The unmet condition is reported"), Changes->GetBoolField(TEXT("condition_met")));
			}
		}
	}
	{
		FCortexObserveHarness Harness;
		Harness.Handler->Screens = { HudBefore, HudAfter };
		Harness.Handler->bWaitFails = true;
		Harness.Run(TEXT("t.act"), TEXT("{\"observe\":{\"wait\":{\"type\":\"actor_visible\",\"actor\":\"Gone\"}}}"));
		if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
		{
			TestTrue(TEXT("The action still succeeded"), Harness.Final->bSuccess);
			const TSharedPtr<FJsonObject> Changes = Harness.Changes();
			if (TestNotNull(TEXT("changes"), Changes.Get()))
			{
				TestEqual(TEXT("The wait refusal is reported"),
					Changes->GetObjectField(TEXT("wait_error"))->GetStringField(TEXT("error")), CortexErrorCodes::ActorNotFound);
				TestFalse(TEXT("And the condition counts as unmet"), Changes->GetBoolField(TEXT("condition_met")));
				TestTrue(TEXT("The diff is still taken"), Changes->HasField(TEXT("added")));
			}
		}
	}
	{
		// A log wait starts reading at the log position from before the action.
		FCortexObserveHarness Harness;
		Harness.Run(TEXT("t.act"), TEXT("{\"observe\":{\"wait\":{\"type\":\"log_contains\",\"text\":\"done\"}}}"));
		if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
		{
			const int32 Wait = Harness.Handler->Calls.FindLast(TEXT("wait_for"));
			if (TestTrue(TEXT("Waited"), Wait != INDEX_NONE))
			{
				TestEqual(TEXT("Cursor from before the action"),
					Harness.Handler->CallParams[Wait]->GetIntegerField(TEXT("since_cursor")), 100);
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveLogTest,
	"Cortex.Core.Observe.ReportsNewLogLines",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveLogTest::RunTest(const FString& Parameters)
{
	FCortexObserveHarness Harness;
	const FString Line = TEXT("{\"severity\":\"error\",\"category\":\"LogGame\",\"message\":\"no ammo\"}");
	Harness.Handler->LogEntries = { Line, Line,
		TEXT("{\"severity\":\"warning\",\"category\":\"LogGame\",\"message\":\"low ammo\"}") };
	Harness.Run(TEXT("t.act"), TEXT("{\"observe\":{\"settle\":0}}"));
	if (!TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
	{
		return true;
	}
	TestEqual(TEXT("Read from the cursor before the action"), Harness.Handler->PageReadFrom, static_cast<int64>(100));
	const TSharedPtr<FJsonObject> Changes = Harness.Changes();
	const TSharedPtr<FJsonObject>* Logs = nullptr;
	if (TestTrue(TEXT("logs"), Changes.IsValid() && Changes->TryGetObjectField(TEXT("logs"), Logs)))
	{
		TestEqual(TEXT("errors"), (*Logs)->GetIntegerField(TEXT("errors")), 2);
		TestEqual(TEXT("warnings"), (*Logs)->GetIntegerField(TEXT("warnings")), 1);
		const TArray<TSharedPtr<FJsonValue>>& Entries = (*Logs)->GetArrayField(TEXT("entries"));
		if (TestEqual(TEXT("Repeats are one entry"), Entries.Num(), 2))
		{
			TestEqual(TEXT("With a count"), Entries[0]->AsObject()->GetIntegerField(TEXT("count")), 2);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveSettleTest,
	"Cortex.Core.Observe.SettlesInRealTime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveSettleTest::RunTest(const FString& Parameters)
{
	FCortexObserveHarness Harness;
	const double Start = FPlatformTime::Seconds();
	Harness.Run(TEXT("t.later"), TEXT("{\"observe\":{\"settle\":0.2}}"));
	Harness.Tick(5);
	TestFalse(TEXT("Waits for the action's deferred answer"), Harness.Final.IsSet());
	if (!TestEqual(TEXT("The action holds a callback"), Harness.Handler->Deferred.Num(), 1))
	{
		return true;
	}
	Harness.Handler->Deferred[0](FCortexCommandRouter::Success(ObserveJson(TEXT("{\"late\":true}"))));
	const double Answered = FPlatformTime::Seconds();
	Harness.Tick(5);
	TestFalse(TEXT("Ticks alone do not finish the settle"), Harness.Final.IsSet() && FPlatformTime::Seconds() - Answered < 0.19);
	if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
	{
		TestTrue(TEXT("After the settle"), FPlatformTime::Seconds() - Start >= 0.2);
		TestTrue(TEXT("The deferred reply is kept"), Harness.Final->Data->GetBoolField(TEXT("late")));
		TestEqual(TEXT("One answer"), Harness.Answers, 1);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveListRowsTest,
	"Cortex.Core.Observe.AnInsertedRowIsOneAddition",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveListRowsTest::RunTest(const FString& Parameters)
{
	const auto Rows = [](std::initializer_list<const TCHAR*> Texts)
	{
		TArray<FString> Widgets;
		for (const TCHAR* Text : Texts)
		{
			Widgets.Add(FString::Printf(TEXT("{\"name\":\"Row\",\"class\":\"TextBlock\",\"text\":\"%s\"}"), Text));
		}
		return FString::Printf(TEXT("{\"screens\":[{\"class\":\"WBP_List_C\",\"widgets\":[%s]}]}"), *FString::Join(Widgets, TEXT(",")));
	};
	FCortexObserveHarness Harness;
	Harness.Handler->Screens = { Rows({ TEXT("one"), TEXT("two") }), Rows({ TEXT("new"), TEXT("one"), TEXT("two") }) };
	Harness.Run(TEXT("t.act"), TEXT("{\"observe\":{\"settle\":0}}"));
	if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
	{
		const TSharedPtr<FJsonObject> Changes = Harness.Changes();
		const TSharedPtr<FJsonObject> Added = FirstOf(Changes, TEXT("added"));
		if (TestNotNull(TEXT("added"), Added.Get()))
		{
			TestEqual(TEXT("The new row"), Added->GetStringField(TEXT("text")), FString(TEXT("new")));
			TestEqual(TEXT("Only the new row"), Changes->GetArrayField(TEXT("added")).Num(), 1);
			TestFalse(TEXT("The shifted rows did not change"), Changes->HasField(TEXT("changed")));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveTapTest,
	"Cortex.Core.Observe.SettleStartsAfterATapIsReleased",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveTapTest::RunTest(const FString& Parameters)
{
	{
		// A tap without duration_ms is released 100 ms later.
		FCortexObserveHarness Harness;
		const double Start = FPlatformTime::Seconds();
		Harness.Run(TEXT("editor.inject_key"), TEXT("{\"observe\":{\"settle\":0}}"));
		if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
		{
			TestTrue(TEXT("Not before the default release"), FPlatformTime::Seconds() - Start >= 0.1);
		}
	}
	{
		FCortexObserveHarness Harness;
		const double Start = FPlatformTime::Seconds();
		Harness.Run(TEXT("editor.inject_key"), TEXT("{\"duration_ms\":300,\"observe\":{\"wait\":{\"type\":\"delay\"}}}"));
		if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered())
			&& TestTrue(TEXT("Waited"), Harness.Handler->WaitedAt.IsSet()))
		{
			TestTrue(TEXT("The wait starts after the release"), Harness.Handler->WaitedAt.GetValue() - Start >= 0.3);
		}
	}
	{
		// A press schedules no release, so there is nothing to sit out.
		FCortexObserveHarness Harness;
		const double Start = FPlatformTime::Seconds();
		Harness.Run(TEXT("editor.inject_key"), TEXT("{\"action\":\"press\",\"duration_ms\":2000,\"observe\":{\"settle\":0}}"));
		if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
		{
			TestTrue(TEXT("At once"), FPlatformTime::Seconds() - Start < 1.0);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveUnmetStepTest,
	"Cortex.Core.Observe.AnUnmetWaitFailsARunStepsStep",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveUnmetStepTest::RunTest(const FString& Parameters)
{
	FCortexObserveHarness Harness;
	Harness.Handler->WaitReply = TEXT("{\"condition_met\":false}");
	Harness.Run(TEXT("run_steps"),
		TEXT("{\"steps\":[{\"command\":\"t.act\",\"params\":{\"observe\":{\"wait\":{\"type\":\"delay\"}}}},{\"command\":\"t.plain\"}]}"));
	if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
	{
		TestFalse(TEXT("The chain failed"), Harness.Final->Data->GetBoolField(TEXT("succeeded")));
		TestEqual(TEXT("At the observed step"), Harness.Final->Data->GetIntegerField(TEXT("failed_index")), 0);
		TestFalse(TEXT("Later steps do not run"), Harness.Handler->Calls.Contains(TEXT("plain")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveUiErrorTest,
	"Cortex.Core.Observe.ReportsAnUnreadableScreen",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveUiErrorTest::RunTest(const FString& Parameters)
{
	FCortexObserveHarness Harness;
	Harness.Handler->Screens = { HudBefore };
	Harness.Handler->bScreenFailsAfterAction = true;
	Harness.Run(TEXT("t.act"), TEXT("{\"observe\":{\"settle\":0}}"));
	if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
	{
		TestTrue(TEXT("The action still succeeded"), Harness.Final->bSuccess);
		const TSharedPtr<FJsonObject> Changes = Harness.Changes();
		if (TestNotNull(TEXT("changes"), Changes.Get()))
		{
			TestEqual(TEXT("Why the screen is missing"),
				Changes->GetObjectField(TEXT("ui_error"))->GetStringField(TEXT("error")), CortexErrorCodes::PIENotActive);
			TestFalse(TEXT("No widgets reported as removed"), Changes->HasField(TEXT("removed")));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveListCapTest,
	"Cortex.Core.Observe.CapsLongLists",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveListCapTest::RunTest(const FString& Parameters)
{
	TArray<FString> Widgets;
	for (int32 Index = 0; Index < 53; ++Index)
	{
		Widgets.Add(FString::Printf(TEXT("{\"ref\":\"r%d\",\"name\":\"N%d\",\"class\":\"TextBlock\",\"text\":\"t\"}"), Index, Index));
	}
	FCortexObserveHarness Harness;
	Harness.Handler->Screens = { TEXT("{\"screens\":[]}"),
		FString::Printf(TEXT("{\"truncated\":true,\"screens\":[{\"class\":\"S\",\"widgets\":[%s]}]}"), *FString::Join(Widgets, TEXT(","))) };
	Harness.Run(TEXT("t.act"), TEXT("{\"observe\":{\"settle\":0}}"));
	if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
	{
		const TSharedPtr<FJsonObject> Changes = Harness.Changes();
		if (TestNotNull(TEXT("changes"), Changes.Get()))
		{
			TestEqual(TEXT("Capped"), Changes->GetArrayField(TEXT("added")).Num(), 40);
			TestEqual(TEXT("The rest is counted"), Changes->GetIntegerField(TEXT("added_more")), 13);
			TestTrue(TEXT("A cut screen read is flagged"), Changes->GetBoolField(TEXT("truncated")));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveCaseTest,
	"Cortex.Core.Observe.ATextThatChangesOnlyItsCaseIsReported",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveCaseTest::RunTest(const FString& Parameters)
{
	FCortexObserveHarness Harness;
	Harness.Handler->Screens = {
		TEXT("{\"screens\":[{\"class\":\"S\",\"widgets\":[{\"ref\":\"w1\",\"name\":\"State\",\"text\":\"Off\"}]}]}"),
		TEXT("{\"screens\":[{\"class\":\"S\",\"widgets\":[{\"ref\":\"w1\",\"name\":\"State\",\"text\":\"OFF\"}]}]}") };
	Harness.Run(TEXT("t.act"), TEXT("{\"observe\":{\"settle\":0}}"));
	if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
	{
		const TSharedPtr<FJsonObject> Changed = FirstOf(Harness.Changes(), TEXT("changed"));
		if (TestNotNull(TEXT("changed"), Changed.Get()))
		{
			TestTrue(TEXT("New text"), Changed->GetObjectField(TEXT("text"))->GetStringField(TEXT("to"))
				.Equals(TEXT("OFF"), ESearchCase::CaseSensitive));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveTimedOutTest,
	"Cortex.Core.Observe.AnUnfinishedWaitIsTimedOutAndFailsItsStep",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveTimedOutTest::RunTest(const FString& Parameters)
{
	{
		// Only the action has a result when the deadline cuts the wait.
		FCortexObserveHarness Harness;
		Harness.Handler->Screens = { HudBefore };
		const FCortexCommandResult Composed = FCortexObserve::Compose(Harness.Router,
			{ FCortexCommandRouter::Success(ObserveJson(TEXT("{\"value\":7}"))) },
			FCortexCommandRouter::Success(ObserveJson(HudBefore)), -1);
		TestTrue(TEXT("The action still succeeded"), Composed.bSuccess);
		if (TestTrue(TEXT("changes"), Composed.Data.IsValid() && Composed.Data->HasField(TEXT("changes"))))
		{
			TestEqual(TEXT("The action's reply is kept"), Composed.Data->GetIntegerField(TEXT("value")), 7);
			TestTrue(TEXT("timed_out"), Composed.Data->GetObjectField(TEXT("changes"))->GetBoolField(TEXT("timed_out")));
		}
	}
	{
		FCortexObserveHarness Harness;
		Harness.Run(TEXT("run_steps"), TEXT("{\"steps\":[{\"command\":\"t.later\"},{\"command\":\"t.plain\"}]}"));
		Harness.Tick(2);
		if (TestEqual(TEXT("The step holds a callback"), Harness.Handler->Deferred.Num(), 1))
		{
			Harness.Handler->Deferred[0](FCortexCommandRouter::Success(ObserveJson(TEXT("{\"changes\":{\"timed_out\":true}}"))));
			if (TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
			{
				TestFalse(TEXT("The chain failed"), Harness.Final->Data->GetBoolField(TEXT("succeeded")));
				TestFalse(TEXT("Later steps do not run"), Harness.Handler->Calls.Contains(TEXT("plain")));
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveStepTest,
	"Cortex.Core.Observe.WorksAsARunStepsStep",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveStepTest::RunTest(const FString& Parameters)
{
	FCortexObserveHarness Harness;
	Harness.Handler->Screens = { HudBefore, HudAfter };
	Harness.Run(TEXT("run_steps"),
		TEXT("{\"steps\":[{\"command\":\"t.act\",\"params\":{\"observe\":{\"settle\":0}}},{\"command\":\"t.plain\"}]}"));
	if (!TestTrue(TEXT("Answers"), Harness.TickUntilAnswered()))
	{
		return true;
	}
	TestTrue(TEXT("succeeded"), Harness.Final->Data->GetBoolField(TEXT("succeeded")));
	const TSharedPtr<FJsonObject> Entry = Harness.Final->Data->GetArrayField(TEXT("results"))[0]->AsObject();
	TestTrue(TEXT("The step carries its changes"),
		Entry->GetObjectField(TEXT("data"))->HasField(TEXT("changes")));
	TestEqual(TEXT("The next step runs after the observation"), Harness.Handler->Calls.Last(), FString(TEXT("plain")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexObserveDeclaredTest,
	"Cortex.Core.Observe.DeclaredByTheInputCommands",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexObserveDeclaredTest::RunTest(const FString& Parameters)
{
	const FCortexCommandResult Capabilities = FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
		.GetCommandRouter().Execute(TEXT("get_capabilities"), MakeShared<FJsonObject>());
	const TSharedPtr<FJsonObject>* Domains = nullptr;
	if (!TestTrue(TEXT("Lists the domains"),
		Capabilities.bSuccess && Capabilities.Data->TryGetObjectField(TEXT("domains"), Domains)))
	{
		return true;
	}

	const TPair<const TCHAR*, const TCHAR*> Commands[] = {
		{ TEXT("editor"), TEXT("inject_key") },
		{ TEXT("editor"), TEXT("inject_mouse") },
		{ TEXT("umg"), TEXT("act") },
		{ TEXT("qa"), TEXT("interact") },
	};
	for (const TPair<const TCHAR*, const TCHAR*>& Command : Commands)
	{
		bool bDeclared = false;
		for (const TSharedPtr<FJsonValue>& Entry :
			(*Domains)->GetObjectField(Command.Key)->GetArrayField(TEXT("commands")))
		{
			const TSharedPtr<FJsonObject> Info = Entry->AsObject();
			if (Info->GetStringField(TEXT("name")) != Command.Value)
			{
				continue;
			}
			for (const TSharedPtr<FJsonValue>& Param : Info->GetArrayField(TEXT("params")))
			{
				bDeclared |= Param->AsObject()->GetStringField(TEXT("name")) == TEXT("observe");
			}
		}
		TestTrue(*FString::Printf(TEXT("%s.%s declares observe"), Command.Key, Command.Value), bDeclared);
	}
	return true;
}

#endif
