
#include "CortexTcpServer.h"
#include "CortexCoreModule.h"
#include "CortexCommandRouter.h"
#include "CortexFileUtils.h"
#include "CortexSettings.h"
#include "Common/TcpListener.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "Containers/Ticker.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformProcess.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Misc/App.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Misc/ScopeLock.h"

FCortexTcpServer::FCortexTcpServer()
{
}

FCortexTcpServer::~FCortexTcpServer()
{
	Stop();
}

void FCortexTcpServer::CleanupStalePortFiles()
{
	TArray<FString> PortFiles;
	IFileManager::Get().FindFiles(
		PortFiles,
		*(FPaths::ProjectSavedDir() / TEXT("CortexPort-*.txt")),
		true,
		false);

	const uint32 OurPID = FPlatformProcess::GetCurrentProcessId();

	for (const FString& Filename : PortFiles)
	{
		// Parse PID from filename: CortexPort-{PID}.txt
		FString PIDString = Filename;
		if (!PIDString.RemoveFromStart(TEXT("CortexPort-")) ||
			!PIDString.RemoveFromEnd(TEXT(".txt")))
		{
			continue;
		}

		const uint32 FilePID = FCString::Atoi(*PIDString);
		if (FilePID == 0 || FilePID == OurPID)
		{
			continue;
		}

		// Only delete when we can positively determine the process is not running.
		if (FPlatformProcess::IsApplicationRunning(FilePID))
		{
			continue;
		}

		const FString FullPath = FPaths::ProjectSavedDir() / Filename;
		IFileManager::Get().Delete(*FullPath);
		IFileManager::Get().Delete(*(FullPath + TEXT(".tmp")));
		UE_LOG(LogCortex, Log, TEXT("Cleaned up stale port file: %s (PID %u no longer running)"),
			*Filename,
			FilePID);
	}
}

bool FCortexTcpServer::Start(int32 StartPort, FCommandDispatcher InDispatcher)
{
	if (bRunning)
	{
		UE_LOG(LogCortex, Warning, TEXT("TCP server is already running"));
		return false;
	}

	CleanupStalePortFiles();

	CommandDispatcher = MoveTemp(InDispatcher);

	for (int32 Port = StartPort; Port < StartPort + 100; ++Port)
	{
		FIPv4Endpoint ListenEndpoint(FIPv4Address::InternalLoopback, Port);

		// Disable SO_REUSEADDR so bind() fails when another editor already owns this port.
		// On Linux this can also reject TIME_WAIT ports; the auto-increment range mitigates it.
		Listener = MakeUnique<FTcpListener>(ListenEndpoint, FTimespan::FromMilliseconds(100), false);
		Listener->OnConnectionAccepted().BindRaw(this, &FCortexTcpServer::HandleConnectionAccepted);

		if (Listener->IsActive())
		{
			bRunning = true;
			AliveToken = MakeShared<bool>(true);
			BoundPort = Port;
			if (FSocket* ListenSocket = Listener->GetSocket())
			{
				TSharedRef<FInternetAddr> LocalAddress =
					ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->CreateInternetAddr();
				ListenSocket->GetAddress(*LocalAddress);
				BoundPort = LocalAddress->GetPort();
			}

			// Write JSON port file for MCP server auto-discovery
			{
				TSharedRef<FJsonObject> PortInfo = MakeShared<FJsonObject>();
				PortInfo->SetNumberField(TEXT("port"), BoundPort);
				PortInfo->SetNumberField(TEXT("pid"), FPlatformProcess::GetCurrentProcessId());
				PortInfo->SetStringField(TEXT("project"), FApp::GetProjectName());

				FString UProjectPath = FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath());
				UProjectPath.ReplaceInline(TEXT("\\"), TEXT("/"));
				PortInfo->SetStringField(TEXT("project_path"), UProjectPath);
				PortInfo->SetStringField(TEXT("started_at"), FDateTime::UtcNow().ToIso8601());

				FString JsonString;
				TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
					TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&JsonString);
				FJsonSerializer::Serialize(PortInfo, Writer);

				const uint32 CurrentPID = FPlatformProcess::GetCurrentProcessId();
				PortFilePath = FPaths::ProjectSavedDir() / FString::Printf(TEXT("CortexPort-%u.txt"), CurrentPID);
				FCortexFileUtils::AtomicWriteFile(PortFilePath, JsonString);

				UE_LOG(LogCortex, Log, TEXT("Wrote port file: %s (port %d, pid %u)"),
					*PortFilePath,
					BoundPort,
					CurrentPID);
			}

			LastTickTime.Store(FPlatformTime::Seconds());

			TickDelegateHandle = FTSTicker::GetCoreTicker().AddTicker(
				FTickerDelegate::CreateLambda([this](float DeltaTime) -> bool
				{
					if (bRunning)
					{
						const double Now = FPlatformTime::Seconds();
						const double PrevTick = LastTickTime.Load();
						const double Gap = Now - PrevTick;
						LastTickTime.Store(Now);

						if (Gap > StallWarningThresholdSeconds && PrevTick > 0.0)
						{
							bool bHasPendingSocket = false;
							{
								FScopeLock Lock(&PendingSocketsCS);
								bHasPendingSocket = !PendingClientSockets.IsEmpty();
							}

							bool bHasQueuedWork = bHasPendingSocket || !PendingDeferred.IsEmpty();
							if (!bHasQueuedWork)
							{
								for (const TPair<FSocket*, TArray<uint8>>& Buffer : ReceiveBuffers)
								{
									uint32 PendingDataSize = 0;
									if (!Buffer.Value.IsEmpty()
										|| (Buffer.Key != nullptr && Buffer.Key->HasPendingData(PendingDataSize) && PendingDataSize > 0))
									{
										bHasQueuedWork = true;
										break;
									}
								}
							}

							if (bHasQueuedWork)
							{
								UE_LOG(LogCortex, Warning,
									TEXT("Game thread stall detected: %.1fs since last tick. "
										 "Client connection, incoming data, or deferred work was pending during this period."),
									Gap);
							}
						}

						PromotePendingSockets();

						ProcessClientData();
						CheckDeferredTimeouts();
					}
					return bRunning;
				}),
				0.0f
			);

			// The debugger's nested loop pumps Slate but not the core ticker, so a request would
			// otherwise sit unread for as long as a Blueprint breakpoint holds the game thread.
			if (FSlateApplication::IsInitialized())
			{
				SlatePreTickHandle = FSlateApplication::Get().OnPreTick().AddRaw(this, &FCortexTcpServer::OnSlatePreTick);
			}

			UE_LOG(LogCortex, Log, TEXT("TCP server listening on 127.0.0.1:%d"), BoundPort);
			return true;
		}

		Listener.Reset();
	}

	UE_LOG(LogCortex, Error, TEXT("Failed to bind TCP server on ports %d-%d"),
		StartPort, StartPort + 99);
	return false;
}

