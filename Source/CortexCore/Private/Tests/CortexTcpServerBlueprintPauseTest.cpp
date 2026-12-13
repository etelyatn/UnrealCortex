#include "Misc/AutomationTest.h"

#include "CoreGlobals.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformProcess.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Interfaces/IPv4/IPv4Endpoint.h"
#include "Containers/Ticker.h"
#include "CortexCommandRouter.h"
#include "CortexTcpServer.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

/**
 * Issue 351: while the Blueprint debugger holds the game thread in intra-frame debugging the core
 * ticker does not run; the debugger loop only pumps Slate. These tests drive the real TCP server over
 * real sockets with GIntraFrameDebuggingGameThread set. One test goes through the Slate pre-tick
 * delegate the server binds in Start(); the others call the server's own pre-tick handler so they never
 * reach another server living in the same process.
 */
namespace CortexTcpServerBlueprintPauseTestSupport
{
class FLineClient
{
public:
	explicit FLineClient(FSocket* InSocket)
		: Socket(InSocket)
	{
	}

	bool SendLine(const FString& Line)
	{
		const FTCHARToUTF8 Utf8(*Line);
		int32 BytesSent = 0;
		return Socket->Send(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length(), BytesSent)
			&& BytesSent == Utf8.Length();
	}

	/** Reads one newline-delimited frame. False on timeout. */
	bool ReceiveLine(double TimeoutSeconds, FString& OutLine)
	{
		const double Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
		for (;;)
		{
			const int32 NewlineIndex = BufferedText.Find(TEXT("\n"));
			if (NewlineIndex != INDEX_NONE)
			{
				OutLine = BufferedText.Left(NewlineIndex);
				BufferedText = BufferedText.Mid(NewlineIndex + 1);
				return true;
			}
			if (FPlatformTime::Seconds() >= Deadline)
			{
				return false;
			}

			uint32 PendingDataSize = 0;
			if (Socket->HasPendingData(PendingDataSize) && PendingDataSize > 0)
			{
				uint8 Buffer[8192];
				int32 BytesRead = 0;
				if (Socket->Recv(Buffer, sizeof(Buffer), BytesRead) && BytesRead > 0)
				{
					const FUTF8ToTCHAR Converter(reinterpret_cast<const ANSICHAR*>(Buffer), BytesRead);
					BufferedText += FString(Converter.Length(), Converter.Get());
					continue;
				}
			}
			FPlatformProcess::Sleep(0.01f);
		}
	}

private:
	FSocket* Socket = nullptr;
	FString BufferedText;
};

FSocket* ConnectClient(int32 Port)
{
	ISocketSubsystem* SocketSubsystem = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (SocketSubsystem == nullptr)
	{
		return nullptr;
	}
	FSocket* Socket = SocketSubsystem->CreateSocket(NAME_Stream, TEXT("CortexPauseTestClient"), false);
	if (Socket == nullptr)
	{
		return nullptr;
	}
	const FIPv4Endpoint Endpoint(FIPv4Address::InternalLoopback, Port);
	if (!Socket->Connect(*Endpoint.ToInternetAddr()))
	{
		SocketSubsystem->DestroySocket(Socket);
		return nullptr;
	}
	return Socket;
}

void DestroyClient(FSocket* Socket)
{
	if (Socket != nullptr)
	{
		ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
	}
}

bool ParseFrame(const FString& Line, TSharedPtr<FJsonObject>& OutObject)
{
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Line);
	return FJsonSerializer::Deserialize(Reader, OutObject) && OutObject.IsValid();
}

