
#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Interfaces/IPv4/IPv4Endpoint.h"
#include "CortexTypes.h"

class FSocket;
class FTcpListener;

struct FCortexPendingDeferred
{
	FSocket* ClientSocket = nullptr;
	FString RequestId;
	FString Command;
	double StartTime = 0.0;
	double TimeoutSeconds = 30.0;
};

/** Who is on the other end of a connection, as reported by its client_hello handshake. Empty until then. */
struct FCortexClientInfo
{
	FString Client;
	FString Harness;
	/** Full path of the .uproject the client is configured for. */
	FString ProjectPath;
	int32 Pid = 0;
};

/**
 * True when two project paths name the same file, ignoring slash style, case, "..", and a trailing slash.
 * Empty paths never match. Used to tell whether a client works on this editor's workspace instance.
 */
CORTEXCORE_API bool CortexProjectPathsMatch(const FString& A, const FString& B);

class CORTEXCORE_API FCortexTcpServer
{
public:
	using FCommandDispatcher = TFunction<FCortexCommandResult(
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback)>;

	/** ClientId is the id GetDispatchingClientId reported while a command of that connection ran. */
	using FClientDisconnectCallback = TFunction<void(uint32 ClientId)>;

	FCortexTcpServer();
	~FCortexTcpServer();

	bool Start(int32 Port, FCommandDispatcher InDispatcher);
	void Stop();
	bool IsRunning() const;
	void SendDeferredResponse(int32 DeferredId, const FCortexCommandResult& Result);

	/**
	 * Where the Blueprint debugger holds the game thread, as a JSON object of optional string fields
	 * (reason, blueprint_path, blueprint_name, graph_name, node_name, node_title, node_class, node_guid), or
	 * null when it cannot say. Called on the game thread while the debugger is paused; the domain that knows
	 * the debugger binds it, so the transport stays free of editor-domain types.
	 */
	using FPauseLocationProvider = TFunction<TSharedPtr<FJsonObject>()>;
	void SetPauseLocationProvider(FPauseLocationProvider Provider);
	void ClearPauseLocationProvider();

	/**
	 * Which commands may run while the debugger holds the game thread (the router answers from each
	 * command's SafeWhilePaused() declaration). Every other command is refused with BLUEPRINT_BREAKPOINT_HIT
	 * without being dispatched. client_hello is always allowed.
	 */
	using FPausedCommandPredicate = TFunction<bool(const FString& Command)>;
	void SetPausedCommandPredicate(FPausedCommandPredicate Predicate);
	void SetClientDisconnectCallback(FClientDisconnectCallback Callback);

	/** Get the port the server is currently bound to. Returns 0 if not running. Game-thread-only. */
	int32 GetBoundPort() const;

	/** Get number of active clients. Excludes sockets accepted since the last tick (pending promotion). Game-thread-only. */
	int32 GetClientCount() const;

	/**
	 * Id of the connection whose command is being dispatched right now, or 0 outside a dispatch. Ids start at 1
	 * and are not reused, so work that outlives the dispatch can be tied to its connection. Game-thread-only.
	 */
	uint32 GetDispatchingClientId() const { return DispatchingClientId; }

	/** Server id of the request whose command is being dispatched, or 0 outside one. */
	int32 GetDispatchingDeferredId() const { return DispatchingDeferredId; }

	/** True while a deferred request still waits for its answer: not answered, timed out, disconnected or stopped. */
	bool IsDeferredPending(int32 DeferredId) const;

	/** Makes GetDispatchingClientId report ClientId while in scope, for work a request continues on later ticks. */
	class FDispatchClientScope
	{
	public:
		FDispatchClientScope(FCortexTcpServer& Server, uint32 ClientId)
			: Guard(Server.DispatchingClientId, ClientId)
		{
		}

	private:
		TGuardValue<uint32> Guard;
	};

	/** One entry per active client, in connection order. Clients that sent no client_hello have empty fields. Game-thread-only. */
	TArray<FCortexClientInfo> GetClientInfos() const;

	static constexpr int32 MaxMessageSize = 2 * 1024 * 1024;  // 2MB

private:
	bool HandleConnectionAccepted(FSocket* ClientSocket, const FIPv4Endpoint& ClientEndpoint);
	void ProcessClientData();

	/** Process data for a single client socket. Returns false if client should be removed. */
	bool ProcessSingleClient(FSocket* InClientSocket);

	/**
	 * Intra-frame debugging (a Blueprint breakpoint) holds the game thread inside a nested Slate loop, so
	 * the core ticker does not run. Slate's pre-tick is the only game-thread hook the loop still calls.
	 */
	void OnSlatePreTick(float DeltaTime);
	/** Pending sockets accepted since the last tick join the client list. */
	void PromotePendingSockets();
	/** The request pass while the game thread is paused in the debugger. Never destroys a socket. */
	void ProcessClientDataWhilePaused();
	/** Answers the request whose dispatcher is blocked and every pending deferred request, once each. */
	void AnswerRequestsBlockedByPause();
	/** bAlreadyDispatched: the command was already running when the pause began, so it is not safe to blindly retry. */
	FCortexCommandResult MakePauseRefusal(const FString& Command, bool bAlreadyDispatched) const;
	bool IsCommandSafeWhilePaused(const FString& Command) const;

	/** Queue a JSON response and flush it without blocking the Game Thread. */
	bool SendResponse(FSocket* InClientSocket, const FString& ResponseString);