void FCortexTcpServer::Stop()
{
	if (!bRunning)
	{
		return;
	}

	bRunning = false;
	// Invalidates every deferred callback this run handed out; handlers may still hold them.
	AliveToken.Reset();
	BoundPort = 0;

	if (!PortFilePath.IsEmpty())
	{
		IFileManager::Get().Delete(*PortFilePath);
		IFileManager::Get().Delete(*(PortFilePath + TEXT(".tmp")));
		PortFilePath.Empty();
	}

	if (TickDelegateHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(TickDelegateHandle);
		TickDelegateHandle.Reset();
	}
	if (SlatePreTickHandle.IsValid())
	{
		if (FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().OnPreTick().Remove(SlatePreTickHandle);
		}
		SlatePreTickHandle.Reset();
	}
	// Join the accept thread before draining its cross-thread queue.
	Listener.Reset();

	TArray<FSocket*> PendingSockets;
	{
		FScopeLock Lock(&PendingSocketsCS);
		PendingSockets = MoveTemp(PendingClientSockets);
	}
	for (FSocket* Socket : PendingSockets)
	{
		if (Socket != nullptr)
		{
			Socket->Close();
			ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
		}
	}

	for (FSocket* Socket : ClientSockets)
	{
		if (Socket != nullptr)
		{
			Socket->Close();
			ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
		}
	}
	ClientSockets.Empty();
	PendingClientDisconnects.Empty();
	ReceiveBuffers.Empty();
	ClientInfos.Empty();
	ClientIds.Empty();
	InFlightRequests.Empty();
	PendingResponses.Empty();
	PendingDeferred.Empty();
	UE_LOG(LogCortex, Log, TEXT("TCP server stopped"));
}

void FCortexTcpServer::SetClientDisconnectCallback(FClientDisconnectCallback Callback)
{
	ClientDisconnectCallback = MoveTemp(Callback);
}

int32 FCortexTcpServer::GetBoundPort() const
{
	return BoundPort;
}

int32 FCortexTcpServer::GetClientCount() const
{
	return ClientSockets.Num();
}

bool CortexProjectPathsMatch(const FString& A, const FString& B)
{
	const auto Normalize = [](const FString& In)
	{
		FString Out = FPaths::ConvertRelativePathToFull(In);
		FPaths::NormalizeFilename(Out);
		FPaths::RemoveDuplicateSlashes(Out);
		while (Out.EndsWith(TEXT("/")))
		{
			Out.LeftChopInline(1);
		}
		return Out;
	};
	return !A.IsEmpty() && !B.IsEmpty() && Normalize(A).Equals(Normalize(B), ESearchCase::IgnoreCase);
}

TArray<FCortexClientInfo> FCortexTcpServer::GetClientInfos() const
{
	TArray<FCortexClientInfo> Infos;
	Infos.Reserve(ClientSockets.Num());
	for (FSocket* Socket : ClientSockets)
	{
		const FCortexClientInfo* Info = ClientInfos.Find(Socket);
		Infos.Add(Info != nullptr ? *Info : FCortexClientInfo());
	}
	return Infos;
}

