#include "Misc/AutomationTest.h"

#include "CortexMetaSoundTestUtils.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundCreateSourceTest,
	"Cortex.MetaSound.Create.Source",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundCreateSourceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexMetaSoundCommandHandler Handler;
	const FString LoopPath = CortexMetaSoundTest::MakeAssetPath(TEXT("MS_Loop"));
	const FString SavedPath = CortexMetaSoundTest::MakeAssetPath(TEXT("MS_Saved"));

	const TSharedPtr<FJsonObject> Loop = CortexMetaSoundTest::CreateSource(
		*this, Handler, LoopPath, TEXT("stereo"), /*bOneShot=*/false, /*bSave=*/false);
	if (TestNotNull(TEXT("create_source returns data"), Loop.Get()))
	{
		TestTrue(TEXT("created is true"), Loop->GetBoolField(TEXT("created")));
		TestEqual(TEXT("asset class is MetaSoundSource"), Loop->GetStringField(TEXT("asset_class")), TEXT("MetaSoundSource"));
		TestEqual(TEXT("format is stereo"), Loop->GetStringField(TEXT("format")), TEXT("stereo"));
		TestFalse(TEXT("one_shot is false for a loop source"), Loop->GetBoolField(TEXT("one_shot")));
		TestEqual(TEXT("a new source has one page"), CortexMetaSoundTest::ArrayField(Loop, TEXT("pages"))->Num(), 1);
		TestTrue(TEXT("stereo output node Audio:0 exists"),
			CortexMetaSoundTest::HasNodeNameContaining(Loop, TEXT("Audio:0")));
		TestTrue(TEXT("stereo output node Audio:1 exists"),
			CortexMetaSoundTest::HasNodeNameContaining(Loop, TEXT("Audio:1")));
	}

	const TSharedPtr<FJsonObject> Saved = CortexMetaSoundTest::CreateSource(
		*this, Handler, SavedPath, TEXT("mono"), /*bOneShot=*/true, /*bSave=*/true);
	if (TestNotNull(TEXT("saved create_source returns data"), Saved.Get()))
	{
		TestTrue(TEXT("one-shot source reports one_shot"), Saved->GetBoolField(TEXT("one_shot")));
		const TArray<TSharedPtr<FJsonValue>>* SavedPackages = CortexMetaSoundTest::ArrayField(Saved, TEXT("saved_packages"));
		TestTrue(TEXT("save writes a package"), SavedPackages != nullptr && SavedPackages->Num() == 1);
	}

	const FString PackageName = FPackageName::ObjectPathToPackageName(SavedPath);
	TestTrue(TEXT("save writes the asset file to disk"), FPackageName::DoesPackageExist(PackageName));
	UObject* Reloaded = LoadObject<UObject>(nullptr, *SavedPath);
	TestTrue(TEXT("the saved source reloads"), Reloaded != nullptr);

	CortexMetaSoundTest::DeleteAsset(LoopPath);
	CortexMetaSoundTest::DeleteAsset(SavedPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundCreatePatchTest,
	"Cortex.MetaSound.Create.Patch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundCreatePatchTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexMetaSoundCommandHandler Handler;
	const FString PatchPath = CortexMetaSoundTest::MakeAssetPath(TEXT("MSP_Test"));

	const TSharedPtr<FJsonObject> Patch = CortexMetaSoundTest::CreatePatch(
		*this, Handler, PatchPath, /*bSave=*/true);
	if (TestNotNull(TEXT("create_patch returns data"), Patch.Get()))
	{
		TestTrue(TEXT("created is true"), Patch->GetBoolField(TEXT("created")));
		TestEqual(TEXT("asset class is MetaSoundPatch"), Patch->GetStringField(TEXT("asset_class")), TEXT("MetaSoundPatch"));
	}

	const FString PackageName = FPackageName::ObjectPathToPackageName(PatchPath);
	TestTrue(TEXT("save writes the patch file to disk"), FPackageName::DoesPackageExist(PackageName));
	TestTrue(TEXT("the saved patch reloads"), LoadObject<UObject>(nullptr, *PatchPath) != nullptr);

	CortexMetaSoundTest::DeleteAsset(PatchPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundCreateRefusalsTest,
	"Cortex.MetaSound.Create.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundCreateRefusalsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexMetaSoundCommandHandler Handler;
	const FString AssetPath = CortexMetaSoundTest::MakeAssetPath(TEXT("MS_Refusal"));

	if (!TestNotNull(TEXT("initial create returns data"),
		CortexMetaSoundTest::CreateSource(*this, Handler, AssetPath, TEXT("mono"), true, false).Get()))
	{
		return false;
	}

	const FCortexCommandResult Duplicate = CortexMetaSoundTest::Run(
		Handler, TEXT("create_source"), CortexMetaSoundTest::ParamsWithPath(AssetPath));
	TestFalse(TEXT("create_source refuses an existing asset"), Duplicate.bSuccess);
	TestEqual(TEXT("duplicate reports ASSET_ALREADY_EXISTS"), Duplicate.ErrorCode, TEXT("ASSET_ALREADY_EXISTS"));

	TSharedPtr<FJsonObject> BadFormatParams = CortexMetaSoundTest::ParamsWithPath(
		CortexMetaSoundTest::MakeAssetPath(TEXT("MS_BadFormat")));
	BadFormatParams->SetStringField(TEXT("format"), TEXT("dolby_atmos"));
	const FCortexCommandResult BadFormat = CortexMetaSoundTest::Run(Handler, TEXT("create_source"), BadFormatParams);
	TestFalse(TEXT("an unknown format is refused"), BadFormat.bSuccess);
	TestEqual(TEXT("unknown format reports INVALID_VALUE"), BadFormat.ErrorCode, TEXT("INVALID_VALUE"));

	TSharedPtr<FJsonObject> BadPathParams = CortexMetaSoundTest::ParamsWithPath(TEXT("/Game/"));
	const FCortexCommandResult BadPath = CortexMetaSoundTest::Run(Handler, TEXT("create_patch"), BadPathParams);
	TestFalse(TEXT("an invalid path is refused"), BadPath.bSuccess);
	TestEqual(TEXT("invalid path reports INVALID_VALUE"), BadPath.ErrorCode, TEXT("INVALID_VALUE"));

	CortexMetaSoundTest::DeleteAsset(AssetPath);
	return true;
}
