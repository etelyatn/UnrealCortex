#include "Misc/AutomationTest.h"
#include "CortexFrontendModule.h"
#include "CortexFrontendSettings.h"
#include "CortexFrontendProviderSettings.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Modules/ModuleManager.h"
#include "Session/CortexCliSession.h"

namespace
{
    int32 CountOccurrences(const FString& Haystack, const FString& Needle)
    {
        int32 Count = 0;
        int32 SearchIndex = 0;
        while (SearchIndex != INDEX_NONE)
        {
            SearchIndex = Haystack.Find(Needle, ESearchCase::CaseSensitive, ESearchDir::FromStart, SearchIndex);
            if (SearchIndex != INDEX_NONE)
            {
                ++Count;
                SearchIndex += Needle.Len();
            }
        }

        return Count;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionConnectTest,
    "Cortex.Frontend.Session.Connect",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCliSessionConnectTest::RunTest(const FString& Parameters)
{
    (void)Parameters;
    FCortexSessionConfig Config;
    Config.SessionId = TEXT("test-connect");
    Config.ProviderId = FName(TEXT("claude_code"));
    TSharedPtr<FCortexCliSession> Session = MakeShared<FCortexCliSession>(Config);

    TestEqual(TEXT("Should start Inactive"), Session->GetStateForTest(), ECortexSessionState::Inactive);

    const bool bResult = Session->Connect();

    if (bResult)
    {
        // CLI found and process spawned: state is Idle or Processing (if pending prompt drained)
        const ECortexSessionState StateAfter = Session->GetStateForTest();
        TestTrue(TEXT("Successful Connect should leave state Idle or Processing"),
            StateAfter == ECortexSessionState::Idle ||
            StateAfter == ECortexSessionState::Processing);
    }
    else
    {
        // CLI not found: Connect() rolled back to Inactive cleanly.
        // Returning true here is intentional — no CLI is a valid CI environment,
        // not a test failure. The meaningful assertion is the rollback check below.
        TestEqual(TEXT("Failed Connect should restore Inactive state"),
            Session->GetStateForTest(), ECortexSessionState::Inactive);
        AddInfo(TEXT("Claude CLI not found — connect failed cleanly (expected in CI)"));
    }

    Session->Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionBuildInitialLaunchArgsTest, "Cortex.Frontend.CliSession.BuildInitialLaunchArgs", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionBuildResumeLaunchArgsTest, "Cortex.Frontend.CliSession.BuildResumeLaunchArgs", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionBuildClaudePromptEnvelopeTest, "Cortex.Frontend.CliSession.BuildClaudePromptEnvelope", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionBuildCodexPromptEnvelopeTest, "Cortex.Frontend.CliSession.BuildCodexPromptEnvelope", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionQueuePromptWhileSpawningTest, "Cortex.Frontend.CliSession.QueuePromptWhileSpawning", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionTurnCompleteReturnsIdleTest, "Cortex.Frontend.CliSession.TurnCompleteReturnsIdle", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCancelTransitionsTest, "Cortex.Frontend.CliSession.CancelTransitions", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionNewChatGeneratesFreshSessionIdTest, "Cortex.Frontend.CliSession.NewChatGeneratesFreshSessionId", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexFrontendModuleGetOrCreateSessionTest, "Cortex.Frontend.Module.GetOrCreateSession", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionPerTurnExecFirstTurnDoesNotResumeWithoutConversationTest, "Cortex.Frontend.CliSession.PerTurnExecFirstTurnDoesNotResumeWithoutConversation", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexChatKeepsAppServerOpenTest, "Cortex.Frontend.CliSession.CodexChatKeepsAppServerOpen", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexTurnBoundTaskClosesStdinAfterPromptWriteTest, "Cortex.Frontend.CliSession.CodexTurnBoundTaskClosesStdinAfterPromptWrite", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexChatDrainsFirstPromptAfterThreadStartTest, "Cortex.Frontend.CliSession.CodexChatDrainsFirstPromptAfterThreadStart", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexChatReusesAppServerWorkerTest, "Cortex.Frontend.CliSession.CodexChatReusesAppServerWorker", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexChatUnexpectedExitDuringTurnFailsTest, "Cortex.Frontend.CliSession.CodexChatUnexpectedExitDuringTurnFails", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexChatCancelResultReturnsIdleTest, "Cortex.Frontend.CliSession.CodexChatCancelResultReturnsIdle", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexChatIdleExitDoesNotFailCompletedTurnTest, "Cortex.Frontend.CliSession.CodexChatIdleExitDoesNotFailCompletedTurn", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexChatCancelDuringStartupClearsQueuedPromptTest, "Cortex.Frontend.CliSession.CodexChatCancelDuringStartupClearsQueuedPrompt", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexChatReconnectUsesAppServerTest, "Cortex.Frontend.CliSession.CodexChatReconnectUsesAppServer", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexAppServerStartupTimeoutTest, "Cortex.Frontend.CliSession.CodexChatStartupTimeout", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexAppServerTurnTimeoutTest, "Cortex.Frontend.CliSession.CodexChatTurnTimeout", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionTurnBoundFollowUpQueuesUntilProcessExitTest, "Cortex.Frontend.CliSession.TurnBoundFollowUpQueuesUntilProcessExit", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionTurnBoundFollowUpRespawnFailureCompletesQueuedTurnTest, "Cortex.Frontend.CliSession.TurnBoundFollowUpRespawnFailureCompletesQueuedTurn", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCliSessionBuildInitialLaunchArgsTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("session-123");
    Config.ProviderId = FName(TEXT("claude_code"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("claude_code"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Claude Code");
    Config.McpConfigPath = TEXT("D:/UnrealProjects/CortexSandbox/.mcp.json");
    Config.bSkipPermissions = true;

    FCortexCliSession Session(Config);
    const FString CommandLine = Session.BuildLaunchCommandLine(false, ECortexAccessMode::Guided);

    TestTrue(TEXT("Input format should be stream-json"), CommandLine.Contains(TEXT("--input-format stream-json")));
    TestTrue(TEXT("Output format should be stream-json"), CommandLine.Contains(TEXT("--output-format stream-json")));
    TestTrue(TEXT("Initial launch should include session id"), CommandLine.Contains(TEXT("--session-id \"session-123\"")));
    TestFalse(TEXT("Initial launch should not include resume"), CommandLine.Contains(TEXT("--resume")));
    TestTrue(TEXT("Initial launch should include MCP config"), CommandLine.Contains(TEXT("--mcp-config \"D:/UnrealProjects/CortexSandbox/.mcp.json\"")));
    TestEqual(TEXT("Initial launch should include MCP config only once"), CountOccurrences(CommandLine, TEXT("--mcp-config")), 1);
    TestTrue(TEXT("Initial launch should include allowed tools"), CommandLine.Contains(TEXT("--allowedTools")));
    TestTrue(TEXT("Guided should include Edit built-in tool"), CommandLine.Contains(TEXT("Edit")));
    TestTrue(TEXT("Guided should include Write built-in tool"), CommandLine.Contains(TEXT("Write")));
    TestTrue(TEXT("Guided should include Bash built-in tool"), CommandLine.Contains(TEXT("Bash")));
    TestTrue(TEXT("Guided should include Read built-in tool"), CommandLine.Contains(TEXT("Read")));
    return true;
}

bool FCortexCliSessionBuildResumeLaunchArgsTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("session-456");
    Config.ProviderId = FName(TEXT("claude_code"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("claude_code"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Claude Code");
    Config.bSkipPermissions = true;

    FCortexCliSession Session(Config);
    const FString CommandLine = Session.BuildLaunchCommandLine(true, ECortexAccessMode::ReadOnly);

    TestTrue(TEXT("Resume launch should include resume"), CommandLine.Contains(TEXT("--resume \"session-456\"")));
    TestFalse(TEXT("Resume launch should not include session id"), CommandLine.Contains(TEXT("--session-id")));
    TestTrue(TEXT("Resume launch should include read-only MCP patterns"), CommandLine.Contains(TEXT("mcp__cortex_mcp__get_*")));
    TestTrue(TEXT("Read-Only should include Read built-in tool"), CommandLine.Contains(TEXT("Read")));
    TestTrue(TEXT("Read-Only should include Glob built-in tool"), CommandLine.Contains(TEXT("Glob")));
    TestTrue(TEXT("Read-Only should include Grep built-in tool"), CommandLine.Contains(TEXT("Grep")));
    TestFalse(TEXT("Read-Only should NOT include Edit built-in tool"), CommandLine.Contains(TEXT(",Edit,")));
    TestFalse(TEXT("Read-Only should NOT include Write built-in tool"), CommandLine.Contains(TEXT(",Write,")));
    TestFalse(TEXT("Read-Only should NOT include Bash built-in tool"), CommandLine.Contains(TEXT(",Bash,")));
    return true;
}

bool FCortexCliSessionBuildClaudePromptEnvelopeTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("session-789");
    Config.ProviderId = FName(TEXT("claude_code"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("claude_code"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Claude Code");

    FCortexCliSession Session(Config);
    const FString Envelope = Session.BuildPromptEnvelope(TEXT("Inspect the selected actor"), ECortexAccessMode::Guided);

    TestTrue(TEXT("Envelope should encode user message type"), Envelope.Contains(TEXT("\"type\":\"user\"")));
    TestTrue(TEXT("Envelope should encode user role"), Envelope.Contains(TEXT("\"role\":\"user\"")));
    TestTrue(TEXT("Envelope should encode prompt content"), Envelope.Contains(TEXT("\"content\":\"Inspect the selected actor\"")));
    TestTrue(TEXT("Envelope should terminate with newline"), Envelope.EndsWith(TEXT("\n")));
    return true;
}

bool FCortexCliSessionBuildCodexPromptEnvelopeTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("session-codex-envelope");
    Config.ProviderId = FName(TEXT("codex"));
    Config.SystemPrompt = TEXT("You are a QA test engineer agent.");
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.bHasLaunchOptions = true;
    Config.LaunchOptions.AccessMode = ECortexAccessMode::Guided;
    Config.LaunchOptions.WorkflowMode = ECortexWorkflowMode::Direct;
    Config.LaunchOptions.bProjectContext = false;
    Config.LaunchOptions.bAutoContext = false;
    Config.LaunchOptions.CustomDirective = TEXT("Focus on MCP-backed QA scenario generation.");

    FCortexCliSession Session(Config);
    const FString Envelope = Session.BuildPromptEnvelope(TEXT("Generate a smoke test for the current map."), ECortexAccessMode::Guided);

    TestFalse(TEXT("Codex prompt should not use the Claude stream-json envelope"), Envelope.Contains(TEXT("\"type\":\"user\"")));
    TestTrue(TEXT("Codex prompt should include the snapped system prompt"), Envelope.Contains(TEXT("You are a QA test engineer agent.")));
    TestTrue(TEXT("Codex prompt should include the current access mode"), Envelope.Contains(TEXT("Current access mode: Guided")));
    TestTrue(TEXT("Codex prompt should include workflow guidance"), Envelope.Contains(TEXT("Workflow mode: Direct")));
    TestTrue(TEXT("Codex prompt should include project-context guidance"), Envelope.Contains(TEXT("Project context: Disabled")));
    TestTrue(TEXT("Codex prompt should include auto-context guidance"), Envelope.Contains(TEXT("Auto-context: Disabled")));
    TestTrue(TEXT("Codex prompt should include the custom directive"), Envelope.Contains(TEXT("Focus on MCP-backed QA scenario generation.")));
    TestTrue(TEXT("Codex prompt should include the user prompt"), Envelope.Contains(TEXT("Generate a smoke test for the current map.")));
    TestTrue(TEXT("Codex prompt should terminate with newline"), Envelope.EndsWith(TEXT("\n")));
    return true;
}

bool FCortexCliSessionQueuePromptWhileSpawningTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("session-queue");

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Spawning);

    FCortexPromptRequest PromptRequest;
    PromptRequest.Prompt = TEXT("queued prompt");
    PromptRequest.AccessMode = ECortexAccessMode::Guided;

    TestTrue(TEXT("Prompt should be accepted while spawning"), Session.SendPrompt(PromptRequest));
    TestEqual(TEXT("Prompt should remain queued until process ready"), Session.GetPendingPromptForTest(), FString(TEXT("queued prompt")));
    TestEqual(TEXT("Session should remain spawning while prompt is queued"), Session.GetStateForTest(), ECortexSessionState::Spawning);
    return true;
}

bool FCortexCliSessionTurnCompleteReturnsIdleTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("session-turn");
    Config.ProviderId = FName(TEXT("claude_code"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("claude_code"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Claude Code");

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Processing);

    FCortexTurnResult CapturedResult;
    bool bDelegateCalled = false;
    Session.OnTurnComplete.AddLambda([&CapturedResult, &bDelegateCalled](const FCortexTurnResult& Result)
    {
        CapturedResult = Result;
        bDelegateCalled = true;
    });

    FCortexStreamEvent ResultEvent;
    ResultEvent.Type = ECortexStreamEventType::Result;
    ResultEvent.ResultText = TEXT("assistant reply");
    ResultEvent.DurationMs = 42;
    ResultEvent.NumTurns = 3;
    ResultEvent.TotalCostUsd = 1.25f;
    ResultEvent.SessionId = TEXT("session-turn");

    Session.HandleWorkerEvent(ResultEvent);

    TestTrue(TEXT("Turn complete delegate should fire"), bDelegateCalled);
    TestEqual(TEXT("Result text should be forwarded"), CapturedResult.ResultText, FString(TEXT("assistant reply")));
    TestEqual(TEXT("Session should return to idle after turn completion"), Session.GetStateForTest(), ECortexSessionState::Idle);
    return true;
}

bool FCortexCliSessionCancelTransitionsTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("session-cancel");

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Processing);

    TestTrue(TEXT("Cancel should be accepted while processing"), Session.Cancel());
    // No process exists and CLI is not discovered, so cancel falls through:
    // Cancelling -> HandleProcessExited -> Respawning -> CLI not found -> Inactive
    TestEqual(TEXT("Cancel with no process should fall back to inactive"), Session.GetStateForTest(), ECortexSessionState::Inactive);
    return true;
}

bool FCortexCliSessionNewChatGeneratesFreshSessionIdTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("session-before");

    FCortexCliSession Session(Config);
    const FString OriginalSessionId = Session.GetSessionId();

    Session.NewChat();

    TestNotEqual(TEXT("New chat should generate a fresh session id"), Session.GetSessionId(), OriginalSessionId);
    TestEqual(TEXT("New chat should reset session state to inactive"), Session.GetStateForTest(), ECortexSessionState::Inactive);
    return true;
}

bool FCortexFrontendModuleGetOrCreateSessionTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexFrontendModule& Module = FModuleManager::LoadModuleChecked<FCortexFrontendModule>(TEXT("CortexFrontend"));

    const TSharedPtr<FCortexCliSession> FirstSession = Module.GetOrCreateSession().Pin();
    const TSharedPtr<FCortexCliSession> SecondSession = Module.GetOrCreateSession().Pin();

    TestTrue(TEXT("Module should create a session"), FirstSession.IsValid());
    TestTrue(TEXT("Module should return the same session instance"), FirstSession == SecondSession);
    return true;
}

bool FCortexCliSessionPerTurnExecFirstTurnDoesNotResumeWithoutConversationTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-first-turn");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::TurnBound;

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Idle);

    bool bObservedResumeSession = true;
    ECortexAccessMode ObservedAccessMode = ECortexAccessMode::ReadOnly;
    FCortexCliSession::SetSpawnProcessOverrideForTests(
        [&bObservedResumeSession, &ObservedAccessMode](FCortexCliSession& InSession, ECortexAccessMode AccessMode, bool bResumeSession)
        {
            bObservedResumeSession = bResumeSession;
            ObservedAccessMode = AccessMode;
            InSession.CompleteSpawnForTests(AccessMode);
            return true;
        });
    ON_SCOPE_EXIT
    {
        FCortexCliSession::ClearSpawnProcessOverrideForTests();
    };

    FCortexPromptRequest Request;
    Request.Prompt = TEXT("Generate a QA scenario");
    Request.AccessMode = ECortexAccessMode::FullAccess;

    TestTrue(TEXT("First codex turn should be accepted"), Session.SendPrompt(Request));
    TestEqual(TEXT("First codex turn should launch with the requested access mode"), ObservedAccessMode, ECortexAccessMode::FullAccess);
    TestFalse(TEXT("First codex turn should start a fresh exec instead of resuming a missing conversation"), bObservedResumeSession);
    return true;
}

bool FCortexCliSessionCodexChatKeepsAppServerOpenTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig CodexConfig;
    CodexConfig.SessionId = TEXT("codex-chat-app-server");
    CodexConfig.ProviderId = FName(TEXT("codex"));
    CodexConfig.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    CodexConfig.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    CodexConfig.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    CodexConfig.LifetimePolicy = ECortexSessionLifetimePolicy::Persistent;