FCortexCommandResult FCortexTcpServer::HandleClientHello(FSocket* InClientSocket, const TSharedPtr<FJsonObject>& Params)
{
	FCortexClientInfo Info;
	if (Params.IsValid())
	{
		// Display-only strings: bound them so a misbehaving client cannot flood the editor UI.
		constexpr int32 MaxFieldLength = 260;
		const auto ReadField = [&Params](const TCHAR* Name, FString& Out)
		{
			if (Params->TryGetStringField(Name, Out))
			{
				Out.LeftInline(MaxFieldLength);
			}
		};
		ReadField(TEXT("client"), Info.Client);
		ReadField(TEXT("harness"), Info.Harness);
		ReadField(TEXT("project_path"), Info.ProjectPath);
		int32 Pid = 0;
		if (Params->TryGetNumberField(TEXT("pid"), Pid))
		{
			Info.Pid = Pid;
		}
	}
	UE_LOG(LogCortex, Log, TEXT("Client hello: %s (%s) pid=%d project_path=%s"),
		*Info.Client, *Info.Harness, Info.Pid, *Info.ProjectPath);
	ClientInfos.Add(InClientSocket, MoveTemp(Info));
	return FCortexCommandRouter::Success(MakeShared<FJsonObject>());
}

bool FCortexTcpServer::IsRunning() const
{
	return bRunning;
}

bool FCortexTcpServer::HandleConnectionAccepted(FSocket* InClientSocket, const FIPv4Endpoint& ClientEndpoint)
{
	if (InClientSocket == nullptr)
	{
		return false;
	}

	if (!InClientSocket->SetNonBlocking(true))
	{
		UE_LOG(LogCortex, Warning, TEXT("Failed to make client socket nonblocking; rejecting connection from %s"),
			*ClientEndpoint.ToString());
		return false;
	}

	UE_LOG(LogCortex, Log, TEXT("Client connected from %s"), *ClientEndpoint.ToString());
	FScopeLock Lock(&PendingSocketsCS);
	PendingClientSockets.Add(InClientSocket);
	return true;
}

void FCortexTcpServer::ProcessClientData()
{
	// A Blueprint breakpoint is holding the game thread: only the paused pass may touch the sockets.
	if (GIntraFrameDebuggingGameThread)
	{
		ProcessClientDataWhilePaused();
		return;
	}

	if (ClientSockets.Num() == 0)
	{
		return;
	}

	// Iterate in reverse so we can safely remove disconnected clients.
	for (int32 Index = ClientSockets.Num() - 1; Index >= 0; --Index)
	{
		FSocket* Socket = ClientSockets[Index];
		if (PendingClientDisconnects.Contains(Socket))
		{
			DestroyClientSocket(Socket);
			ClientSockets.RemoveAt(Index);
			continue;
		}

		if (!FlushPendingResponses(Socket))
		{
			DestroyClientSocket(Socket);
			ClientSockets.RemoveAt(Index);
			continue;
		}

		// Preserve response ordering and bound queued output to in-flight work for this client.
		if (PendingResponses.Contains(Socket))
		{
			continue;
		}

		if (!ProcessSingleClient(Socket))
		{
			DestroyClientSocket(Socket);
			ClientSockets.RemoveAt(Index);
		}
	}
}