	/** Try to flush queued response bytes for a socket; false means it must be disconnected. */
	bool FlushPendingResponses(FSocket* InClientSocket);
	/** Keep queued bytes on retryable send errors; retire the queue on terminal errors. */
	bool HandleSendFailure(FSocket* InClientSocket, int32 SocketErrorCode);

#if WITH_DEV_AUTOMATION_TESTS
	/** Test-only access for deterministic accepted-socket and response framing tests. */
	friend class FCortexTcpServerPartialSendIsCompletedTest;
	friend class FCortexTcpServerAcceptsNonBlockingSocketTest;
	friend class FCortexTcpServerResumesAfterWouldBlockTest;
	friend class FCortexTcpServerTerminalSendFailureTest;
	friend class FCortexTcpServerQueuedResponseBacklogLimitTest;
	friend class FCortexTcpServerDeferredSendFailureRetiresClientTest;
	friend class FCortexTcpServerProcessesBufferedRequestsWithoutNewDataTest;
	friend class FCortexTcpServerPendingSocketsStopTest;
	friend class FCortexTcpServerRejectsOversizedRequestTest;
	friend class FCortexTcpServerAcceptsRequestAtMaxMessageSizeTest;
	friend class FCortexTcpServerStaleDeferredCallbackIgnoredTest;
	friend class FCortexTcpServerClientHelloRecordsClientInfoTest;
	friend class FCortexTcpServerBlueprintPauseAnswersInFlightTest;
	friend class FCortexTcpServerBlueprintPauseAnswersDeferredTest;
	friend class FCortexTcpServerBlueprintPauseInFlightDeferredResultTest;
	friend class FCortexTcpServerBlueprintPauseBufferSurvivesTest;
	friend class FCortexTcpServerBlueprintPauseServesBlockedSocketTest;
	friend class FCortexTcpServerBlueprintPauseNamesLocationTest;
#endif

	/** Close and destroy a client socket */
	void DestroyClientSocket(FSocket* InClientSocket);
	static constexpr double ResponseSendTimeoutSeconds = 30.0;
	/** Bounds response frames queued behind the active frame; the active frame remains uncapped. */
	static constexpr int32 MaxQueuedResponseBacklogBytesPerClient = MaxMessageSize;
	static constexpr int32 MaxQueuedResponseFramesPerClient = 1024;

	static constexpr double CommandTimeoutWarningSeconds = 30.0;
	static constexpr double DefaultDeferredTimeoutSeconds = 30.0;
	static constexpr int32 ReceiveBufferSize = 65536;

	TUniquePtr<FTcpListener> Listener;
	struct FPendingResponse
	{
		TArray<uint8> Bytes;
		int32 BytesSent = 0;
		double QueuedAt = 0.0;
	};

	struct FPendingResponseQueue
	{
		TArray<FPendingResponse> Responses;
		int64 BacklogBytes = 0;
	};
	TMap<FSocket*, FPendingResponseQueue> PendingResponses;
	TArray<FSocket*> ClientSockets;
	TSet<FSocket*> PendingClientDisconnects;
	TArray<FSocket*> PendingClientSockets;
	FCriticalSection PendingSocketsCS;
	/** Raw UTF-8 bytes per client; lines are decoded whole and bounded by MaxMessageSize. */
	TMap<FSocket*, TArray<uint8>> ReceiveBuffers;
	/** Identity reported by each client's client_hello; removed with the socket. */
	TMap<FSocket*, FCortexClientInfo> ClientInfos;
	/** Id of each active connection; removed with the socket. */
	TMap<FSocket*, uint32> ClientIds;
	/** Never reset: a closed connection's id must not match a later one. */
	uint32 LastClientId = 0;  // Wraps at UINT32_MAX; collision unreachable in practice
	uint32 DispatchingClientId = 0;
	int32 DispatchingDeferredId = 0;
	/**
	 * The request whose dispatcher is on the stack right now, per socket. A Blueprint breakpoint pauses the
	 * game thread inside such a dispatcher; the paused pass answers it, and the dispatch that eventually
	 * returns must then stay silent so the client never reads a second frame for one request.
	 */
	struct FInFlightRequest
	{
		FString RequestId;
		FString Command;
		bool bAnsweredWhilePaused = false;
	};
	TMap<FSocket*, FInFlightRequest> InFlightRequests;
	FPauseLocationProvider PauseLocationProvider;
	FPausedCommandPredicate PausedCommandPredicate;
	FDelegateHandle SlatePreTickHandle;
	FCortexCommandResult HandleClientHello(FSocket* InClientSocket, const TSharedPtr<FJsonObject>& Params);
	void CheckDeferredTimeouts();
	/** Thread-safe flag for running state. Overall server state queries (GetBoundPort, GetClientCount) remain game-thread-only. */
	FThreadSafeBool bRunning = false;
	FTSTicker::FDelegateHandle TickDelegateHandle;
	FCommandDispatcher CommandDispatcher;
	TMap<int32, FCortexPendingDeferred> PendingDeferred;
	/** Never reset: a callback from an earlier run must not match a later request's id. */
	int32 NextDeferredId = 1;
	/** Valid while running; deferred callbacks hold a weak reference so they cannot reach a stopped or destroyed server. */
	TSharedPtr<bool> AliveToken;

	FClientDisconnectCallback ClientDisconnectCallback;

	/** Port the server successfully bound to. Written in Start() before bRunning is set, reset to 0 in Stop(). */
	int32 BoundPort = 0;

	/** Full path to this editor's port file (CortexPort-{PID}.txt) */
	FString PortFilePath;

	/** Timestamp of last successful tick (game thread heartbeat). Updated atomically for cross-thread reads. */
	TAtomic<double> LastTickTime{0.0};

	/** Threshold in seconds after which a tick gap is considered a stall */
	static constexpr double StallWarningThresholdSeconds = 5.0;

	/** Remove port files whose PIDs are no longer running */
	static void CleanupStalePortFiles();
};
