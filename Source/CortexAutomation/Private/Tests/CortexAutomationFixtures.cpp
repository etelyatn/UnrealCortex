#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/IConsoleManager.h"

// Test-owned fixtures also permit observable end-to-end MCP verification in a development editor.
// Both fixtures pass quickly by default; the CVars drive failure, delay, timeout and cancel proofs.
static TAutoConsoleVariable<int32> GCortexAutomationFixtureShouldFail(
	TEXT("Cortex.Automation.Fixture.ShouldFail"),
	0,
	TEXT("When non-zero, Cortex.Automation.Fixture.AlphaFast records an injected error."),
	ECVF_Default);

static TAutoConsoleVariable<float> GCortexAutomationFixtureDelaySeconds(
	TEXT("Cortex.Automation.Fixture.DelaySeconds"),
	0.0f,
	TEXT("Seconds Cortex.Automation.Fixture.BravoDelay waits in a latent command before completing."),
	ECVF_Default);

class FCortexAutomationFixtureDelayCommand : public IAutomationLatentCommand
{
public:
	explicit FCortexAutomationFixtureDelayCommand(double InDelaySeconds)
		: DelaySeconds(FMath::Max(0.0, InDelaySeconds))
	{
	}

	virtual bool Update() override
	{
		if (UpdateStartTime == 0.0)
		{
			UpdateStartTime = FPlatformTime::Seconds();
		}
		return FPlatformTime::Seconds() - UpdateStartTime >= DelaySeconds;
	}

private:
	double DelaySeconds = 0.0;
	double UpdateStartTime = 0.0;
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAutomationFixtureAlphaFastTest,
	"Cortex.Automation.Fixture.AlphaFast",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAutomationFixtureAlphaFastTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (GCortexAutomationFixtureShouldFail.GetValueOnGameThread() != 0)
	{
		AddError(TEXT("Injected automation failure from Cortex.Automation.Fixture.AlphaFast"));
		return false;
	}
	TestEqual(TEXT("AlphaFast fixture runs with the failure CVar disabled"),
		GCortexAutomationFixtureShouldFail.GetValueOnGameThread(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAutomationFixtureBravoDelayTest,
	"Cortex.Automation.Fixture.BravoDelay",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAutomationFixtureBravoDelayTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const double DelaySeconds = static_cast<double>(GCortexAutomationFixtureDelaySeconds.GetValueOnGameThread());
	TestTrue(TEXT("BravoDelay fixture delay is finite and non-negative"), DelaySeconds >= 0.0 && DelaySeconds < 3600.0);
	if (DelaySeconds > 0.0)
	{
		ADD_LATENT_AUTOMATION_COMMAND(FCortexAutomationFixtureDelayCommand(DelaySeconds));
	}
	return true;
}

#endif