bool FCortexTcpServer::ProcessSingleClient(FSocket* InClientSocket)
{
	if (InClientSocket == nullptr)
	{
		return false;
	}

	// Check connection state
	ESocketConnectionState ConnectionState = InClientSocket->GetConnectionState();
	if (ConnectionState == SCS_ConnectionError)
	{
		UE_LOG(LogCortex, Log, TEXT("Client disconnected"));
		return false;
	}

	TArray<uint8>& ClientBuffer = ReceiveBuffers.FindOrAdd(InClientSocket);
	bool bPeerClosed = false;
	if (ClientBuffer.Find(static_cast<uint8>('\n')) == INDEX_NONE)
	{
		// Read until the socket would block, bounded per tick. Recv reports a closed or failed peer as
		// false; HasPendingData cannot, because a gracefully closed socket is readable with 0 bytes.
		int32 TotalBytesRead = 0;
		while (TotalBytesRead < MaxMessageSize)
		{
			const int32 PreviousNum = ClientBuffer.Num();
			ClientBuffer.AddUninitialized(ReceiveBufferSize);
			int32 BytesRead = 0;
			const bool bReceived = InClientSocket->Recv(ClientBuffer.GetData() + PreviousNum, ReceiveBufferSize, BytesRead);
			ClientBuffer.SetNum(PreviousNum + FMath::Max(BytesRead, 0), EAllowShrinking::No);
			if (!bReceived)
			{
				UE_LOG(LogCortex, Log, TEXT("Client disconnected"));
				bPeerClosed = true;
				break;
			}
			if (BytesRead <= 0)
			{
				break;
			}
			TotalBytesRead += BytesRead;
		}
	}

	const auto RejectOversizedRequest = [this, InClientSocket]()
	{
		UE_LOG(LogCortex, Log, TEXT("Client request exceeds MaxMessageSize (%d bytes); closing the connection"), MaxMessageSize);
		const FCortexCommandResult LimitError = FCortexCommandRouter::Error(
			CortexErrorCodes::LimitExceeded,
			FString::Printf(TEXT("Request exceeds the %d-byte message limit"), MaxMessageSize));
		SendResponse(InClientSocket, FCortexCommandRouter::ResultToJson(LimitError, 0.0));
		return false;
	};

	// A dispatcher can pause on a breakpoint, and the paused pass may then add sockets to ReceiveBuffers,
	// which relocates the array this client's bytes live in. Look the buffer up again after every dispatch.
	const auto Buffer = [this, InClientSocket]() -> TArray<uint8>&
	{
		return ReceiveBuffers.FindOrAdd(InClientSocket);
	};

	// Process complete lines (delimited by \n)
	int32 NewlineIndex = INDEX_NONE;
	while ((NewlineIndex = Buffer().Find(static_cast<uint8>('\n'))) != INDEX_NONE)
	{
		if (NewlineIndex > MaxMessageSize)
		{
			return RejectOversizedRequest();
		}

		// Decode whole lines only: a multi-byte UTF-8 character may span two reads.
		const FUTF8ToTCHAR Converter(reinterpret_cast<const ANSICHAR*>(Buffer().GetData()), NewlineIndex);
		FString Line(Converter.Length(), Converter.Get());
		Buffer().RemoveAt(0, NewlineIndex + 1);

		Line.TrimStartAndEndInline();
		if (Line.IsEmpty())
		{
			continue;
		}

		// Parse JSON
		TSharedPtr<FJsonObject> RequestJson;
		TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Line);

		if (!FJsonSerializer::Deserialize(Reader, RequestJson) || !RequestJson.IsValid())
		{
			UE_LOG(LogCortex, Warning, TEXT("Failed to parse JSON: %s"), *Line);
			FCortexCommandResult ParseError = FCortexCommandRouter::Error(
				TEXT("PARSE_ERROR"),
				TEXT("Failed to parse JSON request")
			);
			if (!SendResponse(InClientSocket, FCortexCommandRouter::ResultToJson(ParseError, 0.0)))
			{
				return false;
			}
			if (PendingResponses.Contains(InClientSocket))
			{
				return true;
			}
			continue;
		}

		// Extract command
		FString Command;
		if (!RequestJson->TryGetStringField(TEXT("command"), Command))
		{
			UE_LOG(LogCortex, Warning, TEXT("JSON missing 'command' field: %s"), *Line);
			FCortexCommandResult MissingCmd = FCortexCommandRouter::Error(
				TEXT("MISSING_COMMAND"),
				TEXT("JSON request missing 'command' field")
			);
			FString MissingCommandRequestId;
			RequestJson->TryGetStringField(TEXT("id"), MissingCommandRequestId);
			if (!SendResponse(InClientSocket, FCortexCommandRouter::ResultToJson(MissingCmd, 0.0, MissingCommandRequestId)))
			{
				return false;
			}
			if (PendingResponses.Contains(InClientSocket))
			{
				return true;
			}
			continue;
		}

		FString RequestId;
		RequestJson->TryGetStringField(TEXT("id"), RequestId);

		// Extract params (optional)
		const TSharedPtr<FJsonObject>* ParamsPtr = nullptr;
		TSharedPtr<FJsonObject> Params;
		if (RequestJson->TryGetObjectField(TEXT("params"), ParamsPtr) && ParamsPtr != nullptr)
		{
			Params = *ParamsPtr;
		}

		// Verbose logging: log incoming command
		const bool bLogCommands = UCortexSettings::Get()->bLogCommands;
		if (bLogCommands)
		{
			FString ParamsString;
			if (Params.IsValid())
			{
				TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
					TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&ParamsString);
				FJsonSerializer::Serialize(Params.ToSharedRef(), Writer);
			}
			constexpr int32 MaxParamsLength = 200;
			if (ParamsString.Len() > MaxParamsLength)
			{
				ParamsString = ParamsString.Left(MaxParamsLength) + TEXT("...");
			}
			UE_LOG(LogCortex, Log, TEXT("[Cortex] <- %s %s"), *Command, *ParamsString);
		}

		// Execute command with timing
		const double StartTime = FPlatformTime::Seconds();
		const int32 DeferredId = NextDeferredId++;
		FCortexCommandResult Result;
		bool bAnsweredWhilePaused = false;
		if (GIntraFrameDebuggingGameThread && !IsCommandSafeWhilePaused(Command))
		{
			Result = MakePauseRefusal(Command, false);
		}
		else
		{
			// The paused pass also serves the socket whose own request is blocked (the shipped client reuses one
			// connection for its follow-up resume), so this dispatch can be nested inside that request's dispatch:
			// set the outer record aside and put it back, or its answered flag would be lost and the late result
			// of the blocked request would become a second frame.
			FInFlightRequest Outer;
			const bool bHadOuter = InFlightRequests.RemoveAndCopyValue(InClientSocket, Outer);
			FInFlightRequest& InFlight = InFlightRequests.Add(InClientSocket);
			InFlight.RequestId = RequestId;
			InFlight.Command = Command;
			const TGuardValue<uint32> DispatchingClientGuard(DispatchingClientId, ClientIds.FindRef(InClientSocket));
			const TGuardValue<int32> DispatchingDeferredGuard(DispatchingDeferredId, DeferredId);

			// client_hello is per-connection state, so it is handled here instead of by the router.
			Result = Command == TEXT("client_hello")
				? HandleClientHello(InClientSocket, Params)
				: CommandDispatcher(
					Command,
					Params,
					[this, WeakAliveToken = TWeakPtr<bool>(AliveToken), DeferredId](FCortexCommandResult DeferredResult)
					{
						// Handlers keep this callback in tickers, timers and PIE state that outlive Stop().
						if (WeakAliveToken.IsValid())
						{
							SendDeferredResponse(DeferredId, DeferredResult);
						}
					});

			FInFlightRequest Finished;
			if (InFlightRequests.RemoveAndCopyValue(InClientSocket, Finished))
			{
				bAnsweredWhilePaused = Finished.bAnsweredWhilePaused;
			}
			if (bHadOuter)
			{
				InFlightRequests.Add(InClientSocket, MoveTemp(Outer));
			}
		}
		if (bAnsweredWhilePaused)
		{
			// The paused pass already told the client this request failed; a second frame would desync it.
			UE_LOG(LogCortex, Log, TEXT("Command '%s' returned after the Blueprint debugger paused it; dropping its result"), *Command);
			continue;
		}
		const double EndTime = FPlatformTime::Seconds();
		const double TimingMs = (EndTime - StartTime) * 1000.0;
		const double TimingSeconds = EndTime - StartTime;

		if (TimingSeconds > CommandTimeoutWarningSeconds)
		{
			UE_LOG(LogCortex, Warning, TEXT("Command '%s' took %.1fs (threshold: %.0fs)"), *Command, TimingSeconds, CommandTimeoutWarningSeconds);
		}

		// Verbose logging: log command result
		if (bLogCommands)
		{
			if (Result.bSuccess)
			{
				// Try to find a countable array in the result data
				int32 ResultCount = -1;
				if (Result.Data.IsValid())
				{
					for (const auto& Pair : Result.Data->Values)
					{
						if (Pair.Value.IsValid() && Pair.Value->Type == EJson::Array)
						{
							ResultCount = Pair.Value->AsArray().Num();
							break;
						}
					}
				}

				if (ResultCount >= 0)
				{
					UE_LOG(LogCortex, Log, TEXT("[Cortex] -> SUCCESS (%.1fms, %d results)"), TimingMs, ResultCount);
				}
				else
				{
					UE_LOG(LogCortex, Log, TEXT("[Cortex] -> SUCCESS (%.1fms)"), TimingMs);
				}
			}
			else
			{
				UE_LOG(LogCortex, Log, TEXT("[Cortex] -> ERROR %s (%.1fms)"), *Result.ErrorCode, TimingMs);
			}
		}

		if (Result.bIsDeferred)
		{
			FCortexPendingDeferred Pending;
			Pending.ClientSocket = InClientSocket;
			Pending.RequestId = RequestId;
			Pending.Command = Command;
			Pending.StartTime = StartTime;
			Pending.TimeoutSeconds = Result.DeferredTimeoutSeconds > 0.0 ? Result.DeferredTimeoutSeconds : DefaultDeferredTimeoutSeconds;
			PendingDeferred.Add(DeferredId, Pending);

			TSharedRef<FJsonObject> AckJson = MakeShared<FJsonObject>();
			if (!RequestId.IsEmpty())
			{
				AckJson->SetStringField(TEXT("id"), RequestId);
			}
			AckJson->SetStringField(TEXT("status"), TEXT("deferred"));
			AckJson->SetBoolField(TEXT("success"), true);
			TSharedPtr<FJsonObject> AckData = MakeShared<FJsonObject>();
			AckData->SetStringField(TEXT("status"), TEXT("deferred"));
			AckData->SetNumberField(TEXT("timeout_seconds"), Pending.TimeoutSeconds);
			AckJson->SetObjectField(TEXT("data"), AckData);

			FString AckString;
			TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> AckWriter =
				TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&AckString);
			FJsonSerializer::Serialize(AckJson, AckWriter);

			if (!SendResponse(InClientSocket, AckString))
			{
				return false;
			}
			if (PendingResponses.Contains(InClientSocket))
			{
				return true;
			}
			continue;
		}

		if (!SendResponse(InClientSocket, FCortexCommandRouter::ResultToJson(Result, TimingMs, RequestId)))
		{
			return false;
		}
		if (PendingResponses.Contains(InClientSocket))
		{
			return true;
		}
	}

	if (Buffer().Num() > MaxMessageSize)
	{
		return RejectOversizedRequest();
	}

	return !bPeerClosed;
}

