// Issue 365: editor asset actions accept the generated class path of the asset they open.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "AssetRegistry/AssetRegistryModule.h"
#include "Curves/CurveFloat.h"
#include "Editor.h"
#include "Misc/Guid.h"
#include "Operations/CortexEditorTurnaroundOps.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorIssue365OpenAssetClassPathTest,
	"Cortex.Editor.Issue365.OpenAssetClassPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorIssue365OpenAssetClassPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString PackageName = FString::Printf(TEXT("/Game/Temp/EditorIssue365_%s/Curve"), *Suffix);
	UPackage* Package = CreatePackage(*PackageName);
	UCurveFloat* Asset = NewObject<UCurveFloat>(Package, TEXT("Curve"), RF_Public | RF_Standalone);
	if (!TestNotNull(TEXT("curve fixture created"), Asset))
	{
		Package->MarkAsGarbage();
		return false;
	}
	FAssetRegistryModule::AssetCreated(Asset);

	const FString ClassPath = Asset->GetPathName() + TEXT("_C");
	FString ErrorCode;
	FString Failure;
	UObject* Opened = FCortexEditorTurnaroundOps::OpenAssetInEditor(ClassPath, ErrorCode, Failure);
	TestTrue(*FString::Printf(TEXT("the generated class path opens the asset (%s: %s)"), *ErrorCode, *Failure),
		Opened == Asset);

	if (UAssetEditorSubsystem* AssetEditors = GEditor ? GEditor->GetEditorSubsystem<UAssetEditorSubsystem>() : nullptr)
	{
		AssetEditors->CloseAllEditorsForAsset(Asset);
	}

	Package->ClearDirtyFlag();
	Asset->ClearFlags(RF_Standalone);
	Asset->MarkAsGarbage();
	Package->ClearFlags(RF_Standalone);
	Package->MarkAsGarbage();
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