    FCortexCliSession CodexSession(CodexConfig);
    TestTrue(TEXT("Persistent Codex chat should use the app-server transport"),
        CodexSession.UsesCodexAppServerTransportForTest());
    TestFalse(TEXT("Persistent Codex chat should not close stdin after each prompt"),
        CodexSession.ShouldCloseStdinAfterPromptWriteForTest());

    FCortexSessionConfig TurnBoundConfig = CodexConfig;
    TurnBoundConfig.LifetimePolicy = ECortexSessionLifetimePolicy::TurnBound;
    FCortexCliSession TurnBoundSession(TurnBoundConfig);
    TestFalse(TEXT("Turn-bound Codex tasks should not use app-server transport"),
        TurnBoundSession.UsesCodexAppServerTransportForTest());
    TestTrue(TEXT("Turn-bound Codex exec still closes stdin after each prompt"),
        TurnBoundSession.ShouldCloseStdinAfterPromptWriteForTest());

    return true;
}

bool FCortexCliSessionCodexTurnBoundTaskClosesStdinAfterPromptWriteTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig CodexConfig;
    CodexConfig.SessionId = TEXT("codex-task-stdin");
    CodexConfig.ProviderId = FName(TEXT("codex"));
    CodexConfig.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    CodexConfig.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    CodexConfig.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    CodexConfig.LifetimePolicy = ECortexSessionLifetimePolicy::TurnBound;

    FCortexCliSession CodexSession(CodexConfig);
    TestTrue(TEXT("Turn-bounded Codex flows should still close stdin after writing the prompt so exec receives EOF"),
        CodexSession.ShouldCloseStdinAfterPromptWriteForTest());

    FCortexSessionConfig ClaudeConfig;
    ClaudeConfig.SessionId = TEXT("claude-persistent-stdin");
    ClaudeConfig.ProviderId = FName(TEXT("claude_code"));
    ClaudeConfig.ResolvedOptions.ProviderId = FName(TEXT("claude_code"));
    ClaudeConfig.ResolvedOptions.ProviderDisplayName = TEXT("Claude Code");

    FCortexCliSession ClaudeSession(ClaudeConfig);
    TestFalse(TEXT("Persistent providers should keep stdin open for later prompts"),
        ClaudeSession.ShouldCloseStdinAfterPromptWriteForTest());
    return true;
}

bool FCortexCliSessionCodexChatDrainsFirstPromptAfterThreadStartTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-chat-app-server-reuse");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::Persistent;

    FCortexCliSession Session(Config);

    int32 StartCallCount = 0;
    int32 TurnCallCount = 0;
    FString CapturedPrompt;
    FCortexCliSession::SetCodexAppServerStartOverrideForTests(
        [&StartCallCount](FCortexCliSession&, ECortexAccessMode)
        {
            ++StartCallCount;
            return true;
        });
    FCortexCliSession::SetCodexAppServerTurnOverrideForTests(
        [&TurnCallCount, &CapturedPrompt](FCortexCliSession&, const FString& Prompt, ECortexAccessMode)
        {
            ++TurnCallCount;
            CapturedPrompt = Prompt;
            return true;
        });
    ON_SCOPE_EXIT
    {
        FCortexCliSession::ClearCodexAppServerOverridesForTests();
    };

    FCortexPromptRequest FirstPrompt;
    FirstPrompt.Prompt = TEXT("First chat prompt");
    FirstPrompt.AccessMode = ECortexAccessMode::Guided;
    TestTrue(TEXT("First persistent Codex chat prompt should be accepted"), Session.SendPrompt(FirstPrompt));
    TestEqual(TEXT("First persistent Codex chat prompt should start app-server once"), StartCallCount, 1);
    TestEqual(TEXT("First prompt should remain queued until app-server thread is ready"), TurnCallCount, 0);
    TestEqual(TEXT("Session should remain spawning until thread/start response arrives"), Session.GetState(), ECortexSessionState::Spawning);

    FCortexStreamEvent InitEvent;
    InitEvent.Type = ECortexStreamEventType::SessionInit;
    InitEvent.SessionId = TEXT("thread-app-server");
    Session.HandleWorkerEvent(InitEvent);

    TestEqual(TEXT("Thread-ready event should drain exactly one queued first prompt"), TurnCallCount, 1);
    TestEqual(TEXT("Drained prompt should be the originally queued user prompt"), CapturedPrompt, FString(TEXT("First chat prompt")));
    TestEqual(TEXT("Drained prompt should transition to processing"), Session.GetState(), ECortexSessionState::Processing);
    return true;
}

