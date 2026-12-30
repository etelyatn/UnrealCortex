#include "Misc/AutomationTest.h"
#include "Editor.h"
#include "CortexEditorCommandHandler.h"
#include "CortexTypes.h"

/**
 * `editor.start_pie` declares what it accepts. It reads only `mode`, `disable_blueprint_breakpoints`,
 * `allow_errored_blueprints`, `save_dir` and `save_seed`, so publishing `map_name` and `spawn_player` advertises parameters the command ignores.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexEditorStartPIESchemaTest,
    "Cortex.Editor.PIE.StartPIE.SchemaDeclaresOnlyReadParams",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorStartPIESchemaTest::RunTest(const FString& Parameters)
{
    (void)Parameters;

    FCortexEditorCommandHandler Handler;
    const TArray<FCortexCommandInfo> Commands = Handler.GetSupportedCommands();

    const FCortexCommandInfo* StartPIE = Commands.FindByPredicate(
        [](const FCortexCommandInfo& Command) { return Command.Name == TEXT("start_pie"); });
    if (!TestNotNull(TEXT("editor.start_pie must be declared"), StartPIE))
    {
        return true;
    }

    TArray<FString> DeclaredParams;
    for (const FCortexParamInfo& Param : StartPIE->Params)
    {
        DeclaredParams.Add(Param.Name);
    }

    DeclaredParams.Sort();
    TestEqual(
        *FString::Printf(TEXT("start_pie must declare only the parameters it reads (got: %s)"), *FString::Join(DeclaredParams, TEXT(", "))),
        FString::Join(DeclaredParams, TEXT(",")),
        FString(TEXT("allow_errored_blueprints,disable_blueprint_breakpoints,mode,save_dir,save_seed")));

    // Both modes are listed in the published description, for start_pie and restart_pie alike, and both
    // commands publish the breakpoint option that start_pie applies.
    for (const TCHAR* CommandName : { TEXT("start_pie"), TEXT("restart_pie") })
    {
        const FCortexCommandInfo* Command = Commands.FindByPredicate(
            [CommandName](const FCortexCommandInfo& Candidate) { return Candidate.Name == CommandName; });
        if (!TestNotNull(*FString::Printf(TEXT("%s must be declared"), CommandName), Command))
        {
            continue;
        }
        const FCortexParamInfo* Mode = Command->Params.FindByPredicate(
            [](const FCortexParamInfo& Param) { return Param.Name == TEXT("mode"); });
        if (TestNotNull(*FString::Printf(TEXT("%s declares mode"), CommandName), Mode))
        {
            TestTrue(*FString::Printf(TEXT("%s lists selected_viewport"), CommandName), Mode->Description.Contains(TEXT("selected_viewport")));
            TestTrue(*FString::Printf(TEXT("%s lists new_window"), CommandName), Mode->Description.Contains(TEXT("new_window")));
        }
        const FCortexParamInfo* Breakpoints = Command->Params.FindByPredicate(
            [](const FCortexParamInfo& Param) { return Param.Name == TEXT("disable_blueprint_breakpoints"); });
        if (TestNotNull(*FString::Printf(TEXT("%s declares disable_blueprint_breakpoints"), CommandName), Breakpoints))
        {
            TestEqual(*FString::Printf(TEXT("%s declares the option as a boolean"), CommandName), Breakpoints->Type, FString(TEXT("boolean")));
            TestFalse(*FString::Printf(TEXT("%s does not require the option"), CommandName), Breakpoints->bRequired);
        }
        const FCortexParamInfo* Allowed = Command->Params.FindByPredicate(
            [](const FCortexParamInfo& Param) { return Param.Name == TEXT("allow_errored_blueprints"); });
        if (TestNotNull(*FString::Printf(TEXT("%s declares allow_errored_blueprints"), CommandName), Allowed))
        {
            TestEqual(*FString::Printf(TEXT("%s declares the list as an array"), CommandName), Allowed->Type, FString(TEXT("array")));
            TestFalse(*FString::Printf(TEXT("%s does not require the list"), CommandName), Allowed->bRequired);
        }
    }

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexEditorStartPIERejectsUnknownModeTest,
    "Cortex.Editor.StartPIE.RejectsUnknownMode",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorStartPIERejectsUnknownModeTest::RunTest(const FString& Parameters)
{
    (void)Parameters;
    if (GEditor == nullptr || GEditor->PlayWorld != nullptr || GEditor->IsPlaySessionInProgress())
    {
        AddError(TEXT("The mode refusal test requires an editor with no PIE session"));
        return false;
    }

    FCortexEditorCommandHandler Handler;
    bool bCallbackRan = false;

    for (const TCHAR* Mode : { TEXT("new-window"), TEXT("floating"), TEXT("") })
    {
        const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
        Params->SetStringField(TEXT("mode"), Mode);

        const FCortexCommandResult Result = Handler.Execute(
            TEXT("start_pie"), Params, [&bCallbackRan](FCortexCommandResult) { bCallbackRan = true; });
        TestFalse(*FString::Printf(TEXT("mode '%s' is refused"), Mode), Result.bSuccess);
        TestFalse(TEXT("a refusal is answered immediately, not deferred"), Result.bIsDeferred);
        TestEqual(TEXT("refusal code"), Result.ErrorCode, FString(TEXT("INVALID_FIELD")));
        TestTrue(TEXT("the refusal names selected_viewport"), Result.ErrorMessage.Contains(TEXT("selected_viewport")));
        TestTrue(TEXT("the refusal names new_window"), Result.ErrorMessage.Contains(TEXT("new_window")));
    }

    const TSharedPtr<FJsonObject> NumberMode = MakeShared<FJsonObject>();
    NumberMode->SetNumberField(TEXT("mode"), 1);
    const FCortexCommandResult NumberResult = Handler.Execute(TEXT("start_pie"), NumberMode, [&bCallbackRan](FCortexCommandResult) { bCallbackRan = true; });
    TestFalse(TEXT("a non-string mode is refused"), NumberResult.bSuccess);
    TestEqual(TEXT("non-string refusal code"), NumberResult.ErrorCode, FString(TEXT("INVALID_FIELD")));

    TestFalse(TEXT("no refused request registered a deferred callback"), bCallbackRan);
    TestFalse(TEXT("no refused request queued a PIE session"), GEditor->IsPlaySessionInProgress());
    const FCortexCommandResult State = Handler.Execute(TEXT("get_pie_state"), MakeShared<FJsonObject>());
    TestTrue(TEXT("get_pie_state succeeds"), State.bSuccess);
    if (State.Data.IsValid())
    {
        TestFalse(TEXT("PIE state is unchanged"), State.Data->GetBoolField(TEXT("is_active")));
        TestFalse(TEXT("PIE did not enter a transition"), State.Data->GetBoolField(TEXT("is_transition")));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexEditorRestartPIERejectsUnknownModeTest,
    "Cortex.Editor.RestartPIE.RejectsUnknownMode",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexEditorRestartPIERejectsUnknownModeTest::RunTest(const FString& Parameters)
{
    (void)Parameters;
    FCortexEditorCommandHandler Handler;
    const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("mode"), TEXT("bogus"));

    // The mode is checked before PIE-active state, so a bad mode is reported even though PIE is not running and
    // nothing is stopped.
    const FCortexCommandResult Result = Handler.Execute(TEXT("restart_pie"), Params, [](FCortexCommandResult) {});
    TestFalse(TEXT("restart_pie refuses an unknown mode"), Result.bSuccess);
    TestFalse(TEXT("a refusal is not deferred"), Result.bIsDeferred);
    TestEqual(TEXT("refusal code"), Result.ErrorCode, FString(TEXT("INVALID_FIELD")));
    TestTrue(TEXT("the refusal names new_window"), Result.ErrorMessage.Contains(TEXT("new_window")));
    return true;
}
