#include "Misc/AutomationTest.h"
#include "Containers/Ticker.h"
#include "CortexCommandRouter.h"
#include "CortexCoreCommandHandler.h"
#include "CortexTcpServer.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "ICortexDomainHandler.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Interfaces/IPv4/IPv4Endpoint.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	/** Stands in for the domains a chain drives: "t" test steps, "editor" log cursor, "qa" waits. */
	class FCortexChainTestHandler : public ICortexDomainHandler
	{
	public:
		/** Commands in dispatch order, as "name" plus the received params. */
		TArray<FString> Calls;
		TArray<TSharedPtr<FJsonObject>> CallParams;
		TArray<FDeferredResponseCallback> Deferred;
		int32 LogCursor = 100;
		/** When bound, the client id each command was dispatched for. */
		TFunction<uint32()> ClientIdProbe;
		TArray<uint32> CallClientIds;

		virtual FCortexCommandResult Execute(
			const FString& Command,
			const TSharedPtr<FJsonObject>& Params,
			FDeferredResponseCallback DeferredCallback) override
		{
			if (Command == TEXT("get_recent_logs"))
			{
				TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
				Data->SetNumberField(TEXT("latest_cursor"), LogCursor);
				return FCortexCommandRouter::Success(Data);
			}

			Calls.Add(Command);
			if (ClientIdProbe)
			{
				CallClientIds.Add(ClientIdProbe());
			}
			CallParams.Add(Params);
			++LogCursor;

			if (Command == TEXT("fail"))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue, TEXT("step failed on purpose"));
			}
			if (Command == TEXT("later"))
			{
				Deferred.Add(MoveTemp(DeferredCallback));
				FCortexCommandResult Result;
				Result.bIsDeferred = true;
				return Result;
			}

			// Every other command replies with its "data" param, or a fixed value.
			const TSharedPtr<FJsonObject>* Data = nullptr;
			if (Params.IsValid() && Params->TryGetObjectField(TEXT("data"), Data))
			{
				return FCortexCommandRouter::Success(*Data);
			}
			TSharedPtr<FJsonObject> Reply = MakeShared<FJsonObject>();
			Reply->SetNumberField(TEXT("value"), 7);
			return FCortexCommandRouter::Success(Reply);
		}

		virtual TArray<FCortexCommandInfo> GetSupportedCommands() const override
		{
			return { FCortexCommandInfo{ TEXT("later"), TEXT("Answers later") }
				.Optional(TEXT("observe"), TEXT("object"), TEXT("Report what changed")) };
		}
	};

	struct FCortexChainHarness
	{
		FCortexCommandRouter Router;
		TSharedRef<FCortexChainTestHandler> Handler = MakeShared<FCortexChainTestHandler>();
		TOptional<FCortexCommandResult> Final;
		int32 Answers = 0;

		FCortexChainHarness()
		{
			Router.RegisterDomain(TEXT("t"), TEXT("Test"), TEXT("1.0.0"), Handler);
			Router.RegisterDomain(TEXT("editor"), TEXT("Editor"), TEXT("1.0.0"), Handler);
			Router.RegisterDomain(TEXT("qa"), TEXT("QA"), TEXT("1.0.0"), Handler);
		}

		FCortexCommandResult Start(const TCHAR* ParamsJson)
		{
			TSharedPtr<FJsonObject> Params;
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(FString(ParamsJson));
			FJsonSerializer::Deserialize(Reader, Params);
			return Router.Execute(TEXT("run_steps"), Params, [this](FCortexCommandResult Result)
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

		void TickUntilAnswered()
		{
			for (int32 Index = 0; Index < 50 && !Final.IsSet(); ++Index)
			{
				Tick();
			}
		}

		const TSharedPtr<FJsonObject> Entry(int32 Index) const
		{
			return Final->Data->GetArrayField(TEXT("results"))[Index]->AsObject();
		}

		int32 EntryCount() const
		{
			return Final->Data->GetArrayField(TEXT("results")).Num();
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainOrderTest,
	"Cortex.Core.StepChain.RunsStepsInOrderOnSeparateTicks",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainOrderTest::RunTest(const FString& Parameters)
{
	FCortexChainHarness Chain;
	const FCortexCommandResult Accepted = Chain.Start(
		TEXT("{\"steps\":[{\"command\":\"t.first\"},{\"command\":\"t.second\"}]}"));

	TestTrue(TEXT("run_steps is deferred"), Accepted.bIsDeferred);
	TestTrue(TEXT("Transport wait covers the default 60 s budget"), Accepted.DeferredTimeoutSeconds > 60.0);
	TestEqual(TEXT("Nothing runs inside the call"), Chain.Handler->Calls.Num(), 0);

	Chain.Tick();
	TestEqual(TEXT("One step per tick"), Chain.Handler->Calls.Num(), 1);

	Chain.TickUntilAnswered();
	if (!TestTrue(TEXT("Chain answers"), Chain.Final.IsSet()))
	{
		return true;
	}
	TestTrue(TEXT("Order is kept"), Chain.Handler->Calls == TArray<FString>({ TEXT("first"), TEXT("second") }));
	TestTrue(TEXT("Envelope succeeds"), Chain.Final->bSuccess);
	TestTrue(TEXT("succeeded"), Chain.Final->Data->GetBoolField(TEXT("succeeded")));
	TestFalse(TEXT("timed_out"), Chain.Final->Data->GetBoolField(TEXT("timed_out")));
	TestEqual(TEXT("count"), Chain.Final->Data->GetIntegerField(TEXT("count")), 2);
	TestEqual(TEXT("total_steps"), Chain.Final->Data->GetIntegerField(TEXT("total_steps")), 2);
	TestEqual(TEXT("Entry command"), Chain.Entry(1)->GetStringField(TEXT("command")), FString(TEXT("t.second")));
	TestEqual(TEXT("Entry data"), Chain.Entry(1)->GetObjectField(TEXT("data"))->GetIntegerField(TEXT("value")), 7);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainDeferredTest,
	"Cortex.Core.StepChain.WaitsForDeferredStep",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainDeferredTest::RunTest(const FString& Parameters)
{
	FCortexChainHarness Chain;
	Chain.Start(TEXT("{\"steps\":[{\"command\":\"t.later\"},{\"command\":\"t.after\"}]}"));
	Chain.Tick(5);
	TestEqual(TEXT("Next step waits for the deferred answer"), Chain.Handler->Calls.Num(), 1);

	if (!TestEqual(TEXT("Deferred step holds a callback"), Chain.Handler->Deferred.Num(), 1))
	{
		return true;
	}
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("late"), TEXT("yes"));
	Chain.Handler->Deferred[0](FCortexCommandRouter::Success(Data));
	Chain.TickUntilAnswered();

	if (!TestTrue(TEXT("Chain answers"), Chain.Final.IsSet()))
	{
		return true;
	}
	TestEqual(TEXT("Deferred data is kept"),
		Chain.Entry(0)->GetObjectField(TEXT("data"))->GetStringField(TEXT("late")), FString(TEXT("yes")));
	TestTrue(TEXT("succeeded"), Chain.Final->Data->GetBoolField(TEXT("succeeded")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainStopOnErrorTest,
	"Cortex.Core.StepChain.StopOnError",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainStopOnErrorTest::RunTest(const FString& Parameters)
{
	{
		FCortexChainHarness Chain;
		Chain.Start(TEXT("{\"steps\":[{\"command\":\"t.fail\"},{\"command\":\"t.after\"}]}"));
		Chain.TickUntilAnswered();
		if (!TestTrue(TEXT("Chain answers"), Chain.Final.IsSet()))
		{
			return true;
		}
		TestEqual(TEXT("Default stops at the failure"), Chain.Handler->Calls.Num(), 1);
		TestEqual(TEXT("Only the dispatched step has an entry"), Chain.EntryCount(), 1);
		TestFalse(TEXT("succeeded"), Chain.Final->Data->GetBoolField(TEXT("succeeded")));
		TestEqual(TEXT("failed_index"), Chain.Final->Data->GetIntegerField(TEXT("failed_index")), 0);
		TestEqual(TEXT("Error code is kept"),
			Chain.Entry(0)->GetStringField(TEXT("error_code")), CortexErrorCodes::InvalidValue);
	}
	{
		FCortexChainHarness Chain;
		Chain.Start(TEXT("{\"stop_on_error\":false,\"steps\":[{\"command\":\"t.fail\"},{\"command\":\"t.after\"}]}"));
		Chain.TickUntilAnswered();
		if (!TestTrue(TEXT("Chain answers"), Chain.Final.IsSet()))
		{
			return true;
		}
		TestEqual(TEXT("All steps run"), Chain.EntryCount(), 2);
		TestFalse(TEXT("succeeded"), Chain.Final->Data->GetBoolField(TEXT("succeeded")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainUnsatisfiedTest,
	"Cortex.Core.StepChain.UnsatisfiedRepliesFailTheStep",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainUnsatisfiedTest::RunTest(const FString& Parameters)
{
	struct FCase
	{
		const TCHAR* Command;
		const TCHAR* Data;
		FString Code;
	};
	const FCase Cases[] = {
		{ TEXT("qa.wait_for"), TEXT("{\"condition_met\":false}"), CortexErrorCodes::ConditionTimeout },
		{ TEXT("qa.assert_state"), TEXT("{\"passed\":false}"), CortexErrorCodes::AssertionFailed },
		{ TEXT("qa.move_to"), TEXT("{\"arrived\":false}"), CortexErrorCodes::NavigationFailed },
		{ TEXT("t.act"), TEXT("{\"refused\":true}"), CortexErrorCodes::InteractionFailed },
	};

	for (const FCase& Case : Cases)
	{
		FCortexChainHarness Chain;
		Chain.Start(*FString::Printf(
			TEXT("{\"steps\":[{\"command\":\"%s\",\"params\":{\"data\":%s}},{\"command\":\"t.after\"}]}"),
			Case.Command, Case.Data));
		Chain.TickUntilAnswered();
		if (!TestTrue(TEXT("Chain answers"), Chain.Final.IsSet()))
		{
			continue;
		}
		TestEqual(FString::Printf(TEXT("%s stops the chain"), Case.Command), Chain.EntryCount(), 1);
		TestFalse(TEXT("Entry failed"), Chain.Entry(0)->GetBoolField(TEXT("success")));
		TestEqual(FString::Printf(TEXT("%s error code"), Case.Command),
			Chain.Entry(0)->GetStringField(TEXT("error_code")), Case.Code);
		TestTrue(TEXT("Reply data is kept"), Chain.Entry(0)->HasField(TEXT("data")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainWaitAndRefTest,
	"Cortex.Core.StepChain.WaitStepLogCursorAndRefs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainWaitAndRefTest::RunTest(const FString& Parameters)
{
	FCortexChainHarness Chain;
	Chain.Start(TEXT(
		"{\"steps\":["
		"{\"wait\":{\"type\":\"log_contains\",\"text\":\"boot\"}},"
		"{\"command\":\"t.act\"},"
		"{\"wait\":{\"type\":\"log_contains\",\"text\":\"clicked\"}},"
		"{\"wait\":{\"type\":\"log_contains\",\"text\":\"saved\",\"since_cursor\":3}},"
		"{\"command\":\"t.use\",\"params\":{\"from\":\"$steps[1].data.value\"}}"
		"]}"));
	Chain.TickUntilAnswered();
	if (!TestTrue(TEXT("Chain answers"), Chain.Final.IsSet()) || !TestEqual(TEXT("All steps ran"), Chain.EntryCount(), 5))
	{
		return true;
	}

	TestEqual(TEXT("A wait step runs qa.wait_for"),
		Chain.Entry(0)->GetStringField(TEXT("command")), FString(TEXT("qa.wait_for")));
	TestEqual(TEXT("A wait before any command reads from the chain start"),
		Chain.Handler->CallParams[0]->GetIntegerField(TEXT("since_cursor")), 100);
	// The wait at index 0 advanced the fake log to 101 before t.act was dispatched.
	TestEqual(TEXT("A wait reads from before the preceding action"),
		Chain.Handler->CallParams[2]->GetIntegerField(TEXT("since_cursor")), 101);
	TestEqual(TEXT("A caller's cursor is kept"),
		Chain.Handler->CallParams[3]->GetIntegerField(TEXT("since_cursor")), 3);
	TestEqual(TEXT("$steps refs resolve"),
		Chain.Handler->CallParams[4]->GetIntegerField(TEXT("from")), 7);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainRefusalTest,
	"Cortex.Core.StepChain.RefusesBadShapesBeforeRunning",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainRefusalTest::RunTest(const FString& Parameters)
{
	const TCHAR* const BadRequests[] = {
		TEXT("{}"),
		TEXT("{\"steps\":[]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"t.b\",\"wait\":{\"type\":\"delay\"}}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"batch\"}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"batch_query\"}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"core.batch_query\"}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"run_steps\"}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"core.run_steps\"}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"core.batch\"}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"automation.run_tests\"}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"replay.start_replay\"}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"core.validate_assets\",\"params\":{\"fix\":true}}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"}],\"stop_on_error\":\"no\"}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"}],\"timeout_seconds\":0}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"}],\"timeout_seconds\":601}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"}],\"rollback_on_error\":true}"),
	};
	for (const TCHAR* Request : BadRequests)
	{
		FCortexChainHarness Chain;
		const FCortexCommandResult Refused = Chain.Start(Request);
		TestFalse(FString::Printf(TEXT("Refused: %s"), Request), Refused.bSuccess);
		TestFalse(TEXT("Not deferred"), Refused.bIsDeferred);
		Chain.Tick(3);
		TestEqual(TEXT("Nothing ran"), Chain.Handler->Calls.Num(), 0);
	}

	FCortexChainHarness NoCallback;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> Step = MakeShared<FJsonObject>();
	Step->SetStringField(TEXT("command"), TEXT("t.a"));
	Params->SetArrayField(TEXT("steps"), { MakeShared<FJsonValueObject>(Step) });
	const FCortexCommandResult Refused = NoCallback.Router.Execute(TEXT("run_steps"), Params);
	TestEqual(TEXT("run_steps needs a deferred transport"), Refused.ErrorCode, CortexErrorCodes::InvalidOperation);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainBudgetTest,
	"Cortex.Core.StepChain.BudgetAnswersWithPartialResults",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainBudgetTest::RunTest(const FString& Parameters)
{
	FCortexChainHarness Chain;
	const FCortexCommandResult Accepted = Chain.Start(TEXT(
		"{\"timeout_seconds\":0.1,\"stop_on_error\":false,"
		"\"steps\":[{\"command\":\"t.first\"},{\"command\":\"t.later\"},{\"command\":\"t.after\"}]}"));
	TestTrue(TEXT("Transport wait covers the budget"),
		Accepted.DeferredTimeoutSeconds > 0.1 && Accepted.DeferredTimeoutSeconds < 30.0);
	Chain.Tick(3);
	FPlatformProcess::Sleep(0.15f);
	Chain.TickUntilAnswered();
	if (!TestTrue(TEXT("Chain answers"), Chain.Final.IsSet()))
	{
		return true;
	}
	TestTrue(TEXT("timed_out"), Chain.Final->Data->GetBoolField(TEXT("timed_out")));
	TestFalse(TEXT("succeeded"), Chain.Final->Data->GetBoolField(TEXT("succeeded")));
	TestEqual(TEXT("Finished and running steps are listed"), Chain.EntryCount(), 2);
	TestEqual(TEXT("Running step is a timeout"),
		Chain.Entry(1)->GetStringField(TEXT("error_code")), CortexErrorCodes::Timeout);

	if (TestEqual(TEXT("Deferred step holds a callback"), Chain.Handler->Deferred.Num(), 1))
	{
		Chain.Handler->Deferred[0](FCortexCommandRouter::Success(MakeShared<FJsonObject>()));
	}
	Chain.Tick(3);
	TestEqual(TEXT("A late step answer is ignored"), Chain.Answers, 1);
	TestEqual(TEXT("No step runs after the budget"), Chain.Handler->Calls.Num(), 2);
	return true;
}

namespace
{
	/** A real server dispatching to a router of its own, with one client that sends a single run_steps request. */
	struct FCortexChainServerHarness
	{
		FCortexChainHarness Chain;
		FCortexTcpServer Server;
		FSocket* Client = nullptr;
		FString Received;
		bool bDisconnected = false;

		bool Connect(const char* Request)
		{
			Chain.Router.SetTcpServer(&Server);
			Chain.Handler->ClientIdProbe = [this]() { return Server.GetDispatchingClientId(); };
			Server.SetClientDisconnectCallback([this](const uint32) { bDisconnected = true; });
			if (!Server.Start(0, [this](const FString& Command, const TSharedPtr<FJsonObject>& Params, FDeferredResponseCallback Callback)
				{
					return Chain.Router.Execute(Command, Params, MoveTemp(Callback));
				}))
			{
				return false;
			}
			ISocketSubsystem* const Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
			Client = Sockets->CreateSocket(NAME_Stream, TEXT("CortexChainTestClient"), false);
			const FIPv4Endpoint Endpoint(FIPv4Address::InternalLoopback, Server.GetBoundPort());
			int32 BytesSent = 0;
			return Client != nullptr && Client->Connect(*Endpoint.ToInternetAddr())
				&& Client->Send(reinterpret_cast<const uint8*>(Request), FCStringAnsi::Strlen(Request), BytesSent);
		}

		void Read()
		{
			uint32 Pending = 0;
			while (Client != nullptr && Client->HasPendingData(Pending))
			{
				TArray<uint8> Bytes;
				Bytes.SetNumZeroed(Pending + 1);
				int32 BytesRead = 0;
				if (!Client->Recv(Bytes.GetData(), Pending, BytesRead) || BytesRead <= 0)
				{
					return;
				}
				Bytes[BytesRead] = 0;
				Received += UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()));
			}
		}

		void TickUntil(TFunctionRef<bool()> Condition)
		{
			const double Deadline = FPlatformTime::Seconds() + 3.0;
			while (!Condition() && FPlatformTime::Seconds() < Deadline)
			{
				FTSTicker::GetCoreTicker().Tick(0.016f);
				FPlatformProcess::Sleep(0.01f);
				Read();
			}
		}

		void CloseClient()
		{
			if (Client != nullptr)
			{
				Client->Close();
				ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Client);
				Client = nullptr;
			}
		}

		~FCortexChainServerHarness()
		{
			CloseClient();
			Chain.Router.SetTcpServer(nullptr);
			Server.Stop();
		}
	};

	/** No request id: the chain must not depend on the client sending one. */
	const char* const ServedChainRequest =
		"{\"command\":\"run_steps\",\"params\":{\"steps\":[{\"command\":\"t.later\"},{\"command\":\"t.after\"}]}}\n";
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainServedTest,
	"Cortex.Core.StepChain.ServedRequestKeepsItsClientAndAnswersOnce",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainServedTest::RunTest(const FString& Parameters)
{
	FCortexChainServerHarness Served;
	if (!TestTrue(TEXT("The client sends the request"), Served.Connect(ServedChainRequest)))
	{
		return true;
	}
	Served.TickUntil([&]() { return Served.Chain.Handler->Deferred.Num() == 1; });
	if (!TestEqual(TEXT("The first step is waiting"), Served.Chain.Handler->Deferred.Num(), 1))
	{
		return true;
	}
	Served.Chain.Handler->Deferred[0](FCortexCommandRouter::Success(MakeShared<FJsonObject>()));
	Served.TickUntil([&]() { return Served.Received.Contains(TEXT("\"succeeded\":true")); });

	TestTrue(TEXT("The server waits longer than the chain's own budget"),
		Served.Received.Contains(TEXT("\"timeout_seconds\":65")));
	TestTrue(TEXT("The whole chain answers"), Served.Received.Contains(TEXT("\"succeeded\":true")));
	if (TestEqual(TEXT("Both steps ran"), Served.Chain.Handler->CallClientIds.Num(), 2))
	{
		TestTrue(TEXT("The first step runs for the client"), Served.Chain.Handler->CallClientIds[0] != 0);
		TestEqual(TEXT("A later step runs for the same client"),
			Served.Chain.Handler->CallClientIds[1], Served.Chain.Handler->CallClientIds[0]);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainRetiredTest,
	"Cortex.Core.StepChain.RetiredRequestRunsNoLaterStep",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainRetiredTest::RunTest(const FString& Parameters)
{
	for (const bool bStopServer : { false, true })
	{
		FCortexChainServerHarness Served;
		if (!TestTrue(TEXT("The client sends the request"), Served.Connect(ServedChainRequest)))
		{
			continue;
		}
		Served.TickUntil([&]() { return Served.Chain.Handler->Deferred.Num() == 1; });
		if (!TestEqual(TEXT("The first step is waiting"), Served.Chain.Handler->Deferred.Num(), 1))
		{
			continue;
		}
		if (bStopServer)
		{
			Served.Server.Stop();
		}
		else
		{
			Served.CloseClient();
			Served.TickUntil([&]() { return Served.bDisconnected; });
		}
		Served.Chain.Handler->Deferred[0](FCortexCommandRouter::Success(MakeShared<FJsonObject>()));
		Served.Chain.Tick(3);
		TestEqual(bStopServer ? TEXT("A stopped server ends the chain") : TEXT("A disconnect ends the chain"),
			Served.Chain.Handler->Calls.Num(), 1);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainRetiredObserveTest,
	"Cortex.Core.StepChain.RetiredRequestEndsAnObservedStep",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainRetiredObserveTest::RunTest(const FString& Parameters)
{
	FCortexChainServerHarness Served;
	if (!TestTrue(TEXT("The client sends the request"), Served.Connect(
		"{\"command\":\"run_steps\",\"params\":{\"steps\":[{\"command\":\"t.later\",\"params\":{\"observe\":{\"wait\":{\"type\":\"delay\"}}}}]}}\n")))
	{
		return true;
	}
	Served.TickUntil([&]() { return Served.Chain.Handler->Deferred.Num() == 1; });
	if (!TestEqual(TEXT("The observed command is waiting"), Served.Chain.Handler->Deferred.Num(), 1))
	{
		return true;
	}
	const int32 Calls = Served.Chain.Handler->Calls.Num();
	Served.CloseClient();
	Served.TickUntil([&]() { return Served.bDisconnected; });
	Served.Chain.Handler->Deferred[0](FCortexCommandRouter::Success(MakeShared<FJsonObject>()));
	Served.Chain.Tick(3);
	TestEqual(TEXT("No wait runs for a client that left"), Served.Chain.Handler->Calls.Num(), Calls);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainDeclaredTest,
	"Cortex.Core.StepChain.Declared",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainDeclaredTest::RunTest(const FString& Parameters)
{
	const TArray<FCortexCommandInfo> Commands = FCortexCoreCommandHandler(nullptr).GetSupportedCommands();
	const FCortexCommandInfo* RunSteps = Commands.FindByPredicate(
		[](const FCortexCommandInfo& Info) { return Info.Name == TEXT("run_steps"); });
	if (!TestNotNull(TEXT("core declares run_steps"), RunSteps))
	{
		return true;
	}

	TArray<FString> Declared;
	for (const FCortexParamInfo& Param : RunSteps->Params)
	{
		Declared.Add(Param.Name + (Param.bRequired ? TEXT("*") : TEXT("")));
	}
	TestEqual(TEXT("Declared params"),
		FString::Join(Declared, TEXT(",")), FString(TEXT("steps*,stop_on_error,timeout_seconds")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainExpectMetTest,
	"Cortex.Core.StepChain.ExpectMet",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainExpectMetTest::RunTest(const FString& Parameters)
{
	FCortexChainHarness Chain;
	Chain.Start(TEXT(
		"{\"steps\":[{\"command\":\"t.read\",\"params\":{\"data\":{\"health\":100,\"ratio\":0.1,\"name\":\"Sword\","
		"\"alive\":true,\"none\":null,\"items\":[{\"id\":\"a\",\"at\":[1,2,3]}],\"weapon\":{\"ammo\":5}}},"
		"\"expect\":{\"health\":100,\"ratio\":0.10000001,\"name\":\"Sword\",\"alive\":true,\"none\":null,"
		"\"items.0.id\":\"a\",\"items\":[{\"id\":\"a\",\"at\":[1,2,3]}],\"weapon\":{\"ammo\":5.00001}}},"
		"{\"command\":\"t.next\"},"
		"{\"command\":\"t.same\",\"expect\":{\"value\":\"$steps[1].data.value\"}}]}"));
	Chain.TickUntilAnswered();

	if (!TestTrue(TEXT("Chain answers"), Chain.Final.IsSet()))
	{
		return true;
	}
	TestTrue(TEXT("succeeded"), Chain.Final->Data->GetBoolField(TEXT("succeeded")));
	TestEqual(TEXT("All steps run"), Chain.EntryCount(), 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainExpectUnmetTest,
	"Cortex.Core.StepChain.ExpectUnmetStopsTheChain",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainExpectUnmetTest::RunTest(const FString& Parameters)
{
	{
		FCortexChainHarness Chain;
		Chain.Start(TEXT(
			"{\"steps\":[{\"command\":\"t.read\",\"params\":{\"data\":{\"health\":100}},\"expect\":{\"health\":50}},"
			"{\"command\":\"t.after\"}]}"));
		Chain.TickUntilAnswered();
		if (!TestTrue(TEXT("Chain answers"), Chain.Final.IsSet()))
		{
			return true;
		}
		TestEqual(TEXT("The chain stops at the unmet step"), Chain.Handler->Calls.Num(), 1);
		TestFalse(TEXT("succeeded"), Chain.Final->Data->GetBoolField(TEXT("succeeded")));
		const TSharedPtr<FJsonObject> Entry = Chain.Entry(0);
		TestFalse(TEXT("Step failed"), Entry->GetBoolField(TEXT("success")));
		TestEqual(TEXT("Code"), Entry->GetStringField(TEXT("error_code")), CortexErrorCodes::AssertionFailed);
		TestEqual(TEXT("The reply data is kept"), Entry->GetObjectField(TEXT("data"))->GetIntegerField(TEXT("health")), 100);
		const TSharedPtr<FJsonObject> Details = Entry->GetObjectField(TEXT("details"));
		TestEqual(TEXT("path"), Details->GetStringField(TEXT("path")), FString(TEXT("health")));
		TestEqual(TEXT("expected"), Details->GetIntegerField(TEXT("expected")), 50);
		TestEqual(TEXT("actual"), Details->GetIntegerField(TEXT("actual")), 100);
	}

	// A path that is not there, a text that only looks like the number, and a whole array that differs.
	const TCHAR* const Unmet[] = {
		TEXT("{\"weapon.name\":\"x\"}"),
		TEXT("{\"items.1\":\"b\"}"),
		TEXT("{\"items.x\":\"a\"}"),
		TEXT("{\"code\":7}"),
		TEXT("{\"items\":[\"a\",\"b\"]}"),
	};
	for (const TCHAR* Expect : Unmet)
	{
		FCortexChainHarness Chain;
		const FString Request = FString::Printf(
			TEXT("{\"steps\":[{\"command\":\"t.read\",\"params\":{\"data\":{\"code\":\"7\",\"items\":[\"a\"]}},\"expect\":%s}]}"),
			Expect);
		Chain.Start(*Request);
		Chain.TickUntilAnswered();
		if (!TestTrue(Expect, Chain.Final.IsSet()))
		{
			continue;
		}
		TestEqual(Expect, Chain.Entry(0)->GetStringField(TEXT("error_code")), CortexErrorCodes::AssertionFailed);
		if (Chain.Entry(0)->HasField(TEXT("details")))
		{
			const bool bMissing = FCString::Strstr(Expect, TEXT("weapon")) != nullptr
				|| FCString::Strstr(Expect, TEXT("items.")) != nullptr;
			TestEqual(Expect, Chain.Entry(0)->GetObjectField(TEXT("details"))->HasField(TEXT("actual")), !bMissing);
		}
		else
		{
			AddError(FString::Printf(TEXT("No details for %s"), Expect));
		}
	}

	// A bad reference fails the step before it runs.
	{
		FCortexChainHarness Chain;
		Chain.Start(TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"t.b\",\"expect\":{\"value\":\"$steps[5].data.value\"}}]}"));
		Chain.TickUntilAnswered();
		if (TestTrue(TEXT("Chain answers"), Chain.Final.IsSet()))
		{
			TestEqual(TEXT("The step is not dispatched"), Chain.Handler->Calls.Num(), 1);
			TestEqual(TEXT("Ref error"),
				Chain.Entry(1)->GetStringField(TEXT("error_code")), CortexErrorCodes::BatchRefResolutionFailed);
		}
	}

	// A command that failed reports its own error.
	{
		FCortexChainHarness Chain;
		Chain.Start(TEXT("{\"steps\":[{\"command\":\"t.fail\",\"expect\":{\"value\":1}}]}"));
		Chain.TickUntilAnswered();
		if (TestTrue(TEXT("Chain answers"), Chain.Final.IsSet()))
		{
			TestEqual(TEXT("Command error is kept"),
				Chain.Entry(0)->GetStringField(TEXT("error_code")), CortexErrorCodes::InvalidValue);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStepChainExpectShapeTest,
	"Cortex.Core.StepChain.ExpectShape",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStepChainExpectShapeTest::RunTest(const FString& Parameters)
{
	const TCHAR* const Refused[] = {
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"wait\":{\"type\":\"delay\"},\"expect\":{\"condition_met\":true}}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"t.b\",\"expect\":{}}]}"),
		TEXT("{\"steps\":[{\"command\":\"t.a\"},{\"command\":\"t.b\",\"expect\":true}]}"),
	};
	for (const TCHAR* Request : Refused)
	{
		FCortexChainHarness Chain;
		const FCortexCommandResult Result = Chain.Start(Request);
		TestFalse(Request, Result.bSuccess);
		TestEqual(Request, Result.ErrorCode, CortexErrorCodes::InvalidField);
		Chain.Tick(2);
		TestEqual(Request, Chain.Handler->Calls.Num(), 0);
	}
	return true;
}

#endif