const TSharedPtr<FJsonObject>* FindObject(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
{
	const TSharedPtr<FJsonObject>* Value = nullptr;
	if (Object.IsValid() && Object->TryGetObjectField(Field, Value) && Value != nullptr)
	{
		return Value;
	}
	return nullptr;
}

FString StringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
{
	FString Value;
	if (Object.IsValid())
	{
		Object->TryGetStringField(Field, Value);
	}
	return Value;
}

/** The refusal's error object, or null when the frame is not a failed response. */
const TSharedPtr<FJsonObject>* FindError(const TSharedPtr<FJsonObject>& Frame)
{
	bool bSuccess = true;
	if (!Frame.IsValid() || !Frame->TryGetBoolField(TEXT("success"), bSuccess) || bSuccess)
	{
		return nullptr;
	}
	return FindObject(Frame, TEXT("error"));
}

/** Only get_status may run while paused in these tests, the way the router declares it. */
FCortexTcpServer::FPausedCommandPredicate GetStatusOnly()
{
	return [](const FString& Command) { return Command == TEXT("get_status"); };
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexTcpServerBlueprintPauseRefusesUnsafeTest,
	"Cortex.Core.TcpServer.BlueprintPause.RefusesUnsafeCommands",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexTcpServerBlueprintPauseRefusesUnsafeTest::RunTest(const FString& Parameters)
{
	using namespace CortexTcpServerBlueprintPauseTestSupport;
	(void)Parameters;

	if (!FSlateApplication::IsInitialized())
	{
		AddInfo(TEXT("Slate is not initialized; the intra-frame debugging path cannot be exercised"));
		return true;
	}

	constexpr int32 TestPort = 18761;
	TArray<FString> Dispatched;
	FCortexTcpServer Server;
	Server.SetPausedCommandPredicate(GetStatusOnly());
	const bool bStarted = Server.Start(TestPort,
		[&Dispatched](const FString& Command, const TSharedPtr<FJsonObject>&, FDeferredResponseCallback)
		{
			Dispatched.Add(Command);
			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("marker"), Command);
			return FCortexCommandRouter::Success(Data);
		});
	if (!TestTrue(TEXT("Server starts"), bStarted))
	{
		return true;
	}

	FSocket* ClientSocket = ConnectClient(TestPort);
	if (!TestNotNull(TEXT("Client connects"), ClientSocket))
	{
		Server.Stop();
		return true;
	}
	FPlatformProcess::Sleep(0.1f);

	FLineClient Client(ClientSocket);
	TestTrue(TEXT("Unsafe request is sent"),
		Client.SendLine(TEXT("{\"id\":\"unsafe\",\"command\":\"editor.example_command\"}\n")));
	TestTrue(TEXT("Safe request is sent"),
		Client.SendLine(TEXT("{\"id\":\"safe\",\"command\":\"get_status\"}\n")));

	// The delegate Start() bound: the debugger loop pumps Slate but never the core ticker.
	{
		TGuardValue<bool> PauseGuard(GIntraFrameDebuggingGameThread, true);
		FSlateApplication::Get().OnPreTick().Broadcast(0.016f);
	}

	FString UnsafeLine;
	FString SafeLine;
	TestTrue(TEXT("The refused command is answered while the debugger is paused"), Client.ReceiveLine(5.0, UnsafeLine));
	TestTrue(TEXT("A paused-safe command is answered while the debugger is paused"), Client.ReceiveLine(5.0, SafeLine));

	TSharedPtr<FJsonObject> Unsafe;
	if (TestTrue(TEXT("Unsafe response is JSON"), ParseFrame(UnsafeLine, Unsafe)))
	{
		const TSharedPtr<FJsonObject>* Error = FindError(Unsafe);
		if (TestNotNull(TEXT("Refusal is a failed response with an error object"), Error))
		{
			TestEqual(TEXT("Refusal code names the breakpoint"), StringField(*Error, TEXT("code")), FString(TEXT("BLUEPRINT_BREAKPOINT_HIT")));
			TestTrue(TEXT("Refusal message names the resume command"),
				StringField(*Error, TEXT("message")).Contains(TEXT("editor.resume_blueprint_debugger")));

			const TSharedPtr<FJsonObject>* Details = FindObject(*Error, TEXT("details"));
			if (TestNotNull(TEXT("Refusal carries details"), Details))
			{
				bool bPaused = false;
				(*Details)->TryGetBoolField(TEXT("paused"), bPaused);
				TestTrue(TEXT("Details report the pause"), bPaused);
				bool bDispatched = true;
				(*Details)->TryGetBoolField(TEXT("dispatched"), bDispatched);
				TestFalse(TEXT("A command refused before dispatch says it never ran, so it is safe to retry"), bDispatched);
				TestEqual(TEXT("Details name the refused command"),
					StringField(*Details, TEXT("command")), FString(TEXT("editor.example_command")));
			}
		}
		TestEqual(TEXT("Refusal keeps the request id"), StringField(Unsafe, TEXT("id")), FString(TEXT("unsafe")));
	}

	TSharedPtr<FJsonObject> Safe;
	if (TestTrue(TEXT("Safe response is JSON"), ParseFrame(SafeLine, Safe)))
	{
		bool bSuccess = false;
		Safe->TryGetBoolField(TEXT("success"), bSuccess);
		TestTrue(TEXT("A paused-safe command still succeeds"), bSuccess);
		const TSharedPtr<FJsonObject>* Data = FindObject(Safe, TEXT("data"));
		if (TestNotNull(TEXT("Safe response carries data"), Data))
		{
			TestEqual(TEXT("Safe command reached the dispatcher"), StringField(*Data, TEXT("marker")), FString(TEXT("get_status")));
		}
	}

	TestEqual(TEXT("Only the safe command reached the dispatcher"), Dispatched.Num(), 1);
	if (Dispatched.Num() == 1)
	{
		TestEqual(TEXT("The dispatched command is the safe one"), Dispatched[0], FString(TEXT("get_status")));
	}

	DestroyClient(ClientSocket);
	Server.Stop();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexTcpServerBlueprintPauseNamesLocationTest,
	"Cortex.Core.TcpServer.BlueprintPause.NamesPausedLocation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexTcpServerBlueprintPauseNamesLocationTest::RunTest(const FString& Parameters)
{
	using namespace CortexTcpServerBlueprintPauseTestSupport;
	(void)Parameters;

	constexpr int32 TestPort = 18764;
	FCortexTcpServer Server;
	const bool bStarted = Server.Start(TestPort,
		[](const FString&, const TSharedPtr<FJsonObject>&, FDeferredResponseCallback)
		{
			return FCortexCommandRouter::Success(MakeShared<FJsonObject>());
		});
	if (!TestTrue(TEXT("Server starts"), bStarted))
	{
		return true;
	}

	FSocket* ClientSocket = ConnectClient(TestPort);
	if (!TestNotNull(TEXT("Client connects"), ClientSocket))
	{
		Server.Stop();
		return true;
	}
	FPlatformProcess::Sleep(0.1f);
	FLineClient Client(ClientSocket);

	const auto Refuse = [&](const FString& Id, TSharedPtr<FJsonObject>& OutFrame)
	{
		Client.SendLine(FString::Printf(TEXT("{\"id\":\"%s\",\"command\":\"editor.run_python\"}\n"), *Id));
		{
			TGuardValue<bool> PauseGuard(GIntraFrameDebuggingGameThread, true);
			Server.OnSlatePreTick(0.016f);
		}
		FString Line;
		return Client.ReceiveLine(5.0, Line) && ParseFrame(Line, OutFrame);
	};

	TSharedPtr<FJsonObject> Frame;
	TestTrue(TEXT("Refusal without a provider arrives"), Refuse(TEXT("plain"), Frame));
	if (const TSharedPtr<FJsonObject>* Error = FindError(Frame))
	{
		TestEqual(TEXT("Without a provider the code is still the breakpoint code"),
			StringField(*Error, TEXT("code")), FString(TEXT("BLUEPRINT_BREAKPOINT_HIT")));
		const TSharedPtr<FJsonObject>* Details = FindObject(*Error, TEXT("details"));
		TestTrue(TEXT("Without a provider no location fields are invented"),
			Details != nullptr && !(*Details)->HasField(TEXT("blueprint_name")) && (*Details)->HasField(TEXT("command")));
	}
	else
	{
		AddError(TEXT("The refusal without a provider is a failed response"));
	}

	Server.SetPauseLocationProvider([]()
	{
		TSharedPtr<FJsonObject> Location = MakeShared<FJsonObject>();
		Location->SetStringField(TEXT("reason"), TEXT("breakpoint"));
		Location->SetStringField(TEXT("blueprint_path"), TEXT("/Game/Blueprints/BP_Foo.BP_Foo"));
		Location->SetStringField(TEXT("blueprint_name"), TEXT("BP_Foo"));
		Location->SetStringField(TEXT("graph_name"), TEXT("EventGraph"));
		Location->SetStringField(TEXT("node_name"), TEXT("K2Node_Event_0"));
		Location->SetStringField(TEXT("node_title"), TEXT("Event BeginPlay"));
		return Location;
	});
	TestTrue(TEXT("Refusal with a breakpoint location arrives"), Refuse(TEXT("located"), Frame));
	if (const TSharedPtr<FJsonObject>* Error = FindError(Frame))
	{
		const FString Message = StringField(*Error, TEXT("message"));
		TestTrue(TEXT("Message says breakpoint"), Message.Contains(TEXT("at a Blueprint breakpoint")));
		TestTrue(TEXT("Message names the Blueprint"), Message.Contains(TEXT("BP_Foo")));
		TestTrue(TEXT("Message names the node"), Message.Contains(TEXT("Event BeginPlay")));
		TestTrue(TEXT("Message names the graph"), Message.Contains(TEXT("EventGraph")));
		const TSharedPtr<FJsonObject>* Details = FindObject(*Error, TEXT("details"));
		if (TestNotNull(TEXT("Details are present"), Details))
		{
			TestEqual(TEXT("Details carry the Blueprint path"),
				StringField(*Details, TEXT("blueprint_path")), FString(TEXT("/Game/Blueprints/BP_Foo.BP_Foo")));
			TestEqual(TEXT("Details carry the node name"), StringField(*Details, TEXT("node_name")), FString(TEXT("K2Node_Event_0")));
			TestEqual(TEXT("Details carry the reason"), StringField(*Details, TEXT("reason")), FString(TEXT("breakpoint")));
		}
	}

	// A pause that is not a breakpoint (a break-on-exception stop, a step) must not claim to be one.
	Server.ClearPauseLocationProvider();
	Server.SetPauseLocationProvider([]()
	{
		TSharedPtr<FJsonObject> Location = MakeShared<FJsonObject>();
		Location->SetStringField(TEXT("reason"), TEXT("debugger_pause"));
		Location->SetStringField(TEXT("blueprint_name"), TEXT("BP_Foo"));
		return Location;
	});
	TestTrue(TEXT("Refusal for a non-breakpoint pause arrives"), Refuse(TEXT("other"), Frame));
	if (const TSharedPtr<FJsonObject>* Error = FindError(Frame))
	{
		const FString Message = StringField(*Error, TEXT("message"));
		TestTrue(TEXT("A non-breakpoint pause is named as the debugger"), Message.Contains(TEXT("in the Blueprint debugger")));
		TestFalse(TEXT("A non-breakpoint pause is not called a breakpoint"), Message.Contains(TEXT("at a Blueprint breakpoint")));
	}

	DestroyClient(ClientSocket);
	Server.Stop();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexTcpServerBlueprintPauseAnswersInFlightTest,
	"Cortex.Core.TcpServer.BlueprintPause.AnswersInFlightAndSuppressesLateResult",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexTcpServerBlueprintPauseAnswersInFlightTest::RunTest(const FString& Parameters)
{
	using namespace CortexTcpServerBlueprintPauseTestSupport;
	(void)Parameters;

	constexpr int32 TestPort = 18762;
	FCortexTcpServer Server;
	int32 DispatchedCount = 0;
	const bool bStarted = Server.Start(TestPort,
		[&Server, &DispatchedCount](const FString&, const TSharedPtr<FJsonObject>&, FDeferredResponseCallback)
		{
			++DispatchedCount;
			// The real pause happens inside the dispatcher; the debugger's nested loop then pumps Slate.
			{
				TGuardValue<bool> PauseGuard(GIntraFrameDebuggingGameThread, true);
				Server.OnSlatePreTick(0.016f);
			}

			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetBoolField(TEXT("late"), true);
			return FCortexCommandRouter::Success(Data);
		});
	if (!TestTrue(TEXT("Server starts"), bStarted))
	{
		return true;
	}

	FSocket* ClientSocket = ConnectClient(TestPort);
	if (!TestNotNull(TEXT("Client connects"), ClientSocket))
	{
		Server.Stop();
		return true;
	}
	FPlatformProcess::Sleep(0.1f);

	FLineClient Client(ClientSocket);
	TestTrue(TEXT("Request is sent"),
		Client.SendLine(TEXT("{\"id\":\"inflight\",\"command\":\"test.block\"}\n")));

	FTSTicker::GetCoreTicker().Tick(0.016f);

	FString FirstLine;
	TestTrue(TEXT("The in-flight request is answered while paused"), Client.ReceiveLine(5.0, FirstLine));

	TSharedPtr<FJsonObject> First;
	if (TestTrue(TEXT("Response is JSON"), ParseFrame(FirstLine, First)))
	{
		const TSharedPtr<FJsonObject>* Error = FindError(First);
		if (TestNotNull(TEXT("The in-flight request is reported as failed"), Error))
		{
			TestEqual(TEXT("In-flight refusal names the breakpoint"),
				StringField(*Error, TEXT("code")), FString(TEXT("BLUEPRINT_BREAKPOINT_HIT")));
			const TSharedPtr<FJsonObject>* Details = FindObject(*Error, TEXT("details"));
			bool bDispatched = false;
			if (Details != nullptr)
			{
				(*Details)->TryGetBoolField(TEXT("dispatched"), bDispatched);
			}
			TestTrue(TEXT("An in-flight command is marked dispatched: it keeps running and must not be retried blindly"), bDispatched);
			TestTrue(TEXT("The message warns against a blind retry"),
				StringField(*Error, TEXT("message")).Contains(TEXT("not cancelled")));
		}
		TestEqual(TEXT("In-flight refusal keeps the request id"), StringField(First, TEXT("id")), FString(TEXT("inflight")));
	}

	TestEqual(TEXT("The blocked command ran once"), DispatchedCount, 1);

	FTSTicker::GetCoreTicker().Tick(0.016f);
	FString LateLine;
	TestFalse(TEXT("The late real result is suppressed after the paused refusal"), Client.ReceiveLine(0.3, LateLine));

	DestroyClient(ClientSocket);
	Server.Stop();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexTcpServerBlueprintPauseInFlightDeferredResultTest,
	"Cortex.Core.TcpServer.BlueprintPause.InFlightDeferredResultIsSuppressed",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexTcpServerBlueprintPauseInFlightDeferredResultTest::RunTest(const FString& Parameters)
{
	using namespace CortexTcpServerBlueprintPauseTestSupport;
	(void)Parameters;

	constexpr int32 TestPort = 18765;
	FCortexTcpServer Server;
	FDeferredResponseCallback Retained;
	const bool bStarted = Server.Start(TestPort,
		[&Server, &Retained](const FString&, const TSharedPtr<FJsonObject>&, FDeferredResponseCallback Callback)
		{
			Retained = MoveTemp(Callback);
			{
				TGuardValue<bool> PauseGuard(GIntraFrameDebuggingGameThread, true);
				Server.OnSlatePreTick(0.016f);
			}
			// The command that paused answers "deferred" once the debugger resumes.
			FCortexCommandResult Deferred;
			Deferred.bIsDeferred = true;
			return Deferred;
		});
	if (!TestTrue(TEXT("Server starts"), bStarted))
	{
		return true;
	}

	FSocket* ClientSocket = ConnectClient(TestPort);
	if (!TestNotNull(TEXT("Client connects"), ClientSocket))
	{
		Server.Stop();
		return true;
	}
	FPlatformProcess::Sleep(0.1f);

	FLineClient Client(ClientSocket);
	TestTrue(TEXT("Request is sent"), Client.SendLine(TEXT("{\"id\":\"slow\",\"command\":\"test.slow\"}\n")));
	FTSTicker::GetCoreTicker().Tick(0.016f);

	FString RefusalLine;
	TestTrue(TEXT("The request is refused while paused"), Client.ReceiveLine(5.0, RefusalLine));
	TSharedPtr<FJsonObject> Refusal;
	if (TestTrue(TEXT("Refusal is JSON"), ParseFrame(RefusalLine, Refusal)))
	{
		TestNotNull(TEXT("Refusal is a failed response"), FindError(Refusal));
		TestFalse(TEXT("The refusal is not a deferred ack"), Refusal->HasField(TEXT("status")) && StringField(Refusal, TEXT("status")) == TEXT("deferred"));
	}

	// The command resumes later and completes: that result must not become a second frame.
	TestTrue(TEXT("The deferred callback was retained"), Retained.IsSet());
	if (Retained)
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetBoolField(TEXT("late"), true);
		Retained(FCortexCommandRouter::Success(Data));
	}
	FTSTicker::GetCoreTicker().Tick(0.016f);
	FString ExtraLine;
	TestFalse(TEXT("No deferred ack or completion follows the refusal"), Client.ReceiveLine(0.3, ExtraLine));

	DestroyClient(ClientSocket);
	Server.Stop();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexTcpServerBlueprintPauseAnswersDeferredTest,
	"Cortex.Core.TcpServer.BlueprintPause.AnswersPendingDeferred",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexTcpServerBlueprintPauseAnswersDeferredTest::RunTest(const FString& Parameters)
{
	using namespace CortexTcpServerBlueprintPauseTestSupport;
	(void)Parameters;

	constexpr int32 TestPort = 18763;
	FCortexTcpServer Server;
	FDeferredResponseCallback Retained;
	const bool bStarted = Server.Start(TestPort,
		[&Retained](const FString&, const TSharedPtr<FJsonObject>&, FDeferredResponseCallback Callback)
		{
			Retained = MoveTemp(Callback);
			FCortexCommandResult Deferred;
			Deferred.bIsDeferred = true;
			return Deferred;
		});
	if (!TestTrue(TEXT("Server starts"), bStarted))
	{
		return true;
	}

	FSocket* ClientSocket = ConnectClient(TestPort);
	if (!TestNotNull(TEXT("Client connects"), ClientSocket))
	{
		Server.Stop();
		return true;
	}
	FPlatformProcess::Sleep(0.1f);

	FLineClient Client(ClientSocket);
	TestTrue(TEXT("Request is sent"), Client.SendLine(TEXT("{\"id\":\"deferred\",\"command\":\"test.slow\"}\n")));
	FTSTicker::GetCoreTicker().Tick(0.016f);

	FString AckLine;
	if (TestTrue(TEXT("Deferred ack arrives"), Client.ReceiveLine(5.0, AckLine)))
	{
		TSharedPtr<FJsonObject> Ack;
		if (TestTrue(TEXT("Ack is JSON"), ParseFrame(AckLine, Ack)))
		{
			TestEqual(TEXT("Ack reports deferred"), StringField(Ack, TEXT("status")), FString(TEXT("deferred")));
		}
	}
	TestTrue(TEXT("The deferred callback was retained"), Retained.IsSet());

	{
		TGuardValue<bool> PauseGuard(GIntraFrameDebuggingGameThread, true);
		Server.OnSlatePreTick(0.016f);
	}

	FString PausedLine;
	TestTrue(TEXT("The pending deferred request is answered while paused"), Client.ReceiveLine(5.0, PausedLine));
	TSharedPtr<FJsonObject> Paused;
	if (TestTrue(TEXT("Paused answer is JSON"), ParseFrame(PausedLine, Paused)))
	{
		TestEqual(TEXT("Paused answer completes the deferred request"),
			StringField(Paused, TEXT("status")), FString(TEXT("complete")));
		const TSharedPtr<FJsonObject>* Error = FindError(Paused);
		if (TestNotNull(TEXT("Paused answer is a failed response"), Error))
		{
			TestEqual(TEXT("Deferred refusal names the breakpoint"),
				StringField(*Error, TEXT("code")), FString(TEXT("BLUEPRINT_BREAKPOINT_HIT")));
		}
		TestEqual(TEXT("Deferred refusal keeps the request id"), StringField(Paused, TEXT("id")), FString(TEXT("deferred")));
	}

	// A completion that arrives after the paused refusal must not add a second frame.
	if (Retained)
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetBoolField(TEXT("late"), true);
		Retained(FCortexCommandRouter::Success(Data));
	}
	FTSTicker::GetCoreTicker().Tick(0.016f);
	FString LateLine;
	TestFalse(TEXT("The late deferred completion is suppressed"), Client.ReceiveLine(0.3, LateLine));

	DestroyClient(ClientSocket);
	Server.Stop();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexTcpServerBlueprintPauseBufferSurvivesTest,
	"Cortex.Core.TcpServer.BlueprintPause.PipelinedRequestSurvivesSocketPromotion",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexTcpServerBlueprintPauseBufferSurvivesTest::RunTest(const FString& Parameters)
{
	using namespace CortexTcpServerBlueprintPauseTestSupport;
	(void)Parameters;

	constexpr int32 TestPort = 18766;
	constexpr int32 ExtraConnections = 24;
	FCortexTcpServer Server;
	TArray<FSocket*> ExtraSockets;
	TArray<FString> Dispatched;
	const bool bStarted = Server.Start(TestPort,
		[&Server, &ExtraSockets, &Dispatched](const FString& Command, const TSharedPtr<FJsonObject>&, FDeferredResponseCallback)
		{
			Dispatched.Add(Command);
			if (Command == TEXT("test.block"))
			{
				// New clients connect while the game thread is paused; promoting them grows the per-socket
				// receive buffer map this request's own bytes live in.
				for (int32 Index = 0; Index < ExtraConnections; ++Index)
				{
					if (FSocket* Extra = ConnectClient(TestPort))
					{
						ExtraSockets.Add(Extra);
					}
				}
				FPlatformProcess::Sleep(0.3f);
				TGuardValue<bool> PauseGuard(GIntraFrameDebuggingGameThread, true);
				Server.OnSlatePreTick(0.016f);
			}
			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("marker"), Command);
			return FCortexCommandRouter::Success(Data);
		});
	if (!TestTrue(TEXT("Server starts"), bStarted))
	{
		return true;
	}

	FSocket* ClientSocket = ConnectClient(TestPort);
	if (!TestNotNull(TEXT("Client connects"), ClientSocket))
	{
		Server.Stop();
		return true;
	}
	FPlatformProcess::Sleep(0.1f);

	FLineClient Client(ClientSocket);
	// Both requests arrive in one read: the second is still in the buffer when the first one pauses. The
	// paused pass consumes it (and refuses it); the blocked frame must then look the buffer up again, because
	// promoting the extra sockets relocated the array it started from. A stale reference would find the
	// already-consumed line again and answer it a second time.
	TestTrue(TEXT("Pipelined requests are sent"), Client.SendLine(
		TEXT("{\"id\":\"first\",\"command\":\"test.block\"}\n{\"id\":\"second\",\"command\":\"test.after\"}\n")));
	FTSTicker::GetCoreTicker().Tick(0.016f);

	FString FirstLine;
	FString SecondLine;
	TestTrue(TEXT("The paused request is answered"), Client.ReceiveLine(5.0, FirstLine));
	TestTrue(TEXT("The request pipelined behind it is answered too"), Client.ReceiveLine(5.0, SecondLine));

	TSharedPtr<FJsonObject> First;
	if (TestTrue(TEXT("First frame is JSON"), ParseFrame(FirstLine, First)))
	{
		TestEqual(TEXT("First frame belongs to the paused request"), StringField(First, TEXT("id")), FString(TEXT("first")));
		TestNotNull(TEXT("First frame is the breakpoint refusal"), FindError(First));
	}
	TSharedPtr<FJsonObject> Second;
	if (TestTrue(TEXT("Second frame is JSON"), ParseFrame(SecondLine, Second)))
	{
		TestEqual(TEXT("Second frame belongs to the pipelined request"), StringField(Second, TEXT("id")), FString(TEXT("second")));
		const TSharedPtr<FJsonObject>* Error = FindError(Second);
		if (TestNotNull(TEXT("The pipelined request is refused while paused"), Error))
		{
			const TSharedPtr<FJsonObject>* Details = FindObject(*Error, TEXT("details"));
			bool bDispatched = true;
			if (Details != nullptr)
			{
				(*Details)->TryGetBoolField(TEXT("dispatched"), bDispatched);
			}
			TestFalse(TEXT("It never ran, so it is safe to retry"), bDispatched);
		}
	}

	// Nothing may be left to answer a third time, now or on a later tick.
	FTSTicker::GetCoreTicker().Tick(0.016f);
	FString ExtraLine;
	TestFalse(TEXT("No third frame follows"), Client.ReceiveLine(0.4, ExtraLine));
	TestEqual(TEXT("Only the blocked request reached the dispatcher"), Dispatched.Num(), 1);
	for (const TPair<FSocket*, TArray<uint8>>& Buffer : Server.ReceiveBuffers)
	{
		TestTrue(TEXT("Every receive buffer is drained"), Buffer.Value.IsEmpty());
	}

	for (FSocket* Extra : ExtraSockets)
	{
		DestroyClient(Extra);
	}
	DestroyClient(ClientSocket);
	Server.Stop();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexTcpServerBlueprintPauseServesBlockedSocketTest,
	"Cortex.Core.TcpServer.BlueprintPause.BlockedRequestSocketIsServedWhilePaused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexTcpServerBlueprintPauseServesBlockedSocketTest::RunTest(const FString& Parameters)
{
	using namespace CortexTcpServerBlueprintPauseTestSupport;
	(void)Parameters;

	// The shipped MCP client keeps one connection: after the paused request is refused, its follow-up
	// (resume, list) travels on that same socket and must be read while the request is still blocked.
	constexpr int32 TestPort = 18767;
	FCortexTcpServer Server;
	Server.SetPausedCommandPredicate(GetStatusOnly());
	TArray<FString> Dispatched;
	FLineClient* BlockedClient = nullptr;
	const bool bStarted = Server.Start(TestPort,
		[&Server, &Dispatched, &BlockedClient](const FString& Command, const TSharedPtr<FJsonObject>&, FDeferredResponseCallback)
		{
			Dispatched.Add(Command);
			if (Command == TEXT("test.block") && BlockedClient != nullptr)
			{
				TGuardValue<bool> PauseGuard(GIntraFrameDebuggingGameThread, true);
				Server.OnSlatePreTick(0.016f);

				// The client got its refusal and now talks on the same connection, while the debugger still holds the game thread.
				BlockedClient->SendLine(TEXT("{\"id\":\"follow_safe\",\"command\":\"get_status\"}\n"));
				BlockedClient->SendLine(TEXT("{\"id\":\"follow_unsafe\",\"command\":\"editor.run_python\"}\n"));
				FPlatformProcess::Sleep(0.1f);
				Server.OnSlatePreTick(0.016f);
			}
			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("marker"), Command);
			return FCortexCommandResult(FCortexCommandRouter::Success(Data));
		});
	if (!TestTrue(TEXT("Server starts"), bStarted))
	{
		return true;
	}

	FSocket* ClientSocket = ConnectClient(TestPort);
	if (!TestNotNull(TEXT("Client connects"), ClientSocket))
	{
		Server.Stop();
		return true;
	}
	FPlatformProcess::Sleep(0.1f);

	FLineClient Client(ClientSocket);
	BlockedClient = &Client;
	TestTrue(TEXT("Request is sent"), Client.SendLine(TEXT("{\"id\":\"blocked\",\"command\":\"test.block\"}\n")));
	FTSTicker::GetCoreTicker().Tick(0.016f);

	TSharedPtr<FJsonObject> Frames[3];
	for (int32 Index = 0; Index < 3; ++Index)
	{
		FString Line;
		if (!TestTrue(*FString::Printf(TEXT("Frame %d arrives"), Index + 1), Client.ReceiveLine(5.0, Line)) || !ParseFrame(Line, Frames[Index]))
		{
			DestroyClient(ClientSocket);
			Server.Stop();
			return true;
		}
	}

	TestEqual(TEXT("1: the blocked request is answered first"), StringField(Frames[0], TEXT("id")), FString(TEXT("blocked")));
	TestNotNull(TEXT("1: as a breakpoint refusal"), FindError(Frames[0]));
	TestEqual(TEXT("2: the paused-safe follow-up is answered on the same socket"), StringField(Frames[1], TEXT("id")), FString(TEXT("follow_safe")));
	bool bSafeSucceeded = false;
	Frames[1]->TryGetBoolField(TEXT("success"), bSafeSucceeded);
	TestTrue(TEXT("2: and it ran"), bSafeSucceeded);
	TestEqual(TEXT("3: the unsafe follow-up is answered on the same socket"), StringField(Frames[2], TEXT("id")), FString(TEXT("follow_unsafe")));
	TestNotNull(TEXT("3: as a refusal"), FindError(Frames[2]));

	// The blocked request's own late result must still be dropped after the nested dispatch on its socket.
	FTSTicker::GetCoreTicker().Tick(0.016f);
	FString ExtraLine;
	TestFalse(TEXT("No fourth frame: the late result of the blocked request stays suppressed"), Client.ReceiveLine(0.4, ExtraLine));
	TestEqual(TEXT("Dispatched: the blocked request and the safe follow-up"), Dispatched.Num(), 2);

	DestroyClient(ClientSocket);
	Server.Stop();
	return true;
}