bool FCortexCliSessionCodexChatReusesAppServerWorkerTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-chat-app-server-reuse");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::Persistent;

    FCortexCliSession Session(Config);

    int32 StartCallCount = 0;
    int32 TurnCallCount = 0;
    FCortexCliSession::SetCodexAppServerStartOverrideForTests(
        [&StartCallCount](FCortexCliSession& InSession, ECortexAccessMode AccessMode)
        {
            ++StartCallCount;
            InSession.CompleteCodexAppServerStartForTests(TEXT("thread-app-server"), AccessMode);
            return true;
        });
    FCortexCliSession::SetCodexAppServerTurnOverrideForTests(
        [&TurnCallCount](FCortexCliSession&, const FString&, ECortexAccessMode)
        {
            ++TurnCallCount;
            return true;
        });
    ON_SCOPE_EXIT
    {
        FCortexCliSession::ClearCodexAppServerOverridesForTests();
    };

    FCortexPromptRequest FirstPrompt;
    FirstPrompt.Prompt = TEXT("First chat prompt");
    FirstPrompt.AccessMode = ECortexAccessMode::Guided;
    TestTrue(TEXT("First persistent Codex chat prompt should be accepted"), Session.SendPrompt(FirstPrompt));
    TestEqual(TEXT("First persistent Codex chat prompt should start app-server once"), StartCallCount, 1);
    TestEqual(TEXT("First persistent Codex chat prompt should send one turn after thread readiness"), TurnCallCount, 1);
    TestEqual(TEXT("Accepted prompt should transition to processing"), Session.GetState(), ECortexSessionState::Processing);

    FCortexStreamEvent ResultEvent;
    ResultEvent.Type = ECortexStreamEventType::Result;
    ResultEvent.ResultText = TEXT("First reply");
    ResultEvent.SessionId = TEXT("thread-app-server");
    Session.HandleWorkerEvent(ResultEvent);
    TestEqual(TEXT("Completed app-server Codex turn should return directly to idle"), Session.GetState(), ECortexSessionState::Idle);

    FCortexPromptRequest SecondPrompt;
    SecondPrompt.Prompt = TEXT("Second chat prompt");
    SecondPrompt.AccessMode = ECortexAccessMode::Guided;
    TestTrue(TEXT("Second persistent Codex chat prompt should be accepted"), Session.SendPrompt(SecondPrompt));
    TestEqual(TEXT("Second prompt should reuse existing app-server worker"), StartCallCount, 1);
    TestEqual(TEXT("Second prompt should send a second turn"), TurnCallCount, 2);
    TestEqual(TEXT("Second prompt should transition to processing"), Session.GetState(), ECortexSessionState::Processing);

    return true;
}

bool FCortexCliSessionCodexChatUnexpectedExitDuringTurnFailsTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-chat-exit");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::Persistent;

    FCortexCliSession Session(Config);

    FCortexStreamEvent InitEvent;
    InitEvent.Type = ECortexStreamEventType::SessionInit;
    InitEvent.SessionId = TEXT("thread-codex-chat");
    Session.HandleWorkerEvent(InitEvent);

    FCortexStreamEvent FirstTurnResult;
    FirstTurnResult.Type = ECortexStreamEventType::Result;
    FirstTurnResult.ResultText = TEXT("Prior successful reply");
    FirstTurnResult.SessionId = TEXT("thread-codex-chat");
    Session.SetStateForTest(ECortexSessionState::Processing);
    Session.HandleWorkerEvent(FirstTurnResult);
    TestEqual(TEXT("Prior successful Codex chat turn should return directly to idle"), Session.GetState(), ECortexSessionState::Idle);

    bool bTurnCompleteCalled = false;
    FCortexTurnResult CapturedResult;
    Session.OnTurnComplete.AddLambda([&bTurnCompleteCalled, &CapturedResult](const FCortexTurnResult& Result)
    {
        bTurnCompleteCalled = true;
        CapturedResult = Result;
    });

    Session.SetStateForTest(ECortexSessionState::Processing);
    Session.HandleProcessExited(TEXT("Provider CLI exited during persistent chat turn"));

    TestTrue(TEXT("Unexpected exit during a persistent chat turn should fail the turn"), bTurnCompleteCalled);
    TestTrue(TEXT("Unexpected exit during a persistent chat turn should report an error"), CapturedResult.bIsError);
    TestTrue(TEXT("Unexpected exit error should include the process exit reason"), CapturedResult.ResultText.Contains(TEXT("Provider CLI exited during persistent chat turn")));
    TestEqual(TEXT("Unexpected exit during a persistent chat turn should leave the session inactive"), Session.GetState(), ECortexSessionState::Inactive);
    return true;
}

bool FCortexCliSessionCodexChatCancelResultReturnsIdleTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-chat-cancel");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::Persistent;

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Cancelling);

    bool bTurnCompleteCalled = false;
    FCortexTurnResult CapturedResult;
    Session.OnTurnComplete.AddLambda([&bTurnCompleteCalled, &CapturedResult](const FCortexTurnResult& Result)
    {
        bTurnCompleteCalled = true;
        CapturedResult = Result;
    });

    FCortexStreamEvent CancelResult;
    CancelResult.Type = ECortexStreamEventType::Result;
    CancelResult.ResultText = TEXT("Interrupted");
    CancelResult.SessionId = TEXT("thread-codex-chat");
    Session.HandleWorkerEvent(CancelResult);

    TestTrue(TEXT("App-server cancel result should complete the turn"), bTurnCompleteCalled);
    TestEqual(TEXT("App-server cancel result should return session to idle"), Session.GetState(), ECortexSessionState::Idle);
    TestEqual(TEXT("Cancel completion result should be preserved"), CapturedResult.ResultText, FString(TEXT("Interrupted")));
    return true;
}

bool FCortexCliSessionCodexChatIdleExitDoesNotFailCompletedTurnTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-chat-idle-exit");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::Persistent;

    FCortexCliSession Session(Config);

    int32 StartCallCount = 0;
    int32 TurnCallCount = 0;
    FCortexCliSession::SetCodexAppServerStartOverrideForTests(
        [&StartCallCount](FCortexCliSession& InSession, ECortexAccessMode AccessMode)
        {
            ++StartCallCount;
            InSession.CompleteCodexAppServerStartForTests(TEXT("thread-app-server"), AccessMode);
            return true;
        });
    FCortexCliSession::SetCodexAppServerTurnOverrideForTests(
        [&TurnCallCount](FCortexCliSession&, const FString&, ECortexAccessMode)
        {
            ++TurnCallCount;
            return true;
        });
    ON_SCOPE_EXIT
    {
        FCortexCliSession::ClearCodexAppServerOverridesForTests();
    };

    FCortexPromptRequest Prompt;
    Prompt.Prompt = TEXT("Completed prompt");
    Prompt.AccessMode = ECortexAccessMode::Guided;
    TestTrue(TEXT("Prompt should send through app-server"), Session.SendPrompt(Prompt));
    TestEqual(TEXT("App-server should start once"), StartCallCount, 1);
    TestEqual(TEXT("Prompt should dispatch one turn"), TurnCallCount, 1);

    FCortexStreamEvent ResultEvent;
    ResultEvent.Type = ECortexStreamEventType::Result;
    ResultEvent.ResultText = TEXT("Done");
    ResultEvent.SessionId = TEXT("thread-app-server");
    Session.HandleWorkerEvent(ResultEvent);
    TestEqual(TEXT("Completed app-server turn should be idle"), Session.GetState(), ECortexSessionState::Idle);

    bool bUnexpectedTurnComplete = false;
    Session.OnTurnComplete.AddLambda([&bUnexpectedTurnComplete](const FCortexTurnResult&)
    {
        bUnexpectedTurnComplete = true;
    });

    Session.HandleProcessExited(TEXT("Codex app-server exited while idle"));

    TestFalse(TEXT("Idle app-server exit after a completed turn should not fail the completed turn"), bUnexpectedTurnComplete);
    TestEqual(TEXT("Idle app-server exit should leave the session inactive"), Session.GetState(), ECortexSessionState::Inactive);
    return true;
}

bool FCortexCliSessionCodexChatCancelDuringStartupClearsQueuedPromptTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-chat-startup-cancel");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::Persistent;

    FCortexCliSession Session(Config);

    int32 StartCallCount = 0;
    FCortexCliSession::SetCodexAppServerStartOverrideForTests(
        [&StartCallCount](FCortexCliSession&, ECortexAccessMode)
        {
            ++StartCallCount;
            return true;
        });
    ON_SCOPE_EXIT
    {
        FCortexCliSession::ClearCodexAppServerOverridesForTests();
    };

    FCortexPromptRequest Prompt;
    Prompt.Prompt = TEXT("Queued startup prompt");
    Prompt.AccessMode = ECortexAccessMode::Guided;
    TestTrue(TEXT("Startup prompt should be accepted and queued"), Session.SendPrompt(Prompt));
    TestEqual(TEXT("App-server startup should be requested"), StartCallCount, 1);
    TestEqual(TEXT("Session should be spawning before thread readiness"), Session.GetState(), ECortexSessionState::Spawning);
    TestTrue(TEXT("Pending prompt should be queued before startup cancel"), Session.GetPendingPromptForTest().Contains(TEXT("Queued startup prompt")));

    TestTrue(TEXT("Cancel during app-server startup should be accepted"), Session.Cancel());

    TestEqual(TEXT("Cancel during app-server startup should return to inactive"), Session.GetState(), ECortexSessionState::Inactive);
    TestTrue(TEXT("Cancel during app-server startup should clear pending prompt"), Session.GetPendingPromptForTest().IsEmpty());
    return true;
}

bool FCortexCliSessionCodexChatReconnectUsesAppServerTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-chat-reconnect");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::Persistent;

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Idle);

    int32 ExecSpawnCallCount = 0;
    int32 AppServerStartCallCount = 0;
    FCortexCliSession::SetSpawnProcessOverrideForTests(
        [&ExecSpawnCallCount](FCortexCliSession&, ECortexAccessMode, bool)
        {
            ++ExecSpawnCallCount;
            return false;
        });
    FCortexCliSession::SetCodexAppServerStartOverrideForTests(
        [&AppServerStartCallCount](FCortexCliSession& InSession, ECortexAccessMode AccessMode)
        {
            ++AppServerStartCallCount;
            InSession.CompleteCodexAppServerStartForTests(TEXT("thread-reconnected"), AccessMode);
            return true;
        });
    ON_SCOPE_EXIT
    {
        FCortexCliSession::ClearSpawnProcessOverrideForTests();
        FCortexCliSession::ClearCodexAppServerOverridesForTests();
    };

    TestTrue(TEXT("Persistent Codex reconnect should restart app-server"), Session.Reconnect());

    TestEqual(TEXT("Persistent Codex reconnect should not use codex exec SpawnProcess"), ExecSpawnCallCount, 0);
    TestEqual(TEXT("Persistent Codex reconnect should start app-server once"), AppServerStartCallCount, 1);
    TestEqual(TEXT("Persistent Codex reconnect should become idle after thread readiness"), Session.GetState(), ECortexSessionState::Idle);
    TestEqual(TEXT("Persistent Codex reconnect should capture new app-server thread id"), Session.GetSessionId(), FString(TEXT("thread-reconnected")));
    return true;
}

bool FCortexCliSessionCodexAppServerStartupTimeoutTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-startup-timeout");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::Persistent;

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Spawning);

    bool bCompleted = false;
    Session.OnTurnComplete.AddLambda(
        [&bCompleted](const FCortexTurnResult& Result)
        {
            (void)Result;
            bCompleted = true;
        });

    Session.HandleCodexAppServerStartupTimeoutForTest();

    TestEqual(TEXT("Startup timeout should move session inactive"),
        Session.GetStateForTest(),
        ECortexSessionState::Inactive);
    TestFalse(TEXT("Startup timeout without a queued prompt should not complete a phantom turn"),
        bCompleted);
    return true;
}