void FCortexTcpServer::SetPauseLocationProvider(FPauseLocationProvider Provider)
{
	checkf(!PauseLocationProvider, TEXT("Pause location provider already bound - double-bind bug"));
	PauseLocationProvider = MoveTemp(Provider);
}

void FCortexTcpServer::ClearPauseLocationProvider()
{
	PauseLocationProvider = nullptr;
}

void FCortexTcpServer::SetPausedCommandPredicate(FPausedCommandPredicate Predicate)
{
	PausedCommandPredicate = MoveTemp(Predicate);
}

bool FCortexTcpServer::IsCommandSafeWhilePaused(const FString& Command) const
{
	// client_hello is per-connection state owned by this server; every other command is the domains' call.
	return Command == TEXT("client_hello") || (PausedCommandPredicate && PausedCommandPredicate(Command));
}

void FCortexTcpServer::OnSlatePreTick(float DeltaTime)
{
	(void)DeltaTime;
	if (bRunning && GIntraFrameDebuggingGameThread)
	{
		ProcessClientDataWhilePaused();
	}
}

void FCortexTcpServer::PromotePendingSockets()
{
	FScopeLock Lock(&PendingSocketsCS);
	for (FSocket* PendingSocket : PendingClientSockets)
	{
		ClientSockets.Add(PendingSocket);
		ReceiveBuffers.Add(PendingSocket);
		ClientIds.Add(PendingSocket, ++LastClientId);
	}
	PendingClientSockets.Empty();
}

