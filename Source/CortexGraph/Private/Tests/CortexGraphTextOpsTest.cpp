#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexAssetMutationGuard.h"
#include "Operations/CortexGraphTextOps.h"
#include "Operations/CortexGraphTextFormat.h"
#include "Operations/CortexGraphPatchOps.h"
#include "Operations/CortexGraphPatchState.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "K2Node_CallFunction.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectGlobals.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphTextOpsTest
{
static void ResetTransaction()
{
	if (GEditor && GEditor->Trans)
	{
		GEditor->Trans->Reset(FText::FromString(TEXT("CortexGraphTextOpsTestCleanup")));
	}
}

struct FFixture
{
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = nullptr;
	UEdGraph* Graph = nullptr;
	UK2Node_CallFunction* PrintNode = nullptr;
	FString Filename;

	bool Create(const TCHAR* Name, const bool bCompile = true)
	{
		Package = CreatePackage(*FString::Printf(TEXT("/Game/Temp/%s"), Name));
		Blueprint = FKismetEditorUtilities::CreateBlueprint(
			AActor::StaticClass(), Package, FName(Name), BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		if (!Blueprint || Blueprint->UbergraphPages.Num() == 0)
		{
			return false;
		}
		Graph = Blueprint->UbergraphPages[0];
		PrintNode = AddCall(TEXT("PrintString"), UKismetSystemLibrary::StaticClass(), TEXT("Hello"));
		if (!PrintNode)
		{
			return false;
		}
		Filename = FPackageName::LongPackageNameToFilename(
			Package->GetName(), FPackageName::GetAssetPackageExtension());
		IFileManager::Get().Delete(*Filename, false, true, true);
		if (bCompile)
		{
			FKismetEditorUtilities::CompileBlueprint(Blueprint);
		}
		return Blueprint->Status == BS_UpToDate || !bCompile;
	}

	UK2Node_CallFunction* AddCall(const TCHAR* FunctionName, UClass* OwnerClass, const TCHAR* InStringDefault)
	{
		if (!Graph) return nullptr;
		UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph);
		Node->FunctionReference.SetExternalMember(FName(FunctionName), OwnerClass);
		Node->AllocateDefaultPins();
		if (InStringDefault)
		{
			if (UEdGraphPin* Pin = Node->FindPin(TEXT("InString")))
			{
				Pin->DefaultValue = InStringDefault;
			}
		}
		Node->NodeGuid = FGuid::NewGuid();
		Graph->AddNode(Node, false, false);
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
		return Node;
	}

	bool SaveToDisk()
	{
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		return UPackage::SavePackage(Package, Blueprint, *Filename, SaveArgs);
	}

	void Cleanup()
	{
		ResetTransaction();
		if (Blueprint)
		{
			Blueprint->ClearFlags(RF_Standalone);
			Blueprint->MarkAsGarbage();
			Blueprint = nullptr;
		}
		if (Package)
		{
			Package->ClearFlags(RF_Standalone);
			Package->MarkAsGarbage();
			Package = nullptr;
		}
		if (!Filename.IsEmpty())
		{
			IFileManager::Get().Delete(*Filename, false, true, true);
		}
	}
};

static TSharedPtr<FJsonObject> ExportParams(UBlueprint* Blueprint, UEdGraph* Graph)
{
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Params->SetStringField(TEXT("graph_guid"), Graph->GraphGuid.ToString());
	return Params;
}

static TSharedPtr<FJsonObject> Export(FAutomationTestBase& Test, UBlueprint* Blueprint, UEdGraph* Graph, FString* OutRevision = nullptr)
{
	const FCortexCommandResult Result = FCortexGraphTextOps::ExportText(ExportParams(Blueprint, Graph));
	Test.TestTrue(FString::Printf(TEXT("export succeeds: %s"), *Result.ErrorMessage), Result.bSuccess && Result.Data.IsValid());
	if (!Result.bSuccess || !Result.Data.IsValid())
	{
		return nullptr;
	}
	if (OutRevision)
	{
		*OutRevision = Result.Data->GetStringField(TEXT("revision"));
	}
	return Result.Data;
}

static TSharedPtr<FJsonObject> AddNodeTextParams(
	UBlueprint* Blueprint,
	const FString& Text,
	const FString& Revision,
	const bool bDryRun,
	const bool bCompile)
{
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Params->SetStringField(TEXT("text"), Text);
	Params->SetStringField(TEXT("expected_revision"), Revision);
	Params->SetBoolField(TEXT("dry_run"), bDryRun);
	Params->SetBoolField(TEXT("compile"), bCompile);
	Params->SetBoolField(TEXT("save"), false);
	return Params;
}

static FString EditedTextWithNewPrint(
	const FString& ExportedText,
	const FString& ExistingNodeGuid,
	const FGuid& NewGuid)
{
	FString Text = ExportedText;
	Text += FString::Printf(TEXT("node %s CallFunction {\"function_name\":\"PrintString\",\"owner_class\":\"/Script/Engine.KismetSystemLibrary\"}\n"),
		*NewGuid.ToString());
	Text += FString::Printf(TEXT("default %s \"InString\" {\"kind\":\"string\",\"value\":\"edited\"}\n"), *NewGuid.ToString());
	Text += FString::Printf(TEXT("edge %s \"then\" %s \"execute\"\n"), *ExistingNodeGuid, *NewGuid.ToString());
	return Text;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextExportRoundTripTest,
	"Cortex.Graph.Text.Ops.ExportRoundTrip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextExportRoundTripTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextOpsTest;
	FFixture Fixture;
	TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsExport_T1")));
	if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }

	const FString HashBefore = FCortexGraphPatchState::ComputeFingerprint(Fixture.Blueprint)->GetStringField(TEXT("graph_authoring_hash"));
	const bool bDirtyBefore = Fixture.Package->IsDirty();
	FString Revision;
	const TSharedPtr<FJsonObject> Data = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
	if (!Data.IsValid()) { Fixture.Cleanup(); return false; }
	const FString Text = Data->GetStringField(TEXT("text"));
	TestTrue(TEXT("text starts with header"), Text.StartsWith(TEXT("cortex-graph-text 1\n")));
	TestTrue(TEXT("text names the loaded asset"), Text.Contains(FString::Printf(TEXT("asset \"%s\""), *Fixture.Blueprint->GetPathName())));
	TestTrue(TEXT("PrintString node exports as an authorable node"),
		Text.Contains(FString::Printf(TEXT("node %s CallFunction"), *Fixture.PrintNode->NodeGuid.ToString())));
	TestTrue(TEXT("revision has cgt1 prefix"), Revision.StartsWith(TEXT("cgt1-")));
	TestTrue(TEXT("fingerprint is present"), Data->GetObjectField(TEXT("fingerprint")).IsValid());
	const TSharedPtr<FJsonObject> Counts = Data->GetObjectField(TEXT("counts"));
	TestTrue(TEXT("at least one authorable node"), static_cast<int32>(Counts->GetNumberField(TEXT("nodes"))) >= 1);
	TestEqual(TEXT("export leaves the authoring hash unchanged"),
		FCortexGraphPatchState::ComputeFingerprint(Fixture.Blueprint)->GetStringField(TEXT("graph_authoring_hash")), HashBefore);
	TestEqual(TEXT("export leaves the dirty flag unchanged"), Fixture.Package->IsDirty(), bDirtyBefore);

	// Diff against the unchanged export reports no changes and no refusals.
	TSharedPtr<FJsonObject> DiffParams = MakeShared<FJsonObject>();
	DiffParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	DiffParams->SetStringField(TEXT("text"), Text);
	DiffParams->SetStringField(TEXT("expected_revision"), Revision);
	const FCortexCommandResult DiffResult = FCortexGraphTextOps::DiffText(DiffParams);
	TestTrue(FString::Printf(TEXT("diff succeeds: %s"), *DiffResult.ErrorMessage), DiffResult.bSuccess);
	if (DiffResult.bSuccess)
	{
		TestTrue(TEXT("diff is applicable"), DiffResult.Data->GetBoolField(TEXT("applicable")));
		TestTrue(TEXT("diff is canonical"), DiffResult.Data->GetBoolField(TEXT("canonical")));
		TestTrue(TEXT("diff base matches"), DiffResult.Data->GetBoolField(TEXT("base_matches")));
		TestEqual(TEXT("diff has no refusals"), DiffResult.Data->GetArrayField(TEXT("refusals")).Num(), 0);
		TestEqual(TEXT("diff has no node changes"), static_cast<int32>(DiffResult.Data->GetObjectField(TEXT("counts"))->GetNumberField(TEXT("nodes_added"))), 0);
	}

	// Apply of the unchanged export is a verifiable no-op.
	const FCortexCommandResult NoOp = FCortexGraphTextOps::ApplyText(
		AddNodeTextParams(Fixture.Blueprint, Text, Revision, /*bDryRun=*/false, /*bCompile=*/false));
	TestTrue(FString::Printf(TEXT("no-op apply succeeds: %s"), *NoOp.ErrorMessage), NoOp.bSuccess);
	if (NoOp.bSuccess)
	{
		TestEqual(TEXT("no-op stays unchanged"), NoOp.Data->GetStringField(TEXT("apply_status")), FString(TEXT("unchanged")));
		TestFalse(TEXT("no-op is not changed"), NoOp.Data->GetBoolField(TEXT("changed")));
		TestTrue(TEXT("no-op verification passes"), NoOp.Data->GetObjectField(TEXT("verification"))->GetBoolField(TEXT("verified")));
	}

	Fixture.Cleanup();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextApplyRoundTripTest,
	"Cortex.Graph.Text.Ops.ApplyAddAndNoOp",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextApplyRoundTripTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextOpsTest;
	FFixture Fixture;
	TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsApply_T2")));
	if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }
	FString Revision;
	const TSharedPtr<FJsonObject> Exported = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
	if (!Exported.IsValid()) { Fixture.Cleanup(); return false; }
	const FString Text = Exported->GetStringField(TEXT("text"));
	const FGuid NewGuid(0x12345678, 0x9ABCDEF0, 0x11112222, 0x33334444);
	const FString Edited = EditedTextWithNewPrint(Text, Fixture.PrintNode->NodeGuid.ToString(), NewGuid);

	// Stale revision is refused before mutation.
	TSharedPtr<FJsonObject> StaleParams = AddNodeTextParams(Fixture.Blueprint, Edited, TEXT("cgt1-stale"), false, false);
	const FCortexCommandResult Stale = FCortexGraphTextOps::ApplyText(StaleParams);
	TestFalse(TEXT("stale revision fails"), Stale.bSuccess);
	TestEqual(TEXT("stale error code"), Stale.ErrorCode, FString(CortexErrorCodes::StalePrecondition));
	TestTrue(TEXT("stale error carries current revision"),
		Stale.ErrorDetails.IsValid() && Stale.ErrorDetails->GetStringField(TEXT("current_revision")) == Revision);

	const int32 NodesBefore = Fixture.Graph->Nodes.Num();
	const FCortexCommandResult Applied = FCortexGraphTextOps::ApplyText(
		AddNodeTextParams(Fixture.Blueprint, Edited, Revision, /*bDryRun=*/false, /*bCompile=*/false));
	TestTrue(FString::Printf(TEXT("apply succeeds: %s"), *Applied.ErrorMessage), Applied.bSuccess);
	if (!Applied.bSuccess || !Applied.Data.IsValid())
	{
		if (Applied.ErrorDetails.IsValid())
		{
			AddInfo(FString::Printf(TEXT("apply error details: %s"), *FCortexGraphPatchOps::CanonicalJson(Applied.ErrorDetails)));
		}
		Fixture.Cleanup();
		return false;
	}
	TestEqual(TEXT("apply changed"), Applied.Data->GetStringField(TEXT("apply_status")), FString(TEXT("applied")));
	TestTrue(TEXT("apply verification passes"), Applied.Data->GetObjectField(TEXT("verification"))->GetBoolField(TEXT("verified")));
	TestEqual(TEXT("one node added"), Fixture.Graph->Nodes.Num(), NodesBefore + 1);
	TestTrue(TEXT("new node exists"), Fixture.Graph->Nodes.ContainsByPredicate([&](UEdGraphNode* Node) { return Node && Node->NodeGuid == NewGuid; }));

	FString FreshRevision;
	const TSharedPtr<FJsonObject> Fresh = Export(*this, Fixture.Blueprint, Fixture.Graph, &FreshRevision);
	if (!Fresh.IsValid()) { Fixture.Cleanup(); return false; }
	const FString FreshText = Fresh->GetStringField(TEXT("text"));
	TestTrue(TEXT("fresh export contains new node"), FreshText.Contains(NewGuid.ToString()));
	TestTrue(TEXT("fresh export contains new default"), FreshText.Contains(TEXT("\"edited\"")));
	const FCortexCommandResult Reapply = FCortexGraphTextOps::ApplyText(
		AddNodeTextParams(Fixture.Blueprint, FreshText, FreshRevision, /*bDryRun=*/false, /*bCompile=*/false));
	TestTrue(FString::Printf(TEXT("fresh export reapply succeeds: %s"), *Reapply.ErrorMessage), Reapply.bSuccess);
	if (Reapply.bSuccess)
	{
		TestEqual(TEXT("fresh export re-applies unchanged"), Reapply.Data->GetStringField(TEXT("apply_status")), FString(TEXT("unchanged")));
	}

	Fixture.Cleanup();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextDiffRefusalsTest,
	"Cortex.Graph.Text.Ops.DiffRefusalsAndHeader",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextDiffRefusalsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextOpsTest;
	FFixture Fixture;
	TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsDiff_T3")));
	if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }
	FString Revision;
	const TSharedPtr<FJsonObject> Exported = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
	if (!Exported.IsValid()) { Fixture.Cleanup(); return false; }
	const FString Text = Exported->GetStringField(TEXT("text"));

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	Params->SetStringField(TEXT("text"), Text.Replace(TEXT("CallFunction"), TEXT("IfThenElse")));
	const FCortexCommandResult Retyped = FCortexGraphTextOps::DiffText(Params);
	TestTrue(FString::Printf(TEXT("diff retype succeeds: %s"), *Retyped.ErrorMessage), Retyped.bSuccess);
	if (Retyped.bSuccess)
	{
		TestFalse(TEXT("retype is not applicable"), Retyped.Data->GetBoolField(TEXT("applicable")));
		const TArray<TSharedPtr<FJsonValue>>& Refusals = Retyped.Data->GetArrayField(TEXT("refusals"));
		TestTrue(TEXT("retype refusal reported"), Refusals.Num() > 0 && Refusals[0]->AsObject()->GetStringField(TEXT("reason")) == TEXT("node_retyped"));
	}

	Params->SetStringField(TEXT("text"), Text.Replace(*Fixture.Blueprint->GetPathName(), TEXT("/Game/Temp/Other.Other")));
	const FCortexCommandResult Header = FCortexGraphTextOps::DiffText(Params);
	TestFalse(TEXT("header mismatch fails"), Header.bSuccess);
	TestTrue(TEXT("header mismatch carries reason"),
		Header.ErrorDetails.IsValid() && Header.ErrorDetails->GetStringField(TEXT("reason")) == TEXT("header_mismatch"));
	Fixture.Cleanup();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextPreviewCompileTest,
	"Cortex.Graph.Text.Ops.PreviewCompile",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextPreviewCompileTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextOpsTest;
	FFixture Fixture;
	TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsPreview_T4")));
	if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }
	FString Revision;
	const TSharedPtr<FJsonObject> Exported = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
	if (!Exported.IsValid()) { Fixture.Cleanup(); return false; }
	const FGuid NewGuid(0x22223333, 0x44445555, 0x66667777, 0x88889999);
	const FString Edited = EditedTextWithNewPrint(Exported->GetStringField(TEXT("text")), Fixture.PrintNode->NodeGuid.ToString(), NewGuid);
	const int32 NodesBefore = Fixture.Graph->Nodes.Num();
	const FString HashBefore = FCortexGraphPatchState::ComputeFingerprint(Fixture.Blueprint)->GetStringField(TEXT("graph_authoring_hash"));
	const EBlueprintStatus StatusBefore = Fixture.Blueprint->Status;
	const bool bDirtyBefore = Fixture.Package->IsDirty();

	const FCortexCommandResult Result = FCortexGraphTextOps::ApplyText(
		AddNodeTextParams(Fixture.Blueprint, Edited, Revision, /*bDryRun=*/true, /*bCompile=*/true));
	TestTrue(FString::Printf(TEXT("preview compile succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
	if (!Result.bSuccess || !Result.Data.IsValid())
	{
		if (Result.ErrorDetails.IsValid())
		{
			AddInfo(FString::Printf(TEXT("preview error details: %s"), *FCortexGraphPatchOps::CanonicalJson(Result.ErrorDetails)));
		}
		Fixture.Cleanup();
		return false;
	}
	TestTrue(TEXT("preview compile reports preview_compile"), Result.Data->GetBoolField(TEXT("preview_compile")));
	TestEqual(TEXT("preview compile applied"), Result.Data->GetStringField(TEXT("apply_status")), FString(TEXT("applied")));
	TestEqual(TEXT("preview compile compiled"), Result.Data->GetStringField(TEXT("compile_status")), FString(TEXT("compiled")));
	TestEqual(TEXT("preview compile restored"), Result.Data->GetStringField(TEXT("rollback_status")), FString(TEXT("restored")));
	TestEqual(TEXT("preview compile revision restored"), Result.Data->GetStringField(TEXT("revision_after")), Revision);
	TestTrue(TEXT("preview compile verification passes"), Result.Data->GetObjectField(TEXT("verification"))->GetBoolField(TEXT("verified")));
	TestEqual(TEXT("preview compile leaves node count unchanged"), Fixture.Graph->Nodes.Num(), NodesBefore);
	TestEqual(TEXT("preview compile leaves authoring hash unchanged"),
		FCortexGraphPatchState::ComputeFingerprint(Fixture.Blueprint)->GetStringField(TEXT("graph_authoring_hash")), HashBefore);
	TestEqual(TEXT("preview compile leaves status unchanged"), Fixture.Blueprint->Status, StatusBefore);
	TestEqual(TEXT("preview compile leaves dirty flag unchanged"), Fixture.Package->IsDirty(), bDirtyBefore);
	TestFalse(TEXT("preview compile does not save"), Result.Data->GetBoolField(TEXT("saved")));

	Fixture.Cleanup();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextLenientAndUnavailableTest,
	"Cortex.Graph.Text.Ops.LenientAndUnavailable",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextLenientAndUnavailableTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextOpsTest;
	{
		FFixture Fixture;
		TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsLenient_T5")));
		if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }
		FString Revision;
		const TSharedPtr<FJsonObject> Exported = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
		if (!Exported.IsValid()) { Fixture.Cleanup(); return false; }
		FString Lenient = Exported->GetStringField(TEXT("text"));
		const FString PrintGuid = Fixture.PrintNode->NodeGuid.ToString();
		Lenient = Lenient.Replace(*FString::Printf(TEXT("node %s CallFunction"), *PrintGuid),
			*FString::Printf(TEXT("node %s K2Node_CallFunction"), *PrintGuid.ToLower()));
		Lenient = Lenient.Replace(*PrintGuid, *PrintGuid.ToLower());
		Lenient = TEXT("# lenient input\r\n\r\n") + Lenient.Replace(TEXT("\n"), TEXT("\r\n"));

		TSharedPtr<FJsonObject> DiffParams = MakeShared<FJsonObject>();
		DiffParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
		DiffParams->SetStringField(TEXT("text"), Lenient);
		const FCortexCommandResult Diff = FCortexGraphTextOps::DiffText(DiffParams);
		TestTrue(FString::Printf(TEXT("lenient diff succeeds: %s"), *Diff.ErrorMessage), Diff.bSuccess);
		if (Diff.bSuccess)
		{
			TestFalse(TEXT("lenient input is not canonical"), Diff.Data->GetBoolField(TEXT("canonical")));
			TestTrue(TEXT("lenient input is applicable"), Diff.Data->GetBoolField(TEXT("applicable")));
			TestEqual(TEXT("lenient input has no refusals"), Diff.Data->GetArrayField(TEXT("refusals")).Num(), 0);
			TestEqual(TEXT("lenient input has no added nodes"), static_cast<int32>(Diff.Data->GetObjectField(TEXT("counts"))->GetNumberField(TEXT("nodes_added"))), 0);
		}
		const FCortexCommandResult Applied = FCortexGraphTextOps::ApplyText(
			AddNodeTextParams(Fixture.Blueprint, Lenient, Revision, false, false));
		TestTrue(FString::Printf(TEXT("lenient apply succeeds: %s"), *Applied.ErrorMessage), Applied.bSuccess);
		if (Applied.bSuccess)
		{
			TestEqual(TEXT("lenient input applies as unchanged"), Applied.Data->GetStringField(TEXT("apply_status")), FString(TEXT("unchanged")));
		}
		Fixture.Cleanup();
	}

	{
		FFixture Fixture;
		TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsUnavailable_T6")));
		if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }
		FString Revision;
		const TSharedPtr<FJsonObject> Exported = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
		if (!Exported.IsValid()) { Fixture.Cleanup(); return false; }
		const FGuid NewGuid(0x33334444, 0x55556666, 0x77778888, 0x9999AAAA);
		const FString Edited = EditedTextWithNewPrint(Exported->GetStringField(TEXT("text")), Fixture.PrintNode->NodeGuid.ToString(), NewGuid);
		Fixture.Blueprint->Status = BS_Dirty;
		const int32 NodesBefore = Fixture.Graph->Nodes.Num();
		const bool bDirtyBefore = Fixture.Package->IsDirty();
		const FCortexCommandResult Result = FCortexGraphTextOps::ApplyText(
			AddNodeTextParams(Fixture.Blueprint, Edited, Revision, true, true));
		TestTrue(FString::Printf(TEXT("unavailable preview succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
		if (Result.bSuccess)
		{
			TestEqual(TEXT("compile status unavailable"), Result.Data->GetStringField(TEXT("compile_status")), FString(TEXT("unavailable")));
			const TSharedPtr<FJsonObject> Verification = Result.Data->GetObjectField(TEXT("verification"));
			const TSharedPtr<FJsonValue> VerifiedValue = Verification.IsValid() ? Verification->TryGetField(TEXT("verified")) : nullptr;
			TestTrue(TEXT("verified is JSON null"), VerifiedValue.IsValid() && VerifiedValue->Type == EJson::Null);
			TestEqual(TEXT("unavailable preview leaves nodes unchanged"), Fixture.Graph->Nodes.Num(), NodesBefore);
			TestEqual(TEXT("unavailable preview leaves dirty unchanged"), Fixture.Package->IsDirty(), bDirtyBefore);
			TestEqual(TEXT("unavailable preview leaves revision unchanged"), Result.Data->GetStringField(TEXT("revision_after")), Revision);
		}
		Fixture.Cleanup();
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextSaveAndFileTest,
	"Cortex.Graph.Text.Ops.SaveAndFileIO",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextSaveAndFileTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextOpsTest;
	FFixture Fixture;
	TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsSave_T7")));
	if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }
	TestTrue(TEXT("fixture saved"), Fixture.SaveToDisk());
	Fixture.Package->ClearDirtyFlag();
	FString Revision;
	const TSharedPtr<FJsonObject> Exported = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
	if (!Exported.IsValid()) { Fixture.Cleanup(); return false; }
	const FGuid NewGuid(0x44445555, 0x66667777, 0x88889999, 0xAAAABBBB);
	const FString Edited = EditedTextWithNewPrint(Exported->GetStringField(TEXT("text")), Fixture.PrintNode->NodeGuid.ToString(), NewGuid);

	TSharedPtr<FJsonObject> Params = AddNodeTextParams(Fixture.Blueprint, Edited, Revision, /*bDryRun=*/false, /*bCompile=*/true);
	Params->SetBoolField(TEXT("save"), true);
	const FCortexCommandResult Saved = FCortexGraphTextOps::ApplyText(Params);
	TestTrue(FString::Printf(TEXT("saved apply succeeds: %s"), *Saved.ErrorMessage), Saved.bSuccess);
	if (Saved.bSuccess)
	{
		TestTrue(TEXT("saved flag"), Saved.Data->GetBoolField(TEXT("saved")));
		TestEqual(TEXT("save status saved"), Saved.Data->GetStringField(TEXT("save_status")), FString(TEXT("saved")));
		TestEqual(TEXT("post-save status verified"), Saved.Data->GetStringField(TEXT("post_save_status")), FString(TEXT("verified")));
		TestTrue(TEXT("verification passes"), Saved.Data->GetObjectField(TEXT("verification"))->GetBoolField(TEXT("verified")));
		TestFalse(TEXT("saved package is clean"), Fixture.Package->IsDirty());
	}
	else if (Saved.ErrorDetails.IsValid())
	{
		AddInfo(FString::Printf(TEXT("save apply error details: %s"), *FCortexGraphPatchOps::CanonicalJson(Saved.ErrorDetails)));
	}

	const FString RelativeDirectory = FString::Printf(TEXT("Saved/CortexGraphTextTest_%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits));
	const FString TextFile = FPaths::Combine(RelativeDirectory, TEXT("graph.txt"));
	const FString JsonFile = FPaths::Combine(RelativeDirectory, TEXT("diff.json"));
	const FString AbsTextFile = FPaths::ConvertRelativePathToFull(TextFile);
	const FString AbsJsonFile = FPaths::ConvertRelativePathToFull(JsonFile);
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(AbsTextFile), true);

	// Export to out_path writes raw UTF-8 without BOM and omits inline text.
	TSharedPtr<FJsonObject> OutParams = ExportParams(Fixture.Blueprint, Fixture.Graph);
	OutParams->SetStringField(TEXT("out_path"), TextFile);
	const FCortexCommandResult OutResult = FCortexGraphTextOps::ExportText(OutParams);
	FString WrittenTextPath;
	FString WrittenReportPath;
	TestTrue(FString::Printf(TEXT("export out_path succeeds: %s"), *OutResult.ErrorMessage), OutResult.bSuccess);
	if (OutResult.bSuccess)
	{
		TestFalse(TEXT("out_path export omits inline text"), OutResult.Data->HasField(TEXT("text")));
		const FString WrittenPath = OutResult.Data->GetStringField(TEXT("out_path"));
		WrittenTextPath = WrittenPath;
		TArray<uint8> Bytes;
		TestTrue(TEXT("written text reads"), FFileHelper::LoadFileToArray(Bytes, *WrittenPath));
		TestTrue(TEXT("written text is non-trivial"), Bytes.Num() > 0);
		if (Bytes.Num() > 0)
		{
			TestTrue(TEXT("written text starts with header"), Bytes[0] == 'c');
			TestFalse(TEXT("written text has no UTF-8 BOM"), Bytes.Num() >= 3 && Bytes[0] == 0xEF && Bytes[1] == 0xBB && Bytes[2] == 0xBF);
		}
	}

	// Diff from text_path and write the JSON report to out_path.
	FString RevisionNow;
	const TSharedPtr<FJsonObject> AfterOut = Export(*this, Fixture.Blueprint, Fixture.Graph, &RevisionNow);
	if (!AfterOut.IsValid())
	{
		Fixture.Cleanup();
		return false;
	}
	TSharedPtr<FJsonObject> DiffParams = MakeShared<FJsonObject>();
	DiffParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	DiffParams->SetStringField(TEXT("text_path"), TextFile);
	DiffParams->SetStringField(TEXT("out_path"), JsonFile);
	if (!RevisionNow.IsEmpty())
	{
		DiffParams->SetStringField(TEXT("expected_revision"), RevisionNow);
	}
	const FCortexCommandResult Diff = FCortexGraphTextOps::DiffText(DiffParams);
	TestTrue(FString::Printf(TEXT("diff text_path/out_path succeeds: %s"), *Diff.ErrorMessage), Diff.bSuccess);
	if (Diff.bSuccess)
	{
		TestTrue(TEXT("diff base_matches"), Diff.Data->GetBoolField(TEXT("base_matches")));
		const FString WrittenReport = Diff.Data->GetStringField(TEXT("out_path"));
		WrittenReportPath = WrittenReport;
		TestTrue(TEXT("diff report file exists"), !WrittenReport.IsEmpty() && IFileManager::Get().FileExists(*WrittenReport));
	}

	if (!WrittenTextPath.IsEmpty())
	{
		IFileManager::Get().Delete(*FPaths::GetPath(WrittenTextPath), false, true, true);
		IFileManager::Get().Delete(*WrittenTextPath, false, true, true);
	}
	if (!WrittenReportPath.IsEmpty())
	{
		IFileManager::Get().Delete(*WrittenReportPath, false, true, true);
		IFileManager::Get().DeleteDirectory(*FPaths::GetPath(WrittenReportPath), false, true);
	}
	Fixture.Cleanup();
	return true;
}

#endif