bool FCortexCliSessionCodexAppServerTurnTimeoutTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-turn-timeout");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::Persistent;

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Processing);

    bool bCompleted = false;
    FCortexTurnResult CapturedResult;
    Session.OnTurnComplete.AddLambda(
        [&bCompleted, &CapturedResult](const FCortexTurnResult& Result)
        {
            bCompleted = true;
            CapturedResult = Result;
        });

    Session.HandleCodexAppServerTurnTimeoutForTest();

    TestEqual(TEXT("Turn timeout should move session inactive"),
        Session.GetStateForTest(),
        ECortexSessionState::Inactive);
    TestTrue(TEXT("Turn timeout should complete the turn with error"),
        bCompleted);
    TestTrue(TEXT("Turn timeout result should be error"),
        CapturedResult.bIsError);
    TestTrue(TEXT("Turn timeout message should mention app-server turn"),
        CapturedResult.ResultText.Contains(TEXT("Codex app-server turn timed out")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexAppServerStartupTimeoutRecoveryTest, "Cortex.Frontend.CliSession.CodexChatStartupTimeoutRecovery", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCliSessionCodexAppServerStartupTimeoutRecoveryTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-startup-timeout-recovery");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::Persistent;

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Spawning);
    Session.SetPendingPromptForTest(TEXT("stale prompt"));

    bool bCompleted = false;
    FCortexTurnResult CapturedResult;
    Session.OnTurnComplete.AddLambda(
        [&bCompleted, &CapturedResult](const FCortexTurnResult& Result)
        {
            bCompleted = true;
            CapturedResult = Result;
        });

    Session.HandleCodexAppServerStartupTimeoutForTest();

    TestEqual(TEXT("Startup timeout should move the session inactive"),
        Session.GetStateForTest(),
        ECortexSessionState::Inactive);
    TestTrue(TEXT("Startup timeout with a queued prompt should complete that prompt with error"),
        bCompleted);
    TestTrue(TEXT("Startup timeout result should be an error"),
        CapturedResult.bIsError);
    TestTrue(TEXT("Startup timeout should clear the queued prompt"),
        Session.GetPendingPromptForTest().IsEmpty());

    int32 StartCallCount = 0;
    int32 TurnCallCount = 0;
    FString CapturedPrompt;
    FCortexCliSession::SetCodexAppServerStartOverrideForTests(
        [&StartCallCount](FCortexCliSession& InSession, ECortexAccessMode AccessMode)
        {
            ++StartCallCount;
            InSession.CompleteCodexAppServerStartForTests(TEXT("thread-timeout-recovered"), AccessMode);
            return true;
        });
    FCortexCliSession::SetCodexAppServerTurnOverrideForTests(
        [&TurnCallCount, &CapturedPrompt](FCortexCliSession&, const FString& Prompt, ECortexAccessMode)
        {
            ++TurnCallCount;
            CapturedPrompt = Prompt;
            return true;
        });
    ON_SCOPE_EXIT
    {
        FCortexCliSession::ClearCodexAppServerOverridesForTests();
    };

    FCortexPromptRequest Prompt;
    Prompt.Prompt = TEXT("fresh prompt");
    Prompt.AccessMode = ECortexAccessMode::Guided;
    TestTrue(TEXT("Session should accept a new prompt after startup timeout recovery"),
        Session.SendPrompt(Prompt));
    TestEqual(TEXT("Recovery path should restart the app-server once"),
        StartCallCount,
        1);
    TestEqual(TEXT("Recovery path should dispatch exactly one turn"),
        TurnCallCount,
        1);
    TestEqual(TEXT("Recovery path should dispatch only the fresh prompt"),
        CapturedPrompt,
        FString(TEXT("fresh prompt")));
    TestEqual(TEXT("Recovered prompt should leave the session processing"),
        Session.GetStateForTest(),
        ECortexSessionState::Processing);
    return true;
}

bool FCortexCliSessionTurnBoundFollowUpQueuesUntilProcessExitTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-turnbound-follow-up");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::TurnBound;

    FCortexCliSession Session(Config);

    FCortexStreamEvent InitEvent;
    InitEvent.Type = ECortexStreamEventType::SessionInit;
    InitEvent.SessionId = TEXT("thread-codex-follow-up");
    Session.HandleWorkerEvent(InitEvent);

    Session.SetStateForTest(ECortexSessionState::Processing);

    FCortexStreamEvent ResultEvent;
    ResultEvent.Type = ECortexStreamEventType::Result;
    ResultEvent.ResultText = TEXT("First reply");
    ResultEvent.SessionId = TEXT("thread-codex-follow-up");
    Session.HandleWorkerEvent(ResultEvent);
    TestEqual(TEXT("Turn-bound session should wait for process exit after a successful result"), Session.GetState(), ECortexSessionState::AwaitingTurnExit);

    int32 SpawnCallCount = 0;
    bool bObservedResumeSession = false;
    ECortexAccessMode ObservedAccessMode = ECortexAccessMode::ReadOnly;
    FCortexCliSession::SetSpawnProcessOverrideForTests(
        [&SpawnCallCount, &bObservedResumeSession, &ObservedAccessMode](FCortexCliSession& InSession, ECortexAccessMode AccessMode, bool bResumeSession)
        {
            ++SpawnCallCount;
            bObservedResumeSession = bResumeSession;
            ObservedAccessMode = AccessMode;
            InSession.CompleteSpawnForTests(AccessMode);
            return true;
        });
    ON_SCOPE_EXIT
    {
        FCortexCliSession::ClearSpawnProcessOverrideForTests();
    };

    FCortexPromptRequest FollowUpRequest;
    FollowUpRequest.Prompt = TEXT("Second prompt");
    FollowUpRequest.AccessMode = ECortexAccessMode::FullAccess;
    TestTrue(TEXT("Follow-up prompt should be accepted while waiting for the old exec to exit"), Session.SendPrompt(FollowUpRequest));
    TestEqual(TEXT("Follow-up prompt should remain queued until process exit is handled"), Session.GetPendingPromptForTest(), FString(TEXT("Second prompt")));
    TestEqual(TEXT("Turn-bound session should keep waiting for process exit after queuing a follow-up"), Session.GetState(), ECortexSessionState::AwaitingTurnExit);
    TestEqual(TEXT("Follow-up prompt should not spawn a replacement process before the old exec exit arrives"), SpawnCallCount, 0);

    Session.HandleProcessExited(TEXT("Provider CLI process exited"));
    TestEqual(TEXT("Queued follow-up should respawn exactly one replacement process after exit"), SpawnCallCount, 1);
    TestTrue(TEXT("Queued follow-up should resume the prior provider conversation"), bObservedResumeSession);
    TestEqual(TEXT("Queued follow-up should preserve the queued access mode into the respawn"), ObservedAccessMode, ECortexAccessMode::FullAccess);
    TestEqual(TEXT("Replacement process should drain the queued follow-up into processing"), Session.GetState(), ECortexSessionState::Processing);
    return true;
}

