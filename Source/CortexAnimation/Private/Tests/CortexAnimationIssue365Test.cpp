// Issue 365: animation commands accept the generated class path of the AnimBlueprint asset.

#include "Misc/AutomationTest.h"

#include "CortexAnimationCommandHandler.h"
#include "CortexAnimationTestAnimBlueprint.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "Kismet2/KismetEditorUtilities.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAnimationIssue365GeneratedClassPathTest,
	"Cortex.Animation.Issue365.GeneratedClassPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexAnimationIssue365GeneratedClassPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FString Suffix = CortexAnimTest::MakeFixtureSuffix();
	UAnimBlueprint* AnimBlueprint = CortexAnimTest::MakeAnimBlueprint(Suffix);
	if (!TestNotNull(TEXT("AnimBlueprint fixture created"), AnimBlueprint))
	{
		CortexAnimTest::DestroyAnimBlueprint(AnimBlueprint);
		return false;
	}
	FKismetEditorUtilities::CompileBlueprint(AnimBlueprint);
	if (!TestNotNull(TEXT("the fixture has a generated class"), AnimBlueprint->GeneratedClass.Get()))
	{
		CortexAnimTest::DestroyAnimBlueprint(AnimBlueprint);
		return false;
	}

	const FString AssetPath = AnimBlueprint->GetPathName();
	const FString ClassPath = AnimBlueprint->GeneratedClass->GetPathName();
	TestNotEqual(TEXT("the generated class path differs from the asset path"), ClassPath, AssetPath);

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("anim"), TEXT("Cortex Animation"), TEXT("1.0.0"),
		MakeShared<FCortexAnimationCommandHandler>());

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), ClassPath);
	const FCortexCommandResult Result = Router.Execute(TEXT("anim.get_animbp_info"), Params);

	TestTrue(*FString::Printf(TEXT("get_animbp_info accepts the generated class path (%s: %s)"),
		*Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess && Result.Data.IsValid());
	if (Result.bSuccess && Result.Data.IsValid())
	{
		TestEqual(TEXT("the response names the asset object path"),
			Result.Data->GetStringField(TEXT("asset_path")), AssetPath);
		TestEqual(TEXT("the response names the generated class"),
			Result.Data->GetStringField(TEXT("generated_class")), ClassPath);
	}

	CortexAnimTest::DestroyAnimBlueprint(AnimBlueprint);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