FCortexCommandResult FCortexTcpServer::MakePauseRefusal(const FString& Command, bool bAlreadyDispatched) const
{
	const TSharedPtr<FJsonObject> Location = PauseLocationProvider ? PauseLocationProvider() : nullptr;
	const auto LocationField = [&Location](const TCHAR* Name)
	{
		FString Value;
		if (Location.IsValid())
		{
			Location->TryGetStringField(Name, Value);
		}
		return Value;
	};

	const FString BlueprintName = LocationField(TEXT("blueprint_name"));
	const FString NodeTitle = LocationField(TEXT("node_title"));
	const FString GraphName = LocationField(TEXT("graph_name"));
	const FString Reason = LocationField(TEXT("reason"));

	FString Where = Reason == TEXT("breakpoint") || Reason.IsEmpty()
		? FString(TEXT("at a Blueprint breakpoint"))
		: FString(TEXT("in the Blueprint debugger"));
	if (!BlueprintName.IsEmpty())
	{
		Where += FString::Printf(TEXT(" in %s"), *BlueprintName);
		if (!NodeTitle.IsEmpty())
		{
			Where += FString::Printf(TEXT(" at '%s'"), *NodeTitle);
		}
		if (!GraphName.IsEmpty())
		{
			Where += FString::Printf(TEXT(" (%s)"), *GraphName);
		}
	}

	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetBoolField(TEXT("paused"), true);
	Details->SetBoolField(TEXT("dispatched"), bAlreadyDispatched);
	Details->SetStringField(TEXT("command"), Command);
	for (const TCHAR* Name : { TEXT("reason"), TEXT("blueprint_path"), TEXT("blueprint_name"), TEXT("graph_name"),
		TEXT("node_name"), TEXT("node_title"), TEXT("node_class"), TEXT("node_guid") })
	{
		const FString Value = LocationField(Name);
		if (!Value.IsEmpty())
		{
			Details->SetStringField(Name, Value);
		}
	}

	// A command already running is not cancelled: it finishes after the resume and only its reply is dropped,
	// so telling the caller to retry it blindly would run its side effects twice.
	const FString Message = bAlreadyDispatched
		? FString::Printf(
			TEXT("The editor's game thread is paused %s while '%s' was running. The command is not cancelled: it continues "
				 "once the debugger resumes and its result is discarded, so check the editor state before retrying it. "
				 "Call editor.resume_blueprint_debugger to resume (it disables enabled breakpoints first by default)."),
			*Where,
			*Command)
		: FString::Printf(
			TEXT("The editor's game thread is paused %s, so '%s' was not run. "
				 "Call editor.resume_blueprint_debugger to resume (it disables enabled breakpoints first by default), then retry."),
			*Where,
			*Command);
	return FCortexCommandRouter::Error(CortexErrorCodes::BlueprintBreakpointHit, Message, Details);
}

