#include "Misc/AutomationTest.h"
#include "CortexPIEUtils.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexPIEUtilsGetPIEWorldNullTest,
	"Cortex.Editor.Utils.GetPIEWorldReturnsNullWhenNotPlaying",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexPIEUtilsGetPIEWorldNullTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UWorld* World = FCortexPIEUtils::GetPIEWorld();
	TestNull(TEXT("PIE world should be null when not playing"), World);
	return true;
}