bool FCortexCliSessionTurnBoundFollowUpRespawnFailureCompletesQueuedTurnTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-turnbound-follow-up-failure");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::TurnBound;

    FCortexCliSession Session(Config);

    FCortexStreamEvent InitEvent;
    InitEvent.Type = ECortexStreamEventType::SessionInit;
    InitEvent.SessionId = TEXT("thread-codex-follow-up-failure");
    Session.HandleWorkerEvent(InitEvent);

    Session.SetStateForTest(ECortexSessionState::Processing);

    FCortexStreamEvent ResultEvent;
    ResultEvent.Type = ECortexStreamEventType::Result;
    ResultEvent.ResultText = TEXT("First reply");
    ResultEvent.SessionId = TEXT("thread-codex-follow-up-failure");
    Session.HandleWorkerEvent(ResultEvent);
    TestEqual(TEXT("Turn-bound session should wait for process exit after a successful result"), Session.GetState(), ECortexSessionState::AwaitingTurnExit);

    bool bTurnCompleteCalled = false;
    ECortexSessionState StateObservedInsideDelegate = ECortexSessionState::Processing;
    FCortexTurnResult CapturedResult;
    Session.OnTurnComplete.AddLambda([&Session, &bTurnCompleteCalled, &StateObservedInsideDelegate, &CapturedResult](const FCortexTurnResult& Result)
    {
        bTurnCompleteCalled = true;
        CapturedResult = Result;
        StateObservedInsideDelegate = Session.GetState();
    });

    int32 SpawnCallCount = 0;
    FCortexCliSession::SetSpawnProcessOverrideForTests(
        [&SpawnCallCount](FCortexCliSession&, ECortexAccessMode, bool)
        {
            ++SpawnCallCount;
            return false;
        });
    ON_SCOPE_EXIT
    {
        FCortexCliSession::ClearSpawnProcessOverrideForTests();
    };

    FCortexPromptRequest FollowUpRequest;
    FollowUpRequest.Prompt = TEXT("Second prompt");
    FollowUpRequest.AccessMode = ECortexAccessMode::FullAccess;
    TestTrue(TEXT("Follow-up prompt should be accepted while waiting for the old exec to exit"), Session.SendPrompt(FollowUpRequest));

    Session.HandleProcessExited(TEXT("Provider CLI process exited"));

    TestEqual(TEXT("Respawn should be attempted exactly once for the queued follow-up"), SpawnCallCount, 1);
    TestTrue(TEXT("Queued follow-up should complete with a terminal error when respawn fails"), bTurnCompleteCalled);
    TestTrue(TEXT("Queued follow-up respawn failure should be reported as an error"), CapturedResult.bIsError);
    TestTrue(TEXT("Queued follow-up respawn failure should mention the failed respawn"), CapturedResult.ResultText.Contains(TEXT("Failed to resume provider")));
    TestEqual(TEXT("Queued follow-up respawn failure should publish completion after the session is inactive"), StateObservedInsideDelegate, ECortexSessionState::Inactive);
    TestEqual(TEXT("Queued follow-up respawn failure should leave the session inactive"), Session.GetState(), ECortexSessionState::Inactive);
    TestEqual(TEXT("Queued follow-up respawn failure should clear the stranded pending prompt"), Session.GetPendingPromptForTest(), FString());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionTurnIndexIncrementsTest,
    "Cortex.Frontend.Session.TurnIndexIncrements",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCliSessionTurnIndexIncrementsTest::RunTest(const FString& Parameters)
{
    (void)Parameters;
    FCortexSessionConfig Config;
    Config.SessionId = TEXT("test-turn");
    FCortexCliSession Session(Config);

    Session.AddUserPromptEntry(TEXT("First message"));
    const TArray<TSharedPtr<FCortexChatEntry>>& Entries = Session.GetChatEntries();
    TestEqual(TEXT("First entry TurnIndex should be 1"), Entries.Last()->TurnIndex, 1);

    Session.AddUserPromptEntry(TEXT("Second message"));
    TestEqual(TEXT("Second entry TurnIndex should be 2"), Entries.Last()->TurnIndex, 2);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionTokenAccumulationTest,
    "Cortex.Frontend.Session.TokenAccumulation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCliSessionTokenAccumulationTest::RunTest(const FString& Parameters)
{
    (void)Parameters;
    FCortexSessionConfig Config;
    Config.SessionId = TEXT("test-tokens");
    FCortexCliSession Session(Config);

    FCortexStreamEvent Event;
    Event.Type = ECortexStreamEventType::TextContent;
    Event.Text = TEXT("Hello");
    Event.InputTokens = 1500;
    Event.OutputTokens = 200;
    Event.CacheReadTokens = 800;
    Event.CacheCreationTokens = 100;
    Session.HandleWorkerEvent(Event);

    TestEqual(TEXT("TotalInputTokens after first event"), Session.GetTotalInputTokens(), (int64)1500);
    TestEqual(TEXT("TotalOutputTokens after first event"), Session.GetTotalOutputTokens(), (int64)200);
    TestEqual(TEXT("ConversationContextTokens"), Session.GetConversationContextTokens(), (int64)2400);

    // NewChat should preserve session totals but reset conversation context
    Session.NewChat();
    TestEqual(TEXT("TotalInputTokens after NewChat"), Session.GetTotalInputTokens(), (int64)1500);
    TestEqual(TEXT("ConversationContextTokens after NewChat"), Session.GetConversationContextTokens(), (int64)0);

    // Second event should accumulate
    Session.HandleWorkerEvent(Event);
    TestEqual(TEXT("TotalInputTokens after second event"), Session.GetTotalInputTokens(), (int64)3000);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionModelInfoTest,
    "Cortex.Frontend.Session.ModelInfo",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCliSessionModelInfoTest::RunTest(const FString& Parameters)
{
    (void)Parameters;
    FCortexSessionConfig Config;
    Config.SessionId = TEXT("test-model");
    Config.ProviderId = FName(TEXT("claude"));
    FCortexCliSession Session(Config);

    FCortexStreamEvent InitEvent;
    InitEvent.Type = ECortexStreamEventType::SessionInit;
    InitEvent.Model = TEXT("claude-sonnet-4-6");
    InitEvent.SessionId = TEXT("abc-123");
    Session.HandleWorkerEvent(InitEvent);

    TestEqual(TEXT("ModelId"), Session.GetModelId(), FString(TEXT("claude-sonnet-4-6")));
    TestEqual(TEXT("Provider"), Session.GetProvider(), FString(TEXT("Claude Code")));

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionToolCallTurnIndexTest,
    "Cortex.Frontend.Session.ToolCallTurnIndex",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionBuildCodexExecArgsTest, "Cortex.Frontend.CliSession.BuildCodexExecArgs", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionBuildCodexResumeArgsTest, "Cortex.Frontend.CliSession.BuildCodexResumeArgs", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionLaunchOptionsPinnedAcrossSettingChangeTest, "Cortex.Frontend.CliSession.LaunchOptionsPinnedAcrossSettingChange", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionDefaultLaunchPinsLiveSkipPermissionsTest, "Cortex.Frontend.CliSession.DefaultLaunchPinsLiveSkipPermissions", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexTurnExitPreservesResumableIdleStateTest, "Cortex.Frontend.CliSession.CodexTurnExitPreservesResumableIdleState", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexErrorWithoutThreadDoesNotResumeTest, "Cortex.Frontend.CliSession.CodexErrorWithoutThreadDoesNotResume", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionProcessExitCompletesErrorTurnTest, "Cortex.Frontend.CliSession.ProcessExitCompletesErrorTurn", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionProcessExitDuringSpawnDoesNotCompleteTurnTest, "Cortex.Frontend.CliSession.ProcessExitDuringSpawnDoesNotCompleteTurn", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionSendPromptDoesNotMutatePinnedAccessModeTest, "Cortex.Frontend.CliSession.SendPromptDoesNotMutatePinnedAccessMode", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionCodexOverridePathRecomputesResolvedOptionsTest, "Cortex.Frontend.CliSession.CodexOverridePathRecomputesResolvedOptions", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionLightweightConfigStaysMcpFreeTest, "Cortex.Frontend.CliSession.LightweightConfigStaysMcpFree", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCliSessionToolCallTurnIndexTest::RunTest(const FString& Parameters)
{
    (void)Parameters;
    FCortexSessionConfig Config;
    Config.SessionId = TEXT("test-toolcall-turn");
    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Processing);

    Session.AddUserPromptEntry(TEXT("Do something"));
    // CurrentTurnIndex is now 1

    FCortexStreamEvent ToolEvent;
    ToolEvent.Type = ECortexStreamEventType::ToolUse;
    ToolEvent.ToolName = TEXT("list_actors");
    ToolEvent.ToolCallId = TEXT("call-1");
    Session.HandleWorkerEvent(ToolEvent);

    const TArray<TSharedPtr<FCortexChatEntry>>& Entries = Session.GetChatEntries();
    // Find the tool call entry
    TSharedPtr<FCortexChatEntry> ToolEntry;
    for (const auto& E : Entries)
    {
        if (E->Type == ECortexChatEntryType::ToolCall)
        {
            ToolEntry = E;
            break;
        }
    }

    TestTrue(TEXT("Tool call entry should exist"), ToolEntry.IsValid());
    if (ToolEntry.IsValid())
    {
        TestEqual(TEXT("Tool call TurnIndex should match current turn"),
            ToolEntry->TurnIndex, 1);
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionPendingPromptDrainedAfterSpawnTest,
    "Cortex.Frontend.Session.PendingPromptDrainedAfterSpawn",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCliSessionPendingPromptDrainedAfterSpawnTest::RunTest(const FString& Parameters)
{
    (void)Parameters;
    FCortexSessionConfig Config;
    Config.SessionId = TEXT("test-drain");
    FCortexCliSession Session(Config);

    // Verify the drain transition: Idle -> Processing when pending prompt exists.
    // DrainPendingPromptForTest internally resets state to Idle before running the
    // CAS, so the pre-drain state does not matter. We test that TransitionState
    // correctly moves to Processing when a prompt is pending.
    Session.SetPendingPromptForTest(TEXT("queued message"));  // mutex-safe internally
    Session.DrainPendingPromptForTest();

    TestEqual(TEXT("State should be Processing after draining queued prompt"),
        Session.GetStateForTest(), ECortexSessionState::Processing);

    Session.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionContextTokensIncludesCacheTest,
    "Cortex.Frontend.Session.ContextTokensIncludesCache",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCliSessionContextTokensIncludesCacheTest::RunTest(const FString& Parameters)
{
    (void)Parameters;
    FCortexSessionConfig Config;
    Config.SessionId = TEXT("test-ctx");
    FCortexCliSession Session(Config);

    FCortexStreamEvent Event;
    Event.Type = ECortexStreamEventType::TextContent;
    Event.Text = TEXT("Hello");
    Event.InputTokens = 50;
    Event.OutputTokens = 100;
    Event.CacheReadTokens = 45000;
    Event.CacheCreationTokens = 5000;
    Session.HandleWorkerEvent(Event);

    // Context should be total: input + cache_read + cache_creation = 50050
    TestEqual(TEXT("ConversationContextTokens should include all input sources"),
        Session.GetConversationContextTokens(), static_cast<int64>(50050));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexCliSessionModelFlagTest,
    "Cortex.Frontend.Session.ModelFlag",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCliSessionModelFlagTest::RunTest(const FString& Parameters)
{
    (void)Parameters;
    FCortexSessionConfig DefaultConfig;
    DefaultConfig.SessionId = TEXT("test-model-flag-default");
    DefaultConfig.ProviderId = FName(TEXT("claude_code"));
    DefaultConfig.ResolvedOptions.ProviderId = FName(TEXT("claude_code"));
    DefaultConfig.ResolvedOptions.ProviderDisplayName = TEXT("Claude Code");
    DefaultConfig.ResolvedOptions.ModelId = TEXT("Default");
    FCortexCliSession DefaultSession(DefaultConfig);

    // When model is "Default", no --model flag
    FString CmdLine = DefaultSession.BuildLaunchCommandLine(false, ECortexAccessMode::FullAccess);
    TestFalse(TEXT("Default should not include --model flag"),
        CmdLine.Contains(TEXT("--model")));

    // When model is explicit, --model flag present
    FCortexSessionConfig ExplicitConfig;
    ExplicitConfig.SessionId = TEXT("test-model-flag-explicit");
    ExplicitConfig.ProviderId = FName(TEXT("claude_code"));
    ExplicitConfig.ResolvedOptions.ProviderId = FName(TEXT("claude_code"));
    ExplicitConfig.ResolvedOptions.ProviderDisplayName = TEXT("Claude Code");
    ExplicitConfig.ResolvedOptions.ModelId = TEXT("claude-opus-4-6");
    FCortexCliSession ExplicitSession(ExplicitConfig);
    CmdLine = ExplicitSession.BuildLaunchCommandLine(false, ECortexAccessMode::FullAccess);
    TestTrue(TEXT("Explicit model should include --model flag"),
        CmdLine.Contains(TEXT("--model \"claude-opus-4-6\"")));
    return true;
}

bool FCortexCliSessionBuildCodexExecArgsTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("codex-session");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.ResolvedOptions.EffortLevel = ECortexEffortLevel::Maximum;
    Config.ResolvedOptions.ContextLimitTokens = 1050000;
    Config.bHasLaunchOptions = true;
    Config.LaunchOptions.AccessMode = ECortexAccessMode::Guided;
    Config.LaunchOptions.bSkipPermissions = false;
    Config.LaunchOptions.WorkflowMode = ECortexWorkflowMode::Thorough;
    Config.LaunchOptions.bProjectContext = true;
    Config.LaunchOptions.bAutoContext = true;
    Config.LaunchOptions.CustomDirective = TEXT("Review the scene graph");
    // Codex overrides are read from the config file, so the test brings its own.
    Config.McpConfigPath = FPaths::ConvertRelativePathToFull(
        FPaths::CreateTempFilename(*FPaths::ProjectIntermediateDir(), TEXT("CortexCodexMcp"), TEXT(".json")));
    ON_SCOPE_EXIT { IFileManager::Get().Delete(*Config.McpConfigPath); };
    if (!TestTrue(TEXT("MCP config fixture should be written"), FFileHelper::SaveStringToFile(
        FString(TEXT("{\"mcpServers\":{\"cortex_mcp\":{\"command\":\"uv\",\"args\":[\"run\",\"cortex-mcp\"]}}}")),
        *Config.McpConfigPath)))
    {
        return false;
    }
    Config.WorkingDirectory = TEXT("D:/UnrealProjects/CortexSandbox");

    FCortexCliSession Session(Config);

    TestTrue(TEXT("Session should pin provider id"), Session.GetProviderId() == FName(TEXT("codex")));
    TestTrue(TEXT("Session should pin resolved provider display name"), Session.GetProvider() == TEXT("Codex"));
    TestTrue(TEXT("Session should pin resolved context limit"), Session.GetContextLimitTokens() == static_cast<int64>(1050000));
    TestTrue(TEXT("Session should expose auth command text"), Session.GetAuthCommandText() == TEXT("codex login"));

    const FString CommandLine = Session.BuildLaunchCommandLine(false, ECortexAccessMode::Guided);
    TestTrue(TEXT("Codex launch should include exec json"), CommandLine.Contains(TEXT("exec --json")));
    TestTrue(TEXT("Codex launch should include model flag"), CommandLine.Contains(TEXT("-m \"gpt-5.4\"")));
    TestTrue(TEXT("Codex launch should include xhigh reasoning effort"), CommandLine.Contains(TEXT("-c model_reasoning_effort=xhigh")));
    TestTrue(TEXT("Codex launch should include MCP overrides"), CommandLine.Contains(TEXT("mcp_servers.cortex_mcp.command")));
    TestFalse(TEXT("Codex MCP overrides should not quote the -c flag and value as one argv token"), CommandLine.Contains(TEXT("\"-c mcp_servers.")));
    TestTrue(TEXT("Codex launch should include working directory"), CommandLine.Contains(TEXT("-C \"D:/UnrealProjects/CortexSandbox\"")));
    TestTrue(TEXT("Codex launch should map guided access to workspace-write sandbox"), CommandLine.Contains(TEXT("--sandbox workspace-write")));
    TestFalse(TEXT("Codex launch should not bypass sandbox when skip permissions is false"), CommandLine.Contains(TEXT("--dangerously-bypass-approvals-and-sandbox")));

    return true;
}

bool FCortexCliSessionBuildCodexResumeArgsTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("thread-codex-123");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.ResolvedOptions.EffortLevel = ECortexEffortLevel::High;
    Config.bHasLaunchOptions = true;
    Config.LaunchOptions.AccessMode = ECortexAccessMode::Guided;
    Config.LaunchOptions.bSkipPermissions = false;
    Config.McpConfigPath = FPaths::Combine(FPaths::ProjectDir(), TEXT(".mcp.json"));

    FCortexCliSession Session(Config);
    const FString CommandLine = Session.BuildLaunchCommandLine(true, ECortexAccessMode::Guided);

    TestTrue(TEXT("Codex resume should use exec resume with JSON output"), CommandLine.Contains(TEXT("exec resume --json")));
    TestTrue(TEXT("Codex resume should include provider thread id"), CommandLine.Contains(TEXT("thread-codex-123")));
    TestFalse(TEXT("Codex resume must not pass unsupported --sandbox flag"), CommandLine.Contains(TEXT("--sandbox")));
    TestTrue(TEXT("Codex resume should preserve sandbox mode through config override"), CommandLine.Contains(TEXT("-c sandbox_mode=\\\"workspace-write\\\"")));
    TestFalse(TEXT("Codex resume should not pass working directory flag unsupported by resume"),
        CommandLine.Contains(TEXT(" -C \""), ESearchCase::CaseSensitive));
    return true;
}

bool FCortexCliSessionLaunchOptionsPinnedAcrossSettingChangeTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    const FString TempSettingsPath = FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("CortexFrontend"),
        FString::Printf(TEXT("Task4SessionTest_%s.json"), *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(TempSettingsPath), true);
    FCortexFrontendSettings::SetSettingsFilePathOverrideForTests(TempSettingsPath);
    ON_SCOPE_EXIT
    {
        FCortexFrontendSettings::ClearSettingsFilePathOverrideForTests();
        IFileManager::Get().Delete(*TempSettingsPath);
    };

    FCortexFrontendSettings& Settings = FCortexFrontendSettings::Get();
    UCortexFrontendProviderSettings* ProviderSettings = GetMutableDefault<UCortexFrontendProviderSettings>();
    TestNotNull(TEXT("Provider settings should exist"), ProviderSettings);
    if (!ProviderSettings)
    {
        return false;
    }

    const FString OriginalProviderId = ProviderSettings->ActiveProviderId;
    const ECortexAccessMode OriginalAccessMode = Settings.GetAccessMode();
    const bool OriginalSkipPermissions = Settings.GetSkipPermissions();
    const ECortexWorkflowMode OriginalWorkflow = Settings.GetWorkflowMode();
    const bool OriginalProjectContext = Settings.GetProjectContext();
    const bool OriginalAutoContext = Settings.GetAutoContext();
    const FString OriginalDirective = Settings.GetCustomDirective();
    const ECortexEffortLevel OriginalEffort = Settings.GetEffortLevel();
    const FString OriginalModel = Settings.GetSelectedModel();
    ON_SCOPE_EXIT
    {
        ProviderSettings->ActiveProviderId = OriginalProviderId;
        Settings.SetAccessMode(OriginalAccessMode);
        Settings.SetSkipPermissions(OriginalSkipPermissions);
        Settings.SetWorkflowMode(OriginalWorkflow);
        Settings.SetProjectContext(OriginalProjectContext);
        Settings.SetAutoContext(OriginalAutoContext);
        Settings.SetCustomDirective(OriginalDirective);
        Settings.SetEffortLevel(OriginalEffort);
        Settings.SetSelectedModel(OriginalModel);
        Settings.ClearPendingChanges();
    };

    ProviderSettings->ActiveProviderId = TEXT("claude_code");
    Settings.SetAccessMode(ECortexAccessMode::FullAccess);
    Settings.SetSkipPermissions(false);
    Settings.SetWorkflowMode(ECortexWorkflowMode::Direct);
    Settings.SetProjectContext(false);
    Settings.SetAutoContext(false);
    Settings.SetCustomDirective(TEXT("Live settings changed"));
    Settings.SetEffortLevel(ECortexEffortLevel::High);
    Settings.SetSelectedModel(TEXT("claude-opus-4-6"));

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("pinned-session");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.ResolvedOptions.EffortLevel = ECortexEffortLevel::Medium;
    Config.ResolvedOptions.ContextLimitTokens = 1050000;
    Config.bHasLaunchOptions = true;
    Config.LaunchOptions.AccessMode = ECortexAccessMode::Guided;
    Config.LaunchOptions.bSkipPermissions = true;
    Config.LaunchOptions.WorkflowMode = ECortexWorkflowMode::Thorough;
    Config.LaunchOptions.bProjectContext = true;
    Config.LaunchOptions.bAutoContext = true;
    Config.LaunchOptions.CustomDirective = TEXT("Snapshot this config");

    FCortexCliSession Session(Config);

    TestTrue(TEXT("Pinned provider id should stay codex"), Session.GetProviderId() == FName(TEXT("codex")));
    TestTrue(TEXT("Pinned launch provider id should stay codex"), Session.GetResolvedOptions().ProviderId == FName(TEXT("codex")));
    TestTrue(TEXT("Pinned model should stay gpt-5.4"), Session.GetResolvedOptions().ModelId == TEXT("gpt-5.4"));
    TestTrue(TEXT("Pinned effort should stay medium"), Session.GetResolvedOptions().EffortLevel == ECortexEffortLevel::Medium);

    const FString CommandLine = Session.BuildLaunchCommandLine(false, ECortexAccessMode::Guided);
    TestTrue(TEXT("Pinned Codex launch should still use codex model"), CommandLine.Contains(TEXT("-m \"gpt-5.4\"")));
    TestTrue(TEXT("Pinned Codex launch should still use codex login command text"), Session.GetAuthCommandText() == TEXT("codex login"));
    return true;
}

bool FCortexCliSessionDefaultLaunchPinsLiveSkipPermissionsTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    const FString TempSettingsPath = FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("CortexFrontend"),
        FString::Printf(TEXT("Task4DefaultLaunchTest_%s.json"), *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(TempSettingsPath), true);
    FCortexFrontendSettings::SetSettingsFilePathOverrideForTests(TempSettingsPath);
    ON_SCOPE_EXIT
    {
        FCortexFrontendSettings::ClearSettingsFilePathOverrideForTests();
        IFileManager::Get().Delete(*TempSettingsPath);
    };

    FCortexFrontendSettings& Settings = FCortexFrontendSettings::Get();
    UCortexFrontendProviderSettings* ProviderSettings = GetMutableDefault<UCortexFrontendProviderSettings>();
    TestNotNull(TEXT("Provider settings should exist"), ProviderSettings);
    if (!ProviderSettings)
    {
        return false;
    }

    const FString OriginalProviderId = ProviderSettings->ActiveProviderId;
    const ECortexAccessMode OriginalAccessMode = Settings.GetAccessMode();
    const bool OriginalSkipPermissions = Settings.GetSkipPermissions();
    const ECortexWorkflowMode OriginalWorkflow = Settings.GetWorkflowMode();
    const bool OriginalProjectContext = Settings.GetProjectContext();
    const bool OriginalAutoContext = Settings.GetAutoContext();
    const FString OriginalDirective = Settings.GetCustomDirective();
    const ECortexEffortLevel OriginalEffort = Settings.GetEffortLevel();
    const FString OriginalModel = Settings.GetSelectedModel();
    ON_SCOPE_EXIT
    {
        ProviderSettings->ActiveProviderId = OriginalProviderId;
        Settings.SetAccessMode(OriginalAccessMode);
        Settings.SetSkipPermissions(OriginalSkipPermissions);
        Settings.SetWorkflowMode(OriginalWorkflow);
        Settings.SetProjectContext(OriginalProjectContext);
        Settings.SetAutoContext(OriginalAutoContext);
        Settings.SetCustomDirective(OriginalDirective);
        Settings.SetEffortLevel(OriginalEffort);
        Settings.SetSelectedModel(OriginalModel);
        Settings.ClearPendingChanges();
    };

    ProviderSettings->ActiveProviderId = TEXT("codex");
    Settings.SetAccessMode(ECortexAccessMode::Guided);
    Settings.SetSkipPermissions(false);
    Settings.SetWorkflowMode(ECortexWorkflowMode::Thorough);
    Settings.SetProjectContext(true);
    Settings.SetAutoContext(true);
    Settings.SetCustomDirective(TEXT("Live settings should not leak"));
    Settings.SetEffortLevel(ECortexEffortLevel::Medium);
    Settings.SetSelectedModel(TEXT("gpt-5.4"));

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("default-launch-pinned");
    Config.McpConfigPath = FPaths::Combine(FPaths::ProjectDir(), TEXT(".mcp.json"));

    FCortexCliSession Session(Config);

    const FString LaunchBeforeSettingsChange = Session.BuildLaunchCommandLine(false, ECortexAccessMode::Guided);
    TestFalse(TEXT("Default session should snapshot live skip permissions"), LaunchBeforeSettingsChange.Contains(TEXT("--dangerously-bypass-approvals-and-sandbox")));
    TestTrue(TEXT("Default session should pin codex model from live settings"), LaunchBeforeSettingsChange.Contains(TEXT("-m \"gpt-5.4\"")));

    Settings.SetSkipPermissions(true);
    Settings.SetEffortLevel(ECortexEffortLevel::High);
    Settings.SetSelectedModel(TEXT("claude-opus-4-6"));
    ProviderSettings->ActiveProviderId = TEXT("claude_code");

    const FString LaunchAfterSettingsChange = Session.BuildLaunchCommandLine(false, ECortexAccessMode::Guided);
    TestEqual(TEXT("Launch should remain pinned across live setting changes"), LaunchAfterSettingsChange, LaunchBeforeSettingsChange);
    TestFalse(TEXT("Launch should still not include bypass approvals"), LaunchAfterSettingsChange.Contains(TEXT("--dangerously-bypass-approvals-and-sandbox")));
    TestTrue(TEXT("Launch should still be codex"), LaunchAfterSettingsChange.Contains(TEXT("-m \"gpt-5.4\"")));
    return true;
}

bool FCortexCliSessionCodexTurnExitPreservesResumableIdleStateTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    const FString TempSettingsPath = FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("CortexFrontend"),
        FString::Printf(TEXT("Task4TurnStateTest_%s.json"), *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(TempSettingsPath), true);
    FCortexFrontendSettings::SetSettingsFilePathOverrideForTests(TempSettingsPath);
    ON_SCOPE_EXIT
    {
        FCortexFrontendSettings::ClearSettingsFilePathOverrideForTests();
        IFileManager::Get().Delete(*TempSettingsPath);
    };

    FCortexFrontendSettings& Settings = FCortexFrontendSettings::Get();
    UCortexFrontendProviderSettings* ProviderSettings = GetMutableDefault<UCortexFrontendProviderSettings>();
    TestNotNull(TEXT("Provider settings should exist"), ProviderSettings);
    if (!ProviderSettings)
    {
        return false;
    }

    const FString OriginalProviderId = ProviderSettings->ActiveProviderId;
    const ECortexAccessMode OriginalAccessMode = Settings.GetAccessMode();
    const bool OriginalSkipPermissions = Settings.GetSkipPermissions();
    const ECortexWorkflowMode OriginalWorkflow = Settings.GetWorkflowMode();
    const bool OriginalProjectContext = Settings.GetProjectContext();
    const bool OriginalAutoContext = Settings.GetAutoContext();
    const FString OriginalDirective = Settings.GetCustomDirective();
    const ECortexEffortLevel OriginalEffort = Settings.GetEffortLevel();
    const FString OriginalModel = Settings.GetSelectedModel();
    ON_SCOPE_EXIT
    {
        ProviderSettings->ActiveProviderId = OriginalProviderId;
        Settings.SetAccessMode(OriginalAccessMode);
        Settings.SetSkipPermissions(OriginalSkipPermissions);
        Settings.SetWorkflowMode(OriginalWorkflow);
        Settings.SetProjectContext(OriginalProjectContext);
        Settings.SetAutoContext(OriginalAutoContext);
        Settings.SetCustomDirective(OriginalDirective);
        Settings.SetEffortLevel(OriginalEffort);
        Settings.SetSelectedModel(OriginalModel);
        Settings.ClearPendingChanges();
    };

    ProviderSettings->ActiveProviderId = TEXT("codex");
    Settings.SetAccessMode(ECortexAccessMode::Guided);
    Settings.SetSkipPermissions(false);
    Settings.SetWorkflowMode(ECortexWorkflowMode::Thorough);
    Settings.SetProjectContext(true);
    Settings.SetAutoContext(true);
    Settings.SetCustomDirective(TEXT("Codex lifecycle"));
    Settings.SetEffortLevel(ECortexEffortLevel::Medium);
    Settings.SetSelectedModel(TEXT("gpt-5.4"));

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("placeholder-session");
    Config.McpConfigPath = FPaths::Combine(FPaths::ProjectDir(), TEXT(".mcp.json"));
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::TurnBound;

    FCortexCliSession Session(Config);

    FCortexStreamEvent InitEvent;
    InitEvent.Type = ECortexStreamEventType::SessionInit;
    InitEvent.SessionId = TEXT("thread-codex-123");
    Session.HandleWorkerEvent(InitEvent);

    TestEqual(TEXT("Codex session init should persist real thread id"), Session.GetSessionId(), FString(TEXT("thread-codex-123")));

    Session.SetStateForTest(ECortexSessionState::Processing);

    FCortexStreamEvent ResultEvent;
    ResultEvent.Type = ECortexStreamEventType::Result;
    ResultEvent.ResultText = TEXT("OK");
    ResultEvent.SessionId = TEXT("thread-codex-123");
    Session.HandleWorkerEvent(ResultEvent);
    TestEqual(TEXT("Codex turn completion should wait for process exit before returning idle"), Session.GetState(), ECortexSessionState::AwaitingTurnExit);

    Session.HandleProcessExited(TEXT("Provider CLI process exited"));
    TestEqual(TEXT("Codex process exit after a turn should preserve resumable idle state"), Session.GetState(), ECortexSessionState::Idle);

    const FString ResumeCommand = Session.BuildLaunchCommandLine(true, ECortexAccessMode::Guided);
    TestTrue(TEXT("Codex resume command should use the real thread id"), ResumeCommand.Contains(TEXT("thread-codex-123")));
    TestFalse(TEXT("Codex resume command should not keep the placeholder session id"), ResumeCommand.Contains(TEXT("placeholder-session")));
    return true;
}

bool FCortexCliSessionCodexErrorWithoutThreadDoesNotResumeTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("placeholder-session");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.bHasLaunchOptions = true;
    Config.LaunchOptions.AccessMode = ECortexAccessMode::Guided;
    Config.LaunchOptions.bSkipPermissions = false;
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::TurnBound;

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Processing);

    FCortexStreamEvent ResultEvent;
    ResultEvent.Type = ECortexStreamEventType::Result;
    ResultEvent.ResultText = TEXT("Authentication failed");
    ResultEvent.bIsError = true;
    Session.HandleWorkerEvent(ResultEvent);

    Session.HandleProcessExited(TEXT("Provider CLI process exited"));
    TestEqual(TEXT("Failed first Codex turn without a provider thread should become inactive"), Session.GetState(), ECortexSessionState::Inactive);

    bool bObservedResumeSession = true;
    FCortexCliSession::SetSpawnProcessOverrideForTests(
        [&bObservedResumeSession](FCortexCliSession& InSession, ECortexAccessMode AccessMode, bool bResumeSession)
        {
            bObservedResumeSession = bResumeSession;
            InSession.CompleteSpawnForTests(AccessMode);
            return true;
        });
    ON_SCOPE_EXIT
    {
        FCortexCliSession::ClearSpawnProcessOverrideForTests();
    };

    FCortexPromptRequest Request;
    Request.Prompt = TEXT("Retry after auth");
    Request.AccessMode = ECortexAccessMode::FullAccess;
    TestTrue(TEXT("Retry should be accepted"), Session.SendPrompt(Request));
    TestFalse(TEXT("Retry after first-turn failure should launch fresh Codex exec"), bObservedResumeSession);
    return true;
}