void FCortexTcpServer::AnswerRequestsBlockedByPause()
{
	for (TPair<FSocket*, FInFlightRequest>& Pair : InFlightRequests)
	{
		if (Pair.Value.bAnsweredWhilePaused)
		{
			continue;
		}
		Pair.Value.bAnsweredWhilePaused = true;
		const FCortexCommandResult Refusal = MakePauseRefusal(Pair.Value.Command, true);
		if (!SendResponse(Pair.Key, FCortexCommandRouter::ResultToJson(Refusal, 0.0, Pair.Value.RequestId)))
		{
			PendingClientDisconnects.Add(Pair.Key);
		}
	}

	TArray<int32> DeferredIds;
	PendingDeferred.GenerateKeyArray(DeferredIds);
	for (const int32 DeferredId : DeferredIds)
	{
		const FCortexPendingDeferred* Pending = PendingDeferred.Find(DeferredId);
		if (Pending == nullptr)
		{
			continue;
		}
		// Removes the entry, so a completion arriving after the resume is dropped by SendDeferredResponse.
		SendDeferredResponse(DeferredId, MakePauseRefusal(Pending->Command, true));
	}
}

void FCortexTcpServer::ProcessClientDataWhilePaused()
{
	// The core ticker is not running: keep the heartbeat fresh so its first tick after the resume
	// does not report the whole pause as a game thread stall.
	LastTickTime.Store(FPlatformTime::Seconds());
	PromotePendingSockets();
	AnswerRequestsBlockedByPause();

	// A dispatcher further up the stack may be blocked inside this very pass, so work from a snapshot and
	// never destroy a socket here: retire failures through PendingClientDisconnects for the normal pass.
	// That includes the socket whose own request is blocked: its client has been answered and its next call
	// (resume, list) arrives on the same connection.
	const TArray<FSocket*> Snapshot = ClientSockets;
	for (FSocket* Socket : Snapshot)
	{
		if (PendingClientDisconnects.Contains(Socket))
		{
			continue;
		}

		if (!FlushPendingResponses(Socket))
		{
			PendingClientDisconnects.Add(Socket);
			continue;
		}
		if (PendingResponses.Contains(Socket))
		{
			continue;
		}
		if (!ProcessSingleClient(Socket))
		{
			PendingClientDisconnects.Add(Socket);
		}
	}
}

bool FCortexTcpServer::SendResponse(FSocket* InClientSocket, const FString& ResponseString)
{
	if (InClientSocket == nullptr)
	{
		return false;
	}

	FTCHARToUTF8 Utf8Response(*ResponseString);
	FCortexTcpServer::FPendingResponseQueue& PendingQueue = PendingResponses.FindOrAdd(InClientSocket);
	if (!PendingQueue.Responses.IsEmpty())
	{
		const int32 BacklogFrameCount = PendingQueue.Responses.Num() - 1;
		const int64 BacklogBytes = PendingQueue.BacklogBytes + static_cast<int64>(Utf8Response.Length()) + 1;
		if (BacklogFrameCount >= MaxQueuedResponseFramesPerClient
			|| BacklogBytes > MaxQueuedResponseBacklogBytesPerClient)
		{
			UE_LOG(LogCortex, Log,
				TEXT("Client response backlog exceeded the per-client limit (%d frames, %d bytes)"),
				MaxQueuedResponseFramesPerClient,
				MaxQueuedResponseBacklogBytesPerClient);
			PendingResponses.Remove(InClientSocket);
			InClientSocket->Close();
			return false;
		}
		PendingQueue.BacklogBytes = BacklogBytes;
	}

	FPendingResponse& PendingResponse = PendingQueue.Responses.AddDefaulted_GetRef();
	PendingResponse.Bytes.Append(reinterpret_cast<const uint8*>(Utf8Response.Get()), Utf8Response.Length());
	PendingResponse.Bytes.Add(static_cast<uint8>('\n'));
	PendingResponse.QueuedAt = FPlatformTime::Seconds();

	return FlushPendingResponses(InClientSocket);
}

bool FCortexTcpServer::HandleSendFailure(FSocket* InClientSocket, int32 SocketErrorCode)
{
	if (InClientSocket == nullptr)
	{
		return false;
	}

	const ESocketErrors SocketError = static_cast<ESocketErrors>(SocketErrorCode);
	if (SocketError == SE_EWOULDBLOCK || SocketError == SE_EINTR || SocketError == SE_ENOBUFS)
	{
		return true;
	}

	UE_LOG(LogCortex, Log, TEXT("Client send failed with error %d"), SocketErrorCode);
	PendingResponses.Remove(InClientSocket);
	InClientSocket->Close();
	return false;
}

