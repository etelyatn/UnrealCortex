#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"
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
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/DataTable.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_Event.h"
#include "K2Node_GenericCreateObject.h"
#include "K2Node_Knot.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_MakeArray.h"
#include "K2Node_Self.h"
#include "K2Node_SwitchEnum.h"
#include "K2Node_SwitchInteger.h"
#include "K2Node_SwitchString.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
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
		FCortexGraphPatchOps::SetApplyFaultPointForTesting(NAME_None);
		if (Blueprint)
		{
			FCortexAssetMutationGuard::Unblock(Blueprint);
			Blueprint->ClearFlags(RF_Standalone);
			CortexTest::Retire(Blueprint);
			Blueprint = nullptr;
		}
		if (Package)
		{
			Package->ClearFlags(RF_Standalone);
			CortexTest::Retire(Package);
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

static FString RemoveLineContaining(const FString& Text, const FString& Needle)
{
	TArray<FString> Lines;
	Text.ParseIntoArrayLines(Lines, false);
	FString Out;
	for (const FString& Line : Lines)
	{
		if (Line.Contains(Needle))
		{
			continue;
		}
		Out += Line;
		Out += TEXT("\n");
	}
	return Out;
}

static bool HasRefusalReason(const TSharedPtr<FJsonObject>& Data, const FString& Reason)
{
	if (!Data.IsValid())
	{
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* Refusals = nullptr;
	if (!Data->TryGetArrayField(TEXT("refusals"), Refusals) || !Refusals)
	{
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Refusals)
	{
		const TSharedPtr<FJsonObject> Object = Value.IsValid() ? Value->AsObject() : nullptr;
		if (Object.IsValid() && Object->GetStringField(TEXT("reason")) == Reason)
		{
			return true;
		}
	}
	return false;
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
	const int32 TransactionsBefore = (GEditor && GEditor->Trans) ? GEditor->Trans->GetQueueLength() : 0;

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
	TestEqual(TEXT("preview compile leaves undo queue unchanged"),
		(GEditor && GEditor->Trans) ? GEditor->Trans->GetQueueLength() : 0, TransactionsBefore);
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
		TestFalse(TEXT("out_path diff omits inline diff"), Diff.Data->HasField(TEXT("diff")));
		TestFalse(TEXT("out_path diff omits inline refusals"), Diff.Data->HasField(TEXT("refusals")));
		TestTrue(TEXT("out_path diff keeps counts"), Diff.Data->HasField(TEXT("counts")));
		TestTrue(TEXT("out_path diff reports refusal_count"), Diff.Data->HasField(TEXT("refusal_count")));
		const FString WrittenReport = Diff.Data->GetStringField(TEXT("out_path"));
		WrittenReportPath = WrittenReport;
		TestTrue(TEXT("diff report file exists"), !WrittenReport.IsEmpty() && IFileManager::Get().FileExists(*WrittenReport));
		FString ReportText;
		TestTrue(TEXT("diff report file reads"), FFileHelper::LoadFileToString(ReportText, *WrittenReport));
		TestTrue(TEXT("diff report file keeps the full diff"), ReportText.Contains(TEXT("\"diff\"")));
		TestTrue(TEXT("diff report file keeps refusals"), ReportText.Contains(TEXT("\"refusals\"")));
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextEmptyDefaultAndLimitsTest,
	"Cortex.Graph.Text.Ops.EmptyDefaultAndLimits",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextEmptyDefaultAndLimitsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextOpsTest;
	FFixture Fixture;
	TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsBounds_T8")));
	if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }
	FString Revision;
	const TSharedPtr<FJsonObject> Exported = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
	if (!Exported.IsValid()) { Fixture.Cleanup(); return false; }
	const FString Text = Exported->GetStringField(TEXT("text"));
	const int32 QueueBefore = (GEditor && GEditor->Trans) ? GEditor->Trans->GetQueueLength() : 0;
	const int32 NodesBefore = Fixture.Graph->Nodes.Num();
	const FString HashBefore = FCortexGraphPatchState::ComputeFingerprint(Fixture.Blueprint)->GetStringField(TEXT("graph_authoring_hash"));
	const bool bDirtyBefore = Fixture.Package->IsDirty();

	// An explicit default that clears a stored string is refused at diff/apply time, not after
	// mutating and failing round-trip verification.
	const FString EmptyDefaultText = Text.Replace(TEXT("\"value\":\"Hello\""), TEXT("\"value\":\"\""));
	TestNotEqual(TEXT("empty default edit changes text"), EmptyDefaultText, Text);
	TSharedPtr<FJsonObject> EmptyDiffParams = MakeShared<FJsonObject>();
	EmptyDiffParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	EmptyDiffParams->SetStringField(TEXT("text"), EmptyDefaultText);
	const FCortexCommandResult EmptyDiff = FCortexGraphTextOps::DiffText(EmptyDiffParams);
	TestTrue(FString::Printf(TEXT("empty default diff succeeds: %s"), *EmptyDiff.ErrorMessage), EmptyDiff.bSuccess);
	if (EmptyDiff.bSuccess)
	{
		TestFalse(TEXT("empty default diff is not applicable"), EmptyDiff.Data->GetBoolField(TEXT("applicable")));
		TestTrue(TEXT("empty default diff reports not_round_trippable"), HasRefusalReason(EmptyDiff.Data, TEXT("not_round_trippable")));
	}
	const FCortexCommandResult EmptyApply = FCortexGraphTextOps::ApplyText(
		AddNodeTextParams(Fixture.Blueprint, EmptyDefaultText, Revision, false, false));
	TestFalse(TEXT("empty default apply is refused"), EmptyApply.bSuccess);
	TestEqual(TEXT("empty default apply error is INVALID_OPERATION"), EmptyApply.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
	TestEqual(TEXT("live default is unchanged"),
		Fixture.PrintNode->FindPin(TEXT("InString")) ? Fixture.PrintNode->FindPin(TEXT("InString"))->DefaultValue : FString(),
		FString(TEXT("Hello")));
	TestEqual(TEXT("empty default refusal leaves nodes unchanged"), Fixture.Graph->Nodes.Num(), NodesBefore);
	TestEqual(TEXT("empty default refusal leaves dirty flag unchanged"), Fixture.Package->IsDirty(), bDirtyBefore);
	TestEqual(TEXT("empty default refusal leaves undo queue unchanged"),
		(GEditor && GEditor->Trans) ? GEditor->Trans->GetQueueLength() : 0, QueueBefore);
	TestEqual(TEXT("empty default refusal leaves saved authoring hash unchanged"),
		FCortexGraphPatchState::ComputeFingerprint(Fixture.Blueprint)->GetStringField(TEXT("graph_authoring_hash")), HashBefore);

	// 65 added nodes exceeds the 64-node patch limit: diff reports limit and apply refuses before mutation.
	FString ManyNodesText = Text;
	for (int32 Index = 0; Index < 65; ++Index)
	{
		const FGuid Guid(0x60000000u + static_cast<uint32>(Index), 0x11112222u, 0x33334444u, 0x55556666u);
		ManyNodesText += FString::Printf(TEXT("node %s CallFunction {\"function_name\":\"PrintString\",\"owner_class\":\"/Script/Engine.KismetSystemLibrary\"}\n"), *Guid.ToString());
	}
	TSharedPtr<FJsonObject> LimitDiffParams = MakeShared<FJsonObject>();
	LimitDiffParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	LimitDiffParams->SetStringField(TEXT("text"), ManyNodesText);
	const FCortexCommandResult LimitDiff = FCortexGraphTextOps::DiffText(LimitDiffParams);
	TestTrue(FString::Printf(TEXT("limit diff succeeds: %s"), *LimitDiff.ErrorMessage), LimitDiff.bSuccess);
	if (LimitDiff.bSuccess)
	{
		TestFalse(TEXT("limit diff is not applicable"), LimitDiff.Data->GetBoolField(TEXT("applicable")));
		TestTrue(TEXT("limit diff reports limit refusal"), HasRefusalReason(LimitDiff.Data, TEXT("limit")));
	}
	const FCortexCommandResult LimitApply = FCortexGraphTextOps::ApplyText(
		AddNodeTextParams(Fixture.Blueprint, ManyNodesText, Revision, false, false));
	TestFalse(TEXT("over-limit apply is refused"), LimitApply.bSuccess);
	TestEqual(TEXT("over-limit apply error is LIMIT_EXCEEDED"), LimitApply.ErrorCode, FString(CortexErrorCodes::LimitExceeded));
	TestEqual(TEXT("over-limit refusal leaves nodes unchanged"), Fixture.Graph->Nodes.Num(), NodesBefore);
	TestEqual(TEXT("over-limit refusal leaves dirty flag unchanged"), Fixture.Package->IsDirty(), bDirtyBefore);
	TestEqual(TEXT("over-limit refusal leaves undo queue unchanged"),
		(GEditor && GEditor->Trans) ? GEditor->Trans->GetQueueLength() : 0, QueueBefore);
	TestEqual(TEXT("over-limit refusal leaves authoring hash unchanged"),
		FCortexGraphPatchState::ComputeFingerprint(Fixture.Blueprint)->GetStringField(TEXT("graph_authoring_hash")), HashBefore);

	Fixture.Cleanup();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextExecutionErrorVerificationTest,
	"Cortex.Graph.Text.Ops.ExecutionErrorVerification",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextExecutionErrorVerificationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextOpsTest;
	{
		FFixture Fixture;
		TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsBlocked_T9")));
		if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }
		FString Revision;
		const TSharedPtr<FJsonObject> Exported = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
		if (!Exported.IsValid()) { Fixture.Cleanup(); return false; }
		const FGuid NewGuid(0x91000001, 0x22223333, 0x44445555, 0x66667777);
		const FString Edited = EditedTextWithNewPrint(Exported->GetStringField(TEXT("text")), Fixture.PrintNode->NodeGuid.ToString(), NewGuid);
		const int32 NodesBefore = Fixture.Graph->Nodes.Num();
		FCortexAssetMutationGuard::Block(Fixture.Blueprint, TEXT("test blocked asset"));
		const FCortexCommandResult Result = FCortexGraphTextOps::ApplyText(
			AddNodeTextParams(Fixture.Blueprint, Edited, Revision, false, false));
		TestFalse(TEXT("blocked apply fails"), Result.bSuccess);
		TestEqual(TEXT("blocked apply error code"), Result.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
		const TSharedPtr<FJsonObject> Verification = Result.ErrorDetails.IsValid()
			? Result.ErrorDetails->GetObjectField(TEXT("verification"))
			: nullptr;
		TestTrue(TEXT("blocked apply carries verification"), Verification.IsValid());
		if (Verification.IsValid())
		{
			TestFalse(TEXT("blocked apply verification is not verified"), Verification->GetBoolField(TEXT("verified")));
			TestFalse(TEXT("coordinator refusal is not labeled VERIFICATION_FAILED"), Verification->HasField(TEXT("error_code")));
		}
		TestEqual(TEXT("blocked refusal leaves nodes unchanged"), Fixture.Graph->Nodes.Num(), NodesBefore);
		Fixture.Cleanup();
	}

	{
		FFixture Fixture;
		TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsVerifyFailure_T10")));
		if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }
		FString Revision;
		const TSharedPtr<FJsonObject> Exported = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
		if (!Exported.IsValid()) { Fixture.Cleanup(); return false; }
		const FGuid NewGuid(0x92000001, 0x22223333, 0x44445555, 0x66667777);
		const FString Edited = EditedTextWithNewPrint(Exported->GetStringField(TEXT("text")), Fixture.PrintNode->NodeGuid.ToString(), NewGuid);
		FCortexGraphPatchOps::SetApplyFaultPointForTesting(TEXT("verification_failure"));
		const FCortexCommandResult Result = FCortexGraphTextOps::ApplyText(
			AddNodeTextParams(Fixture.Blueprint, Edited, Revision, true, true));
		TestFalse(TEXT("injected preview verification failure fails"), Result.bSuccess);
		TestEqual(TEXT("preview verification failure error code"), Result.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
		const TSharedPtr<FJsonObject> Verification = Result.ErrorDetails.IsValid()
			? Result.ErrorDetails->GetObjectField(TEXT("verification"))
			: nullptr;
		TestTrue(TEXT("preview verification failure carries verification"), Verification.IsValid());
		if (Verification.IsValid())
		{
			TestFalse(TEXT("preview verification failure is not verified"), Verification->GetBoolField(TEXT("verified")));
			TestEqual(TEXT("unverified rollback is labeled VERIFICATION_FAILED"),
				Verification->GetStringField(TEXT("error_code")), FString(TEXT("VERIFICATION_FAILED")));
			const TSharedPtr<FJsonObject> Checks = Verification->GetObjectField(TEXT("checks"));
			TestTrue(TEXT("preview verification failure marks restored failed"),
				Checks.IsValid() && Checks->GetObjectField(TEXT("restored"))->GetBoolField(TEXT("pass")) == false);
		}
		TestEqual(TEXT("preview verification failure reports unverified rollback"),
			Result.ErrorDetails.IsValid() ? Result.ErrorDetails->GetStringField(TEXT("rollback_status")) : FString(),
			FString(TEXT("unverified")));
		TestTrue(TEXT("preview verification failure blocks the asset"),
			Result.ErrorDetails.IsValid() && Result.ErrorDetails->GetBoolField(TEXT("blocked")));
		Fixture.Cleanup();
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextExportFamiliesTest,
	"Cortex.Graph.Text.Ops.ExportFamilies",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextExportFamiliesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextOpsTest;
	FFixture Fixture;
	TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsFamilies_T11")));
	if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }

	FEdGraphPinType StringType;
	StringType.PinCategory = UEdGraphSchema_K2::PC_String;
	FBlueprintEditorUtils::AddMemberVariable(Fixture.Blueprint, FName(TEXT("CortexTextVar")), StringType);
	FBlueprintEditorUtils::AddMemberVariable(Fixture.Blueprint, FName(TEXT("CortexTextSetVar")), StringType);

	auto AddNode = [&](UEdGraphNode* Node) -> UEdGraphNode*
	{
		Node->CreateNewGuid();
		Fixture.Graph->AddNode(Node, false, false);
		Node->AllocateDefaultPins();
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Fixture.Blueprint);
		return Node;
	};

	UK2Node_VariableGet* VarGet = NewObject<UK2Node_VariableGet>(Fixture.Graph);
	VarGet->VariableReference.SetSelfMember(FName(TEXT("CortexTextVar")));
	AddNode(VarGet);
	UK2Node_VariableSet* VarSet = NewObject<UK2Node_VariableSet>(Fixture.Graph);
	VarSet->VariableReference.SetSelfMember(FName(TEXT("CortexTextSetVar")));
	AddNode(VarSet);
	UK2Node_Self* SelfNode = Cast<UK2Node_Self>(AddNode(NewObject<UK2Node_Self>(Fixture.Graph)));
	UK2Node_Knot* KnotNode = Cast<UK2Node_Knot>(AddNode(NewObject<UK2Node_Knot>(Fixture.Graph)));
	UK2Node_MakeArray* MakeArrayNode = Cast<UK2Node_MakeArray>(AddNode(NewObject<UK2Node_MakeArray>(Fixture.Graph)));
	UK2Node_SwitchString* SwitchStringNode = Cast<UK2Node_SwitchString>(AddNode(NewObject<UK2Node_SwitchString>(Fixture.Graph)));
	UK2Node_SwitchInteger* SwitchIntegerNode = Cast<UK2Node_SwitchInteger>(AddNode(NewObject<UK2Node_SwitchInteger>(Fixture.Graph)));
	UK2Node_DynamicCast* CastNode = NewObject<UK2Node_DynamicCast>(Fixture.Graph);
	CastNode->TargetType = AActor::StaticClass();
	CastNode->SetPurity(true);
	AddNode(CastNode);
	UK2Node_Event* EventNode = NewObject<UK2Node_Event>(Fixture.Graph);
	EventNode->EventReference.SetExternalMember(FName(TEXT("ReceiveBeginPlay")), AActor::StaticClass());
	AddNode(EventNode);
	UK2Node_GenericCreateObject* CreateNode = Cast<UK2Node_GenericCreateObject>(AddNode(NewObject<UK2Node_GenericCreateObject>(Fixture.Graph)));
	if (CreateNode && CreateNode->GetClassPin())
	{
		CreateNode->GetClassPin()->DefaultObject = UDataTable::StaticClass();
		CreateNode->PinDefaultValueChanged(CreateNode->GetClassPin());
		CreateNode->ReconstructNode();
	}
	UK2Node_SwitchEnum* SwitchEnumNode = NewObject<UK2Node_SwitchEnum>(Fixture.Graph);
	if (UEnum* CollisionEnum = FindFirstObject<UEnum>(TEXT("ECollisionChannel")))
	{
		SwitchEnumNode->SetEnum(CollisionEnum);
	}
	AddNode(SwitchEnumNode);
	UEdGraph* MacroGraph = FBlueprintEditorUtils::CreateNewGraph(
		Fixture.Blueprint, FName(TEXT("Macro_TextFamilies")), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	UK2Node_MacroInstance* MacroNode = NewObject<UK2Node_MacroInstance>(Fixture.Graph);
	if (MacroGraph)
	{
		FBlueprintEditorUtils::AddMacroGraph(Fixture.Blueprint, MacroGraph, true, nullptr);
		MacroNode->SetMacroGraph(MacroGraph);
	}
	AddNode(MacroNode);
	UK2Node_CustomEvent* OpaqueNode = NewObject<UK2Node_CustomEvent>(Fixture.Graph);
	OpaqueNode->CustomFunctionName = FName(TEXT("CortexTextOpaqueEvent"));
	AddNode(OpaqueNode);

	FString Revision;
	const TSharedPtr<FJsonObject> Exported = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
	if (!Exported.IsValid()) { Fixture.Cleanup(); return false; }
	const FString Text = Exported->GetStringField(TEXT("text"));
	auto ExpectAuthorable = [&](UEdGraphNode* Node, const TCHAR* Family)
	{
		TestTrue(FString::Printf(TEXT("%s exports as authorable node"), Family),
			Node && Text.Contains(FString::Printf(TEXT("node %s %s"), *Node->NodeGuid.ToString(), Family)));
	};
	ExpectAuthorable(Fixture.PrintNode, TEXT("CallFunction"));
	ExpectAuthorable(VarGet, TEXT("VariableGet"));
	ExpectAuthorable(VarSet, TEXT("VariableSet"));
	ExpectAuthorable(SelfNode, TEXT("Self"));
	ExpectAuthorable(KnotNode, TEXT("Knot"));
	ExpectAuthorable(MakeArrayNode, TEXT("MakeArray"));
	ExpectAuthorable(SwitchStringNode, TEXT("SwitchString"));
	ExpectAuthorable(SwitchIntegerNode, TEXT("SwitchInteger"));
	ExpectAuthorable(CastNode, TEXT("DynamicCast"));
	ExpectAuthorable(EventNode, TEXT("Event"));
	ExpectAuthorable(CreateNode, TEXT("ConstructObject"));
	ExpectAuthorable(SwitchEnumNode, TEXT("SwitchEnum"));
	ExpectAuthorable(MacroNode, TEXT("MacroInstance"));
	TestTrue(TEXT("CustomEvent exports as opaque"),
		OpaqueNode && Text.Contains(FString::Printf(TEXT("opaque %s"), *OpaqueNode->NodeGuid.ToString())));
	TestTrue(TEXT("opaque count includes CustomEvent"),
		static_cast<int32>(Exported->GetObjectField(TEXT("counts"))->GetNumberField(TEXT("opaque"))) >= 1);

	TSharedPtr<FJsonObject> DiffParams = MakeShared<FJsonObject>();
	DiffParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	DiffParams->SetStringField(TEXT("text"), Text);
	const FCortexCommandResult Diff = FCortexGraphTextOps::DiffText(DiffParams);
	TestTrue(FString::Printf(TEXT("family export diff succeeds: %s"), *Diff.ErrorMessage), Diff.bSuccess);
	if (Diff.bSuccess)
	{
		TestTrue(TEXT("family export diff is applicable"), Diff.Data->GetBoolField(TEXT("applicable")));
		TestEqual(TEXT("family export diff has no refusals"), Diff.Data->GetArrayField(TEXT("refusals")).Num(), 0);
	}
	const FCortexCommandResult Apply = FCortexGraphTextOps::ApplyText(
		AddNodeTextParams(Fixture.Blueprint, Text, Revision, false, false));
	TestTrue(FString::Printf(TEXT("family export re-applies unchanged: %s"), *Apply.ErrorMessage), Apply.bSuccess);
	if (Apply.bSuccess)
	{
		TestEqual(TEXT("family export apply is unchanged"), Apply.Data->GetStringField(TEXT("apply_status")), FString(TEXT("unchanged")));
	}
	Fixture.Cleanup();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextRefusalReasonsTest,
	"Cortex.Graph.Text.Ops.RefusalReasons",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextRefusalReasonsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextOpsTest;
	FFixture Fixture;
	TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsRefusals_T12")));
	if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }
	FEdGraphPinType StringType;
	StringType.PinCategory = UEdGraphSchema_K2::PC_String;
	FBlueprintEditorUtils::AddMemberVariable(Fixture.Blueprint, FName(TEXT("CortexTextConnVar")), StringType);
	UK2Node_CustomEvent* OpaqueNode = NewObject<UK2Node_CustomEvent>(Fixture.Graph);
	OpaqueNode->CustomFunctionName = FName(TEXT("CortexTextOpaqueRefusal"));
	OpaqueNode->CreateNewGuid();
	Fixture.Graph->AddNode(OpaqueNode, false, false);
	OpaqueNode->AllocateDefaultPins();
	UK2Node_Event* EventNode = NewObject<UK2Node_Event>(Fixture.Graph);
	EventNode->EventReference.SetExternalMember(FName(TEXT("ReceiveBeginPlay")), AActor::StaticClass());
	EventNode->CreateNewGuid();
	Fixture.Graph->AddNode(EventNode, false, false);
	EventNode->AllocateDefaultPins();
	UK2Node_CreateDelegate* DelegateNode = NewObject<UK2Node_CreateDelegate>(Fixture.Graph);
	DelegateNode->CreateNewGuid();
	Fixture.Graph->AddNode(DelegateNode, false, false);
	DelegateNode->AllocateDefaultPins();
	UK2Node_Knot* DelegateKnot = NewObject<UK2Node_Knot>(Fixture.Graph);
	DelegateKnot->CreateNewGuid();
	Fixture.Graph->AddNode(DelegateKnot, false, false);
	DelegateKnot->AllocateDefaultPins();
	const UEdGraphSchema_K2* Schema = Cast<UEdGraphSchema_K2>(Fixture.Graph->GetSchema());
	TestTrue(TEXT("delegate output links to a removable knot"),
		Schema && DelegateNode->GetDelegateOutPin() && DelegateKnot->GetInputPin()
			&& Schema->TryCreateConnection(DelegateNode->GetDelegateOutPin(), DelegateKnot->GetInputPin()));
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Fixture.Blueprint);

	FString Revision;
	const TSharedPtr<FJsonObject> Exported = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
	if (!Exported.IsValid()) { Fixture.Cleanup(); return false; }
	const FString Text = Exported->GetStringField(TEXT("text"));
	const FString PrintGuid = Fixture.PrintNode->NodeGuid.ToString();
	const FString OpaqueGuid = OpaqueNode->NodeGuid.ToString();
	const FString EventGuid = EventNode->NodeGuid.ToString();
	const int32 QueueBefore = (GEditor && GEditor->Trans) ? GEditor->Trans->GetQueueLength() : 0;
	const bool bDirtyBefore = Fixture.Package->IsDirty();

	auto ExpectRefusal = [&](const TCHAR* Label, const FString& EditedText, const TCHAR* Reason)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
		Params->SetStringField(TEXT("text"), EditedText);
		const FCortexCommandResult Result = FCortexGraphTextOps::DiffText(Params);
		TestTrue(FString::Printf(TEXT("%s diff succeeds: %s"), Label, *Result.ErrorMessage), Result.bSuccess);
		if (Result.bSuccess)
		{
			TestFalse(FString::Printf(TEXT("%s is not applicable"), Label), Result.Data->GetBoolField(TEXT("applicable")));
			TestTrue(FString::Printf(TEXT("%s reports %s"), Label, Reason), HasRefusalReason(Result.Data, Reason));
		}
	};

	ExpectRefusal(TEXT("opaque_retyped"),
		Text.Replace(TEXT("/Script/BlueprintGraph.K2Node_CustomEvent"), TEXT("/Script/BlueprintGraph.K2Node_Composite")),
		TEXT("opaque_retyped"));
	ExpectRefusal(TEXT("opaque_create"),
		Text + FString::Printf(TEXT("opaque %s \"/Script/BlueprintGraph.K2Node_CustomEvent\"\n"), *FGuid(0xA1000001u, 0x11112222u, 0x33334444u, 0x55556666u).ToString()),
		TEXT("opaque_create"));
	ExpectRefusal(TEXT("not_text_authorable"),
		Text.Replace(*FString::Printf(TEXT("node %s CallFunction"), *PrintGuid), *FString::Printf(TEXT("node %s CustomEvent"), *PrintGuid)),
		TEXT("not_text_authorable"));
	ExpectRefusal(TEXT("not_default_pin"),
		Text.Replace(*FString::Printf(TEXT("default %s \"InString\""), *PrintGuid), *FString::Printf(TEXT("default %s \"then\""), *PrintGuid)),
		TEXT("not_default_pin"));
	ExpectRefusal(TEXT("native_default_edit"),
		Text.Replace(TEXT("{\"kind\":\"string\",\"value\":\"Hello\"}"), TEXT("{\"kind\":\"native\",\"value\":\"Hello\"}")),
		TEXT("native_default_edit"));
	ExpectRefusal(TEXT("removal_blocked"),
		RemoveLineContaining(Text, EventGuid),
		TEXT("removal_blocked"));
	{
		const FString UnlinkedText = RemoveLineContaining(Text, DelegateKnot->NodeGuid.ToString());
		ExpectRefusal(TEXT("unlinked_create_delegate"), UnlinkedText, TEXT("unlinked_create_delegate"));
		const int32 NodesBefore = Fixture.Graph->Nodes.Num();
		const FCortexCommandResult Apply = FCortexGraphTextOps::ApplyText(
			AddNodeTextParams(Fixture.Blueprint, UnlinkedText, Revision, false, false));
		TestFalse(TEXT("unlinked_create_delegate apply is refused"), Apply.bSuccess);
		TestEqual(TEXT("unlinked_create_delegate apply error"), Apply.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
		TestTrue(TEXT("unlinked_create_delegate apply carries reason"),
			Apply.ErrorDetails.IsValid() && Apply.ErrorDetails->GetStringField(TEXT("reason")) == TEXT("unlinked_create_delegate"));
		TestEqual(TEXT("unlinked_create_delegate apply leaves nodes unchanged"), Fixture.Graph->Nodes.Num(), NodesBefore);
		TestEqual(TEXT("unlinked_create_delegate apply leaves dirty flag unchanged"), Fixture.Package->IsDirty(), bDirtyBefore);
		TestEqual(TEXT("unlinked_create_delegate apply leaves undo queue unchanged"),
			(GEditor && GEditor->Trans) ? GEditor->Trans->GetQueueLength() : 0, QueueBefore);
	}
	{
		const FGuid ConnectedGetGuid(0xA2000001u, 0x11112222u, 0x33334444u, 0x55556666u);
		FString ConnectedText = Text;
		ConnectedText += FString::Printf(TEXT("node %s VariableGet {\"context\":\"self\",\"variable_name\":\"CortexTextConnVar\"}\n"), *ConnectedGetGuid.ToString());
		ConnectedText += FString::Printf(TEXT("edge %s \"CortexTextConnVar\" %s \"InString\"\n"), *ConnectedGetGuid.ToString(), *PrintGuid);
		ExpectRefusal(TEXT("default_on_connected_input"), ConnectedText, TEXT("default_on_connected_input"));
	}

	TestEqual(TEXT("refusals leave undo queue unchanged"),
		(GEditor && GEditor->Trans) ? GEditor->Trans->GetQueueLength() : 0, QueueBefore);
	TestEqual(TEXT("refusals leave dirty flag unchanged"), Fixture.Package->IsDirty(), bDirtyBefore);
	Fixture.Cleanup();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphTextRemovalRewireInheritTest,
	"Cortex.Graph.Text.Ops.RemovalRewireInherit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphTextRemovalRewireInheritTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphTextOpsTest;
	FFixture Fixture;
	TestTrue(TEXT("fixture created"), Fixture.Create(TEXT("BP_TextOpsRemovalInherit_T13")));
	if (!Fixture.Blueprint) { Fixture.Cleanup(); return false; }
	UK2Node_CallFunction* Downstream = Fixture.AddCall(
		TEXT("PrintString"), UKismetSystemLibrary::StaticClass(), TEXT("Down"));
	if (!Downstream) { Fixture.Cleanup(); return false; }
	UK2Node_Knot* Knot = NewObject<UK2Node_Knot>(Fixture.Graph);
	Knot->AllocateDefaultPins();
	Knot->NodeGuid = FGuid::NewGuid();
	const FGuid KnotGuidValue = Knot->NodeGuid;
	Fixture.Graph->AddNode(Knot, false, false);
	const UEdGraphSchema_K2* Schema = Cast<UEdGraphSchema_K2>(Fixture.Graph->GetSchema());
	UEdGraphPin* PrintThen = Fixture.PrintNode->FindPin(TEXT("then"), EGPD_Output);
	UEdGraphPin* DownExec = Downstream->FindPin(TEXT("execute"), EGPD_Input);
	TestTrue(TEXT("exec pins exist"), Schema && PrintThen && DownExec && Knot->GetInputPin() && Knot->GetOutputPin());
	if (!Schema || !PrintThen || !DownExec || !Knot->GetInputPin() || !Knot->GetOutputPin())
	{
		Fixture.Cleanup();
		return false;
	}
	TestTrue(TEXT("print links to knot"), Schema->TryCreateConnection(PrintThen, Knot->GetInputPin()));
	TestTrue(TEXT("knot links to downstream"), Schema->TryCreateConnection(Knot->GetOutputPin(), DownExec));
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Fixture.Blueprint);

	FString Revision;
	const TSharedPtr<FJsonObject> Exported = Export(*this, Fixture.Blueprint, Fixture.Graph, &Revision);
	if (!Exported.IsValid()) { Fixture.Cleanup(); return false; }
	const FString Text = Exported->GetStringField(TEXT("text"));
	const FString PrintGuid = Fixture.PrintNode->NodeGuid.ToString();
	const FString DownGuid = Downstream->NodeGuid.ToString();
	const FString KnotGuid = Knot->NodeGuid.ToString();
	TestTrue(TEXT("export emits downstream default"),
		Text.Contains(FString::Printf(TEXT("default %s \""), *DownGuid)));
	FString Edited = RemoveLineContaining(Text, KnotGuid);
	Edited += FString::Printf(TEXT("edge %s \"then\" %s \"execute\"\n"), *PrintGuid, *DownGuid);
	Edited = RemoveLineContaining(Edited, FString::Printf(TEXT("default %s "), *DownGuid));
	TestNotEqual(TEXT("removal/rewire edit changes text"), Edited, Text);

	TSharedPtr<FJsonObject> DiffParams = MakeShared<FJsonObject>();
	DiffParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	DiffParams->SetStringField(TEXT("text"), Edited);
	const FCortexCommandResult Diff = FCortexGraphTextOps::DiffText(DiffParams);
	TestTrue(FString::Printf(TEXT("removal diff succeeds: %s"), *Diff.ErrorMessage), Diff.bSuccess);
	if (Diff.bSuccess)
	{
		TestTrue(TEXT("removal diff is applicable"), Diff.Data->GetBoolField(TEXT("applicable")));
		TestEqual(TEXT("removal diff has no refusals"), Diff.Data->GetArrayField(TEXT("refusals")).Num(), 0);
		TestEqual(TEXT("removal diff removes the knot"),
			static_cast<int32>(Diff.Data->GetObjectField(TEXT("counts"))->GetNumberField(TEXT("nodes_removed"))), 1);
		TestTrue(TEXT("removal diff reports inherited default"),
			static_cast<int32>(Diff.Data->GetObjectField(TEXT("counts"))->GetNumberField(TEXT("defaults_inherited"))) >= 1);
		bool bFoundInherited = false;
		const TSharedPtr<FJsonObject> InheritedObj = Diff.Data->GetObjectField(TEXT("diff"))->GetObjectField(TEXT("defaults"));
		const TArray<TSharedPtr<FJsonValue>>* Inherited = nullptr;
		if (InheritedObj.IsValid() && InheritedObj->TryGetArrayField(TEXT("inherited"), Inherited) && Inherited)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Inherited)
			{
				const TSharedPtr<FJsonObject> Entry = Value.IsValid() ? Value->AsObject() : nullptr;
				if (Entry.IsValid() && Entry->GetStringField(TEXT("node_guid")) == DownGuid
					&& Entry->GetStringField(TEXT("pin")).Equals(TEXT("InString"), ESearchCase::IgnoreCase))
				{
					bFoundInherited = true;
					break;
				}
			}
		}
		TestTrue(TEXT("inherited defaults list names the downstream InString pin"), bFoundInherited);
	}

	const FCortexCommandResult Applied = FCortexGraphTextOps::ApplyText(
		AddNodeTextParams(Fixture.Blueprint, Edited, Revision, false, false));
	TestTrue(FString::Printf(TEXT("removal/rewire/inherit apply succeeds: %s"), *Applied.ErrorMessage), Applied.bSuccess);
	if (!Applied.bSuccess)
	{
		if (Applied.ErrorDetails.IsValid())
		{
			AddInfo(FString::Printf(TEXT("removal apply error details: %s"), *FCortexGraphPatchOps::CanonicalJson(Applied.ErrorDetails)));
		}
		Fixture.Cleanup();
		return false;
	}
	TestEqual(TEXT("removal apply status"), Applied.Data->GetStringField(TEXT("apply_status")), FString(TEXT("applied")));
	TestTrue(TEXT("removal apply verification passes"), Applied.Data->GetObjectField(TEXT("verification"))->GetBoolField(TEXT("verified")));
	TestFalse(TEXT("removed knot is gone"),
		Fixture.Graph->Nodes.ContainsByPredicate([&](UEdGraphNode* Node) { return Node && Node->NodeGuid == KnotGuidValue; }));
	UEdGraphPin* DownDefault = Downstream->FindPin(TEXT("InString"), EGPD_Input);
	TestTrue(TEXT("inherited default keeps the live stored value"),
		DownDefault && DownDefault->DefaultValue == FString(TEXT("Down")));

	FString FreshRevision;
	const TSharedPtr<FJsonObject> Fresh = Export(*this, Fixture.Blueprint, Fixture.Graph, &FreshRevision);
	if (!Fresh.IsValid()) { Fixture.Cleanup(); return false; }
	const FString FreshText = Fresh->GetStringField(TEXT("text"));
	TestFalse(TEXT("fresh export omits the removed knot"), FreshText.Contains(KnotGuid));
	TestTrue(TEXT("fresh export re-emits the inherited stored default"),
		FreshText.Contains(FString::Printf(TEXT("default %s \""), *DownGuid)));
	const FCortexCommandResult Reapply = FCortexGraphTextOps::ApplyText(
		AddNodeTextParams(Fixture.Blueprint, FreshText, FreshRevision, false, false));
	TestTrue(FString::Printf(TEXT("fresh export after removal re-applies: %s"), *Reapply.ErrorMessage), Reapply.bSuccess);
	if (Reapply.bSuccess)
	{
		TestEqual(TEXT("fresh export after removal is unchanged"), Reapply.Data->GetStringField(TEXT("apply_status")), FString(TEXT("unchanged")));
	}
	Fixture.Cleanup();
	return true;
}

#endif