bool FCortexCliSessionProcessExitCompletesErrorTurnTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("exit-error-session");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Processing);

    bool bTurnCompleteCalled = false;
    ECortexSessionState StateObservedInsideDelegate = ECortexSessionState::Processing;
    FCortexTurnResult CapturedResult;
    Session.OnTurnComplete.AddLambda([&Session, &bTurnCompleteCalled, &CapturedResult, &StateObservedInsideDelegate](const FCortexTurnResult& Result)
    {
        bTurnCompleteCalled = true;
        CapturedResult = Result;
        StateObservedInsideDelegate = Session.GetState();
    });

    Session.HandleProcessExited(TEXT("Provider CLI exited before JSON result"));

    TestTrue(TEXT("Unexpected process exit during a turn should complete with an error"), bTurnCompleteCalled);
    TestTrue(TEXT("Synthetic exit result should be marked as error"), CapturedResult.bIsError);
    TestTrue(TEXT("Synthetic exit result should include exit reason"), CapturedResult.ResultText.Contains(TEXT("Provider CLI exited before JSON result")));
    TestEqual(TEXT("Synthetic exit error should publish completion after the session is already inactive"), StateObservedInsideDelegate, ECortexSessionState::Inactive);
    TestEqual(TEXT("Process exit error should leave session inactive"), Session.GetState(), ECortexSessionState::Inactive);
    return true;
}