bool FCortexTcpServer::FlushPendingResponses(FSocket* InClientSocket)
{
	if (InClientSocket == nullptr)
	{
		return false;
	}

	FPendingResponseQueue* PendingQueue = PendingResponses.Find(InClientSocket);
	if (PendingQueue == nullptr)
	{
		return true;
	}

	TArray<FPendingResponse>& Responses = PendingQueue->Responses;
	while (!Responses.IsEmpty())
	{
		FPendingResponse& Response = Responses[0];
		if (FPlatformTime::Seconds() - Response.QueuedAt >= ResponseSendTimeoutSeconds)
		{
			UE_LOG(LogCortex, Warning, TEXT("Timed out sending response (%d/%d bytes)"),
				Response.BytesSent, Response.Bytes.Num());
			PendingResponses.Remove(InClientSocket);
			InClientSocket->Close();
			return false;
		}

		while (Response.BytesSent < Response.Bytes.Num())
		{
			int32 BytesSent = 0;
			if (!InClientSocket->Send(
				Response.Bytes.GetData() + Response.BytesSent,
				Response.Bytes.Num() - Response.BytesSent,
				BytesSent))
			{
				const int32 SocketErrorCode = static_cast<int32>(
					ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->GetLastErrorCode());
				return HandleSendFailure(InClientSocket, SocketErrorCode);
			}

			if (BytesSent <= 0)
			{
				UE_LOG(LogCortex, Log, TEXT("Client accepted no response bytes (%d/%d bytes sent)"),
					Response.BytesSent, Response.Bytes.Num());
				PendingResponses.Remove(InClientSocket);
				InClientSocket->Close();
				return false;
			}

			Response.BytesSent += BytesSent;
		}

		if (Responses.Num() > 1)
		{
			PendingQueue->BacklogBytes = FMath::Max<int64>(
				0, PendingQueue->BacklogBytes - Responses[1].Bytes.Num());
		}
		Responses.RemoveAt(0);
	}

	PendingResponses.Remove(InClientSocket);
	return true;
}

void FCortexTcpServer::DestroyClientSocket(FSocket* InClientSocket)
{
	if (InClientSocket == nullptr)
	{
		return;
	}

	PendingClientDisconnects.Remove(InClientSocket);
	ReceiveBuffers.Remove(InClientSocket);
	ClientInfos.Remove(InClientSocket);
	uint32 ClientId = 0;
	ClientIds.RemoveAndCopyValue(InClientSocket, ClientId);
	PendingResponses.Remove(InClientSocket);

	TArray<int32> DeferredIdsToRemove;
	for (const TPair<int32, FCortexPendingDeferred>& Pair : PendingDeferred)
	{
		if (Pair.Value.ClientSocket == InClientSocket)
		{
			DeferredIdsToRemove.Add(Pair.Key);
		}
	}
	for (const int32 DeferredId : DeferredIdsToRemove)
	{
		PendingDeferred.Remove(DeferredId);
	}

	InClientSocket->Close();
	ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(InClientSocket);

	check(IsInGameThread());
	if (ClientDisconnectCallback)
	{
		ClientDisconnectCallback(ClientId);
	}
}

bool FCortexTcpServer::IsDeferredPending(int32 DeferredId) const
{
	const FCortexPendingDeferred* Pending = PendingDeferred.Find(DeferredId);
	return Pending != nullptr && !PendingClientDisconnects.Contains(Pending->ClientSocket);
}

void FCortexTcpServer::SendDeferredResponse(int32 DeferredId, const FCortexCommandResult& Result)
{
	check(IsInGameThread());

	FCortexPendingDeferred* Pending = PendingDeferred.Find(DeferredId);
	if (Pending == nullptr || Pending->ClientSocket == nullptr)
	{
		return;
	}

	FSocket* ClientSocket = Pending->ClientSocket;
	if (PendingClientDisconnects.Contains(ClientSocket))
	{
		PendingDeferred.Remove(DeferredId);
		return;
	}

	const double TimingMs = (FPlatformTime::Seconds() - Pending->StartTime) * 1000.0;
	FString FinalResponse = FCortexCommandRouter::ResultToJson(Result, TimingMs, Pending->RequestId);

	TSharedPtr<FJsonObject> ResponseJson;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(FinalResponse);
	FString CompleteString;
	if (FJsonSerializer::Deserialize(Reader, ResponseJson) && ResponseJson.IsValid())
	{
		ResponseJson->SetStringField(TEXT("status"), TEXT("complete"));

		TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&CompleteString);
		FJsonSerializer::Serialize(ResponseJson.ToSharedRef(), Writer);
	}
	else
	{
		CompleteString = MoveTemp(FinalResponse);
	}

	const bool bSendSucceeded = SendResponse(ClientSocket, CompleteString);
	PendingDeferred.Remove(DeferredId);
	if (!bSendSucceeded)
	{
		PendingClientDisconnects.Add(ClientSocket);
	}
}

void FCortexTcpServer::CheckDeferredTimeouts()
{
	TArray<int32> TimedOutDeferred;
	const double Now = FPlatformTime::Seconds();

	for (const TPair<int32, FCortexPendingDeferred>& Pair : PendingDeferred)
	{
		const FCortexPendingDeferred& Pending = Pair.Value;
		if (Now - Pending.StartTime >= Pending.TimeoutSeconds)
		{
			TimedOutDeferred.Add(Pair.Key);
		}
	}

	for (const int32 DeferredId : TimedOutDeferred)
	{
		FCortexCommandResult TimeoutResult = FCortexCommandRouter::Error(
			CortexErrorCodes::Timeout,
			TEXT("Deferred command timed out"));
		SendDeferredResponse(DeferredId, TimeoutResult);
	}
}
