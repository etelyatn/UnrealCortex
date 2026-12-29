#include "Misc/AutomationTest.h"
#include "CortexEditorUtils.h"
#include "CortexSTCompat.h"
#include "CortexSTTypes.h"
#include "CortexStateTreeCommandHandler.h"
#include "CortexStateTreeTestUtils.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "StateTree.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeEditWritableRootTest,
	"Cortex.StateTree.Asset.EditWritableRoot",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeEditWritableRootTest::RunTest(const FString& Parameters)
{
	FCortexStateTreeCommandHandler Handler;

	// A mounted root that is writable while the fixture is made, then not: the asset is real and loadable.
	const FString Root = FString::Printf(TEXT("/CortexSTReadOnly%s"), *CortexStateTreeTest::MakeSuffix());
	const FString Directory = FPaths::ProjectSavedDir() / TEXT("CortexStateTreeMountedPathTests") / Root.RightChop(1);
	IFileManager::Get().MakeDirectory(*Directory, true);
	FPackageName::RegisterMountPoint(Root + TEXT("/"), Directory / TEXT(""));
	FCortexEditorUtils::AddTestWritableContentRoot(Root);

	const FString AssetPath = Root / TEXT("ST_ReadOnly");
	TSharedPtr<FJsonObject> CreateParams = CortexStateTreeTest::Params();
	CreateParams->SetStringField(TEXT("asset_path"), AssetPath);
	CreateParams->SetStringField(TEXT("schema_class"), CortexStateTreeTest::GetTestSchemaClassPath());
	CreateParams->SetBoolField(TEXT("save"), true);
	TestTrue(TEXT("fixture created"), Handler.Execute(TEXT("create_asset"), CreateParams).bSuccess);
	FCortexEditorUtils::RemoveTestWritableContentRoot(Root);

	const FString StubPath = CortexStateTreeTest::MakeAssetPath(TEXT("ST_EditRedirectStub"));
	const FString StubPackageName = FPackageName::ObjectPathToPackageName(StubPath);
	UPackage* StubPackage = CreatePackage(*StubPackageName);
	UObjectRedirector* Stub = NewObject<UObjectRedirector>(
		StubPackage, FName(*FPackageName::GetShortName(StubPackageName)), RF_Public | RF_Standalone);

	FCortexSTAssetContext Context;
	FCortexCommandResult LoadError;
	if (TestTrue(TEXT("fixture loads"), CortexST::LoadAssetContext(AssetPath, Context, LoadError)))
	{
		Stub->DestinationObject = Context.StateTree;
		const TSharedPtr<FJsonObject> Fingerprint = CortexST::MakeFingerprint(Context.StateTree);

		const TCHAR* Writes[] = {
			TEXT("validate_asset"), TEXT("compile"),
			TEXT("add_state"), TEXT("remove_state"), TEXT("rename_state"), TEXT("move_state"), TEXT("set_state_properties"),
			TEXT("add_transition"), TEXT("remove_transition"), TEXT("set_transition_properties"),
			TEXT("set_node_properties"),
#if CORTEXST_HAS_NODE_BINDINGS
			// Older engines answer these with NOT_AVAILABLE before they look at the path.
			TEXT("add_binding"), TEXT("remove_binding"),
			TEXT("add_node"), TEXT("move_node"), TEXT("remove_node"), TEXT("replace_node")
#endif
		};
		// Direct path, then a redirector in a writable root that resolves outside it.
		for (const FString& Path : {AssetPath, StubPath})
		{
			for (const TCHAR* Command : Writes)
			{
				TSharedPtr<FJsonObject> Params = CortexStateTreeTest::Params();
				Params->SetStringField(TEXT("asset_path"), Path);
				Params->SetStringField(TEXT("name"), TEXT("Other"));
				Params->SetStringField(TEXT("node_id"), FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphens));
				Params->SetStringField(TEXT("new_node_struct"), TEXT("/Script/StateTreeModule.StateTreeDelayTask"));
				const TSharedPtr<FJsonObject> Properties = CortexStateTreeTest::Params();
				Properties->SetBoolField(TEXT("enabled"), true);
				Params->SetObjectField(TEXT("properties"), Properties);
				Params->SetObjectField(TEXT("expected_fingerprint"), Fingerprint);
				Params->SetBoolField(TEXT("save"), true);
				const FCortexCommandResult Result = Handler.Execute(Command, Params);
				const FString Label = FString::Printf(TEXT("%s on %s"), Command, *Path);
				TestFalse(Label + TEXT(" is refused"), Result.bSuccess);
				TestEqual(Label + TEXT(" is an invalid field"), Result.ErrorCode, CortexErrorCodes::InvalidField);
				TestTrue(Label + TEXT(" names the root"), Result.ErrorMessage.Contains(Root));
			}
		}
		TestFalse(TEXT("refused writes leave the package clean"), Context.StateTree->GetOutermost()->IsDirty());

		for (const TCHAR* Command : {TEXT("dump_tree"), TEXT("check_structure")})
		{
			TSharedPtr<FJsonObject> Params = CortexStateTreeTest::Params();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			TestTrue(FString(Command) + TEXT(" still reads"), Handler.Execute(Command, Params).bSuccess);
		}
	}

	Stub->DestinationObject = nullptr;
	Stub->ClearFlags(RF_Public | RF_Standalone);
	Stub->MarkAsGarbage();
	StubPackage->SetDirtyFlag(false);
	FCortexEditorUtils::AddTestWritableContentRoot(Root);
	CortexStateTreeTest::DeleteIfLoaded(AssetPath);
	FCortexEditorUtils::RemoveTestWritableContentRoot(Root);
	FPackageName::UnRegisterMountPoint(Root + TEXT("/"), Directory / TEXT(""));
	IFileManager::Get().DeleteDirectory(*Directory, false, true);
	return true;
}