bool FCortexCliSessionProcessExitDuringSpawnDoesNotCompleteTurnTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("spawn-exit-no-turn");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::TurnBound;

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Spawning);

    bool bTurnCompleteCalled = false;
    Session.OnTurnComplete.AddLambda([&bTurnCompleteCalled](const FCortexTurnResult&)
    {
        bTurnCompleteCalled = true;
    });

    Session.HandleProcessExited(TEXT("Provider CLI failed during spawn"));

    TestFalse(TEXT("Pure spawning failures with no active prompt should not emit synthetic turn completion"), bTurnCompleteCalled);
    TestEqual(TEXT("Pure spawning failures with no active prompt should leave the session inactive"), Session.GetState(), ECortexSessionState::Inactive);
    return true;
}

bool FCortexCliSessionSendPromptDoesNotMutatePinnedAccessModeTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("pinned-access-session");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.ResolvedOptions.ModelId = TEXT("gpt-5.4");
    Config.LifetimePolicy = ECortexSessionLifetimePolicy::TurnBound;
    Config.bHasLaunchOptions = true;
    Config.LaunchOptions.AccessMode = ECortexAccessMode::ReadOnly;
    Config.LaunchOptions.bSkipPermissions = false;

    FCortexCliSession Session(Config);
    Session.SetStateForTest(ECortexSessionState::Idle);

    ECortexAccessMode ObservedAccessMode = ECortexAccessMode::FullAccess;
    FCortexCliSession::SetSpawnProcessOverrideForTests(
        [&ObservedAccessMode](FCortexCliSession& InSession, ECortexAccessMode AccessMode, bool bResumeSession)
        {
            (void)bResumeSession;
            ObservedAccessMode = AccessMode;
            InSession.CompleteSpawnForTests(AccessMode);
            return true;
        });
    ON_SCOPE_EXIT
    {
        FCortexCliSession::ClearSpawnProcessOverrideForTests();
    };

    FCortexPromptRequest Request;
    Request.Prompt = TEXT("Use pinned access");
    Request.AccessMode = ECortexAccessMode::FullAccess;
    TestTrue(TEXT("Prompt should be accepted"), Session.SendPrompt(Request));
    TestEqual(TEXT("Explicit request access should still drive this prompt launch"), ObservedAccessMode, ECortexAccessMode::FullAccess);
    TestEqual(TEXT("Prompt launch should not mutate the session's pinned access mode"), Session.GetPinnedAccessMode(), ECortexAccessMode::ReadOnly);
    return true;
}

bool FCortexCliSessionCodexOverridePathRecomputesResolvedOptionsTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    const FString TempSettingsPath = FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("CortexFrontend"),
        FString::Printf(TEXT("Task4OverrideTest_%s.json"), *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(TempSettingsPath), true);
    FCortexFrontendSettings::SetSettingsFilePathOverrideForTests(TempSettingsPath);
    ON_SCOPE_EXIT
    {
        FCortexFrontendSettings::ClearSettingsFilePathOverrideForTests();
        IFileManager::Get().Delete(*TempSettingsPath);
    };

    FCortexFrontendSettings& Settings = FCortexFrontendSettings::Get();
    UCortexFrontendProviderSettings* ProviderSettings = GetMutableDefault<UCortexFrontendProviderSettings>();
    TestNotNull(TEXT("Provider settings should exist"), ProviderSettings);
    if (!ProviderSettings)
    {
        return false;
    }

    const FString OriginalProviderId = ProviderSettings->ActiveProviderId;
    const ECortexAccessMode OriginalAccessMode = Settings.GetAccessMode();
    const bool OriginalSkipPermissions = Settings.GetSkipPermissions();
    const ECortexWorkflowMode OriginalWorkflow = Settings.GetWorkflowMode();
    const bool OriginalProjectContext = Settings.GetProjectContext();
    const bool OriginalAutoContext = Settings.GetAutoContext();
    const FString OriginalDirective = Settings.GetCustomDirective();
    const ECortexEffortLevel OriginalEffort = Settings.GetEffortLevel();
    const FString OriginalModel = Settings.GetSelectedModel();
    ON_SCOPE_EXIT
    {
        ProviderSettings->ActiveProviderId = OriginalProviderId;
        Settings.SetAccessMode(OriginalAccessMode);
        Settings.SetSkipPermissions(OriginalSkipPermissions);
        Settings.SetWorkflowMode(OriginalWorkflow);
        Settings.SetProjectContext(OriginalProjectContext);
        Settings.SetAutoContext(OriginalAutoContext);
        Settings.SetCustomDirective(OriginalDirective);
        Settings.SetEffortLevel(OriginalEffort);
        Settings.SetSelectedModel(OriginalModel);
        Settings.ClearPendingChanges();
    };

    ProviderSettings->ActiveProviderId = TEXT("codex");
    Settings.SetSelectedModel(TEXT("gpt-5.4"));
    Settings.SetEffortLevel(ECortexEffortLevel::Medium);

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("override-session");
    Config.ModelId = TEXT("gpt-5.3-codex-spark");
    Config.EffortLevel = ECortexEffortLevel::Default;

    FCortexCliSession Session(Config);

    TestEqual(TEXT("Override path should keep provider codex"), Session.GetProviderId(), FName(TEXT("codex")));
    TestEqual(TEXT("Override path should keep the overridden model"), Session.GetResolvedOptions().ModelId, FString(TEXT("gpt-5.3-codex-spark")));
    TestEqual(TEXT("Override path should recompute effort for the overridden model"), static_cast<uint8>(Session.GetResolvedOptions().EffortLevel), static_cast<uint8>(ECortexEffortLevel::Medium));
    TestEqual(TEXT("Override path should recompute context limit for the overridden model"), Session.GetContextLimitTokens(), static_cast<int64>(128000));

    const FString LaunchCommand = Session.BuildLaunchCommandLine(false, ECortexAccessMode::Guided);
    TestTrue(TEXT("Override path should use the overridden model in the launch command"), LaunchCommand.Contains(TEXT("-m \"gpt-5.3-codex-spark\"")));
    TestTrue(TEXT("Override path should use the recomputed effort in the launch command"), LaunchCommand.Contains(TEXT("-c model_reasoning_effort=medium")));
    return true;
}

