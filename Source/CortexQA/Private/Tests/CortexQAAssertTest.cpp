#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "CortexQACommandHandler.h"

namespace
{
    FCortexCommandRouter CreateQARouterAssert()
    {
        FCortexCommandRouter Router;
        Router.RegisterDomain(TEXT("qa"), TEXT("Cortex QA"), TEXT("1.0.1"),
            MakeShared<FCortexQACommandHandler>());
        return Router;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexQAAssertStateNoPIETest,
    "Cortex.QA.Assert.AssertState.NoPIE",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQAAssertStateNoPIETest::RunTest(const FString& Parameters)
{
    FCortexCommandRouter Router = CreateQARouterAssert();
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("type"), TEXT("delay"));
    Params->SetBoolField(TEXT("value"), true);

    const FCortexCommandResult Result = Router.Execute(TEXT("qa.assert_state"), Params);
    TestFalse(TEXT("assert_state should fail when PIE is not active"), Result.bSuccess);
    TestEqual(TEXT("assert_state should return PIE_NOT_ACTIVE"), Result.ErrorCode, CortexErrorCodes::PIENotActive);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexQAAssertStateRefusesExpectedTest,
    "Cortex.QA.Assert.AssertState.RefusesExpected",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexQAAssertStateRefusesExpectedTest::RunTest(const FString& Parameters)
{
    FCortexCommandRouter Router = CreateQARouterAssert();
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("type"), TEXT("delay"));
    Params->SetBoolField(TEXT("expected"), true);

    const FCortexCommandResult Result = Router.Execute(TEXT("qa.assert_state"), Params);
    TestFalse(TEXT("assert_state should refuse a value it does not compare"), Result.bSuccess);
    TestEqual(TEXT("assert_state expected should be an unknown param"), Result.ErrorCode, CortexErrorCodes::InvalidField);
    return true;
}