bool FCortexCliSessionLightweightConfigStaysMcpFreeTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    const FString TempSettingsPath = FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("CortexFrontend"),
        FString::Printf(TEXT("Task5LightweightConfig_%s.json"), *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(TempSettingsPath), true);
    FCortexFrontendSettings::SetSettingsFilePathOverrideForTests(TempSettingsPath);
    ON_SCOPE_EXIT
    {
        FCortexFrontendSettings::ClearSettingsFilePathOverrideForTests();
        IFileManager::Get().Delete(*TempSettingsPath);
    };

    FCortexFrontendSettings& Settings = FCortexFrontendSettings::Get();
    UCortexFrontendProviderSettings* ProviderSettings = GetMutableDefault<UCortexFrontendProviderSettings>();
    TestNotNull(TEXT("Provider settings should exist"), ProviderSettings);
    if (!ProviderSettings)
    {
        return false;
    }

    const FString OriginalProviderId = ProviderSettings->ActiveProviderId;
    const ECortexAccessMode OriginalAccessMode = Settings.GetAccessMode();
    const bool OriginalSkipPermissions = Settings.GetSkipPermissions();
    const ECortexWorkflowMode OriginalWorkflow = Settings.GetWorkflowMode();
    const bool OriginalProjectContext = Settings.GetProjectContext();
    const bool OriginalAutoContext = Settings.GetAutoContext();
    const FString OriginalDirective = Settings.GetCustomDirective();
    const ECortexEffortLevel OriginalEffort = Settings.GetEffortLevel();
    const FString OriginalModel = Settings.GetSelectedModel();
    ON_SCOPE_EXIT
    {
        ProviderSettings->ActiveProviderId = OriginalProviderId;
        Settings.SetAccessMode(OriginalAccessMode);
        Settings.SetSkipPermissions(OriginalSkipPermissions);
        Settings.SetWorkflowMode(OriginalWorkflow);
        Settings.SetProjectContext(OriginalProjectContext);
        Settings.SetAutoContext(OriginalAutoContext);
        Settings.SetCustomDirective(OriginalDirective);
        Settings.SetEffortLevel(OriginalEffort);
        Settings.SetSelectedModel(OriginalModel);
        Settings.ClearPendingChanges();
    };

    ProviderSettings->ActiveProviderId = TEXT("codex");
    Settings.SetAccessMode(ECortexAccessMode::Guided);
    Settings.SetSkipPermissions(true);
    Settings.SetWorkflowMode(ECortexWorkflowMode::Thorough);
    Settings.SetProjectContext(true);
    Settings.SetAutoContext(true);
    Settings.SetCustomDirective(TEXT("Should not leak into lightweight session"));
    Settings.SetEffortLevel(ECortexEffortLevel::Medium);
    Settings.SetSelectedModel(TEXT("gpt-5.4"));

    FCortexSessionConfig LightweightConfig = FCortexFrontendModule::CreateLightweightSessionConfig();
    LightweightConfig.SessionId = TEXT("lightweight-session");
    LightweightConfig.SystemPrompt = TEXT("Conversion system prompt");

    FCortexCliSession Session(LightweightConfig);
    const FString CommandLine = Session.BuildLaunchCommandLine(false, ECortexAccessMode::Guided);

    TestEqual(TEXT("Lightweight config should keep the active provider"), Session.GetProviderId(), FName(TEXT("codex")));
    TestTrue(TEXT("Lightweight config should keep the active model"), CommandLine.Contains(TEXT("-m \"gpt-5.4\"")));
    TestTrue(TEXT("Lightweight config should disable project context"), !LightweightConfig.LaunchOptions.bProjectContext);
    TestTrue(TEXT("Lightweight config should disable auto context"), !LightweightConfig.LaunchOptions.bAutoContext);
    TestEqual(TEXT("Lightweight config should explicitly use turn-bound lifetime"), LightweightConfig.LifetimePolicy, ECortexSessionLifetimePolicy::TurnBound);
    TestFalse(TEXT("Lightweight config should not include MCP server overrides"), CommandLine.Contains(TEXT("mcp_servers.cortex_mcp")));
    TestFalse(TEXT("Lightweight config should not include an MCP config path"), CommandLine.Contains(TEXT(".mcp.json")));
    return true;
}

// Task 16 RED: the default Codex instruction block states the access mode twice — once in the
// prose sentence and once in the appended policy block. Exactly one current access policy allowed.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexInputAreaResolutionCodexDefaultTurnAccessModeTest,
    "Cortex.Frontend.InputArea.Resolution.CodexDefaultTurnStatesAccessModeOnce",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexInputAreaResolutionCodexDefaultTurnAccessModeTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("session-task16-default");
    Config.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.bHasLaunchOptions = true;
    Config.LaunchOptions.AccessMode = ECortexAccessMode::Guided;
    Config.LaunchOptions.WorkflowMode = ECortexWorkflowMode::Thorough;
    Config.LaunchOptions.bProjectContext = true;
    Config.LaunchOptions.bAutoContext = true;

    FCortexCliSession Session(Config);
    const FString Envelope = Session.BuildPromptEnvelope(TEXT("Inspect the current selection"), ECortexAccessMode::Guided);

    TestEqual(TEXT("Default Codex turn states the access mode exactly once"),
        CountOccurrences(Envelope, TEXT("Current access mode:")), 1);
    TestTrue(TEXT("Default Codex turn keeps the current access mode value"),
        Envelope.Contains(TEXT("Current access mode: Guided")));
    TestTrue(TEXT("Default Codex turn keeps the appended access policy"),
        Envelope.Contains(TEXT("Workflow mode: Thorough")));
    TestTrue(TEXT("Default Codex turn keeps the project-context policy"),
        Envelope.Contains(TEXT("Project context: Enabled")));
    TestTrue(TEXT("Default Codex turn preserves the user prompt"),
        Envelope.Contains(TEXT("Inspect the current selection")));
    return true;
}

// Task 16: a custom system prompt keeps its own text and must not lose the appended access policy.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexInputAreaResolutionCodexCustomTurnAccessModeTest,
    "Cortex.Frontend.InputArea.Resolution.CodexCustomTurnKeepsAppendedAccessPolicy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexInputAreaResolutionCodexCustomTurnAccessModeTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("session-task16-custom");
    Config.ProviderId = FName(TEXT("codex"));
    Config.SystemPrompt = TEXT("You are a QA test engineer agent.");
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.bHasLaunchOptions = true;
    Config.LaunchOptions.AccessMode = ECortexAccessMode::Guided;
    Config.LaunchOptions.WorkflowMode = ECortexWorkflowMode::Thorough;
    Config.LaunchOptions.bProjectContext = true;
    Config.LaunchOptions.bAutoContext = true;

    FCortexCliSession Session(Config);
    const FString Envelope = Session.BuildPromptEnvelope(TEXT("Generate a scenario"), ECortexAccessMode::Guided);

    TestEqual(TEXT("Custom Codex turn states the access mode exactly once"),
        CountOccurrences(Envelope, TEXT("Current access mode:")), 1);
    TestTrue(TEXT("Custom Codex turn keeps the custom system prompt"),
        Envelope.Contains(TEXT("You are a QA test engineer agent.")));
    TestTrue(TEXT("Custom Codex turn keeps the appended access policy"),
        Envelope.Contains(TEXT("Workflow mode: Thorough")));
    TestTrue(TEXT("Custom Codex turn keeps the project-context policy"),
        Envelope.Contains(TEXT("Project context: Enabled")));
    TestTrue(TEXT("Custom Codex turn preserves the user prompt"),
        Envelope.Contains(TEXT("Generate a scenario")));
    return true;
}

// Task 16: a resumed Codex turn must carry the same single access policy in the prompt
// envelope and in the resumed launch command.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexInputAreaResolutionCodexResumedTurnAccessModeTest,
    "Cortex.Frontend.InputArea.Resolution.CodexResumedTurnKeepsAccessPolicy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexInputAreaResolutionCodexResumedTurnAccessModeTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexSessionConfig Config;
    Config.SessionId = TEXT("thread-task16-resumed");
    Config.ProviderId = FName(TEXT("codex"));
    Config.SystemPrompt = TEXT("You are a QA test engineer agent.");
    Config.ResolvedOptions.ProviderId = FName(TEXT("codex"));
    Config.ResolvedOptions.ProviderDisplayName = TEXT("Codex");
    Config.bHasLaunchOptions = true;
    Config.LaunchOptions.AccessMode = ECortexAccessMode::Guided;
    Config.LaunchOptions.WorkflowMode = ECortexWorkflowMode::Thorough;
    Config.LaunchOptions.bProjectContext = true;
    Config.LaunchOptions.bAutoContext = true;
    Config.LaunchOptions.bSkipPermissions = false;

    FCortexCliSession Session(Config);

    const FString Envelope = Session.BuildPromptEnvelope(TEXT("Continue"), ECortexAccessMode::Guided);
    TestEqual(TEXT("Resumed Codex turn states the access mode exactly once"),
        CountOccurrences(Envelope, TEXT("Current access mode:")), 1);
    TestTrue(TEXT("Resumed Codex turn keeps the appended access policy"),
        Envelope.Contains(TEXT("Workflow mode: Thorough")));

    const FString ResumeCommand = Session.BuildLaunchCommandLine(true, ECortexAccessMode::Guided);
    TestTrue(TEXT("Resumed Codex launch keeps the resume form"),
        ResumeCommand.Contains(TEXT("exec resume --json")));
    TestEqual(TEXT("Resumed Codex launch applies the access-mode sandbox exactly once"),
        CountOccurrences(ResumeCommand, TEXT("sandbox_mode=")), 1);
    TestTrue(TEXT("Resumed Codex launch applies the Guided sandbox"),
        ResumeCommand.Contains(TEXT("workspace-write")));
    return true;
}
