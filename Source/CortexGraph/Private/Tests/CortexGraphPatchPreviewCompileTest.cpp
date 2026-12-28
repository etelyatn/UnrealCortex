#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"
#include "Operations/CortexGraphPatchOps.h"
#include "Operations/CortexGraphPatchState.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CustomEvent.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphPatchPreviewCompileTest
{
static void Cleanup(UPackage* Package, UBlueprint* Blueprint, FDelegateHandle ObserverHandle)
{
	FCortexGraphPatchOps::ClearOperationObserverForTesting();
	FCortexGraphPatchOps::SetApplyFaultPointForTesting(NAME_None);
	if (GEditor && GEditor->Trans)
	{
		GEditor->Trans->Reset(FText::FromString(TEXT("CortexGraphPatchPreviewCompileCleanup")));
	}
	if (Blueprint)
	{
		Blueprint->ClearFlags(RF_Standalone);
		CortexTest::Retire(Blueprint);
	}
	if (Package)
	{
		Package->ClearFlags(RF_Standalone);
		CortexTest::Retire(Package);
	}
	(void)ObserverHandle;
}

static UBlueprint* MakeBlueprint(UPackage*& OutPackage, const TCHAR* Name)
{
	OutPackage = CreatePackage(*FString::Printf(TEXT("/Game/Temp/%s"), Name));
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(), OutPackage, FName(Name), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (Blueprint)
	{
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
	}
	return Blueprint;
}

static TSharedPtr<FJsonObject> BaseRequest(UBlueprint* Blueprint, const TCHAR* PatchId, const bool bCompile)
{
	TSharedPtr<FJsonObject> Request = MakeShared<FJsonObject>();
	Request->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Request->SetStringField(TEXT("patch_id"), PatchId);
	TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> GraphRef = MakeShared<FJsonObject>();
	GraphRef->SetStringField(TEXT("graph_guid"), Blueprint->UbergraphPages[0]->GraphGuid.ToString());
	Target->SetObjectField(TEXT("graph_ref"), GraphRef);
	Request->SetObjectField(TEXT("target"), Target);
	Request->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(Blueprint));
	Request->SetArrayField(TEXT("nodes"), TArray<TSharedPtr<FJsonValue>>());
	Request->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
	Request->SetArrayField(TEXT("pin_updates"), TArray<TSharedPtr<FJsonValue>>());
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetBoolField(TEXT("compile"), bCompile);
	Request->SetBoolField(TEXT("save"), false);
	Request->SetBoolField(TEXT("allow_noop"), true);
	return Request;
}

static TSharedPtr<FJsonObject> PrintNodeJson()
{
	TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
	Node->SetStringField(TEXT("client_id"), TEXT("preview_note"));
	Node->SetStringField(TEXT("node_class"), TEXT("CallFunction"));
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("function_name"), TEXT("PrintString"));
	Params->SetStringField(TEXT("owner_class"), TEXT("/Script/Engine.KismetSystemLibrary"));
	Node->SetObjectField(TEXT("params"), Params);
	return Node;
}

static int32 CountNodes(UBlueprint* Blueprint)
{
	int32 Count = 0;
	for (UEdGraph* Graph : Blueprint->UbergraphPages)
	{
		Count += Graph ? Graph->Nodes.Num() : 0;
	}
	return Count;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchPreviewCompileSuccessTest,
	"Cortex.Graph.Patch.PreviewCompile.Success",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchPreviewCompileSuccessTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphPatchPreviewCompileTest;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = MakeBlueprint(Package, TEXT("BP_PatchPreviewCompileSuccess_T61"));
	if (!Blueprint) return false;

	for (int32 Case = 0; Case < 2; ++Case)
	{
		if (Case == 0) Package->ClearDirtyFlag(); else Package->MarkPackageDirty();
		const bool bDirtyBefore = Package->IsDirty();
		const EBlueprintStatus StatusBefore = Blueprint->Status;
		const FString HashBefore = FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash"));
		const FString GeneratedBefore = FCortexGraphPatchState::ComputeGeneratedStateDigest(Blueprint);
		const int32 NodesBefore = CountNodes(Blueprint);

		TSharedPtr<FJsonObject> Request = BaseRequest(Blueprint, Case == 0
			? TEXT("41111111-2222-3333-4444-555555555551")
			: TEXT("41111111-2222-3333-4444-555555555552"), true);
		TArray<TSharedPtr<FJsonValue>> Nodes;
		Nodes.Add(MakeShared<FJsonValueObject>(PrintNodeJson()));
		Request->SetArrayField(TEXT("nodes"), Nodes);

		FCortexGraphPatchInternalOptions Options;
		Options.bPreviewCompile = true;
		Options.bAllowExplicitNodeGuids = true;
		Options.bAllowNodeRemoval = true;
		FCortexGraphPatchOutcome Outcome;
		FCortexCommandResult Error;
		TestTrue(FString::Printf(TEXT("preview compile succeeds (case %d): %s"), Case, *Error.ErrorMessage),
			FCortexGraphPatchOps::Execute(Blueprint, Request, Options, Outcome, Error));
		TestEqual(TEXT("apply phase ran"), Outcome.ApplyStatus, FString(TEXT("applied")));
		TestEqual(TEXT("compile status"), Outcome.CompileStatus, FString(TEXT("compiled")));
		TestEqual(TEXT("readback status"), Outcome.ReadbackStatus, FString(TEXT("matched")));
		TestEqual(TEXT("rollback status"), Outcome.RollbackStatus, FString(TEXT("restored")));
		TestEqual(TEXT("one target compile"), Outcome.TargetCompileCount, 1);
		TestEqual(TEXT("one recovery compile"), Outcome.RecoveryCompileCount, 1);
		TestFalse(TEXT("preview compile never saves"), Outcome.bSaved);
		TestFalse(TEXT("preview compile does not block"), Outcome.bBlocked);
		TestEqual(TEXT("node count restored"), CountNodes(Blueprint), NodesBefore);
		TestEqual(TEXT("authoring hash restored"),
			FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash")), HashBefore);
		TestEqual(TEXT("generated state restored"), FCortexGraphPatchState::ComputeGeneratedStateDigest(Blueprint), GeneratedBefore);
		TestEqual(TEXT("status restored"), Blueprint->Status, StatusBefore);
		TestEqual(TEXT("dirty flag restored"), Package->IsDirty(), bDirtyBefore);
	}

	Cleanup(Package, Blueprint, FDelegateHandle());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchPreviewCompileFailureTest,
	"Cortex.Graph.Patch.PreviewCompile.CompileFailure",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchPreviewCompileFailureTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphPatchPreviewCompileTest;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = MakeBlueprint(Package, TEXT("BP_PatchPreviewCompileFailure_T62"));
	if (!Blueprint) return false;
	const FString HashBefore = FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash"));
	const FString GeneratedBefore = FCortexGraphPatchState::ComputeGeneratedStateDigest(Blueprint);
	const int32 NodesBefore = CountNodes(Blueprint);
	const bool bDirtyBefore = Package->IsDirty();

	FCortexGraphPatchOps::SetOperationObserverForTesting(
		[](const FName Operation, UBlueprint* Target)
		{
			if (Operation != TEXT("target_compile") || !Target) return;
			TArray<UEdGraph*> Graphs;
			Target->GetAllGraphs(Graphs);
			for (UEdGraph* Graph : Graphs)
			{
				if (!Graph) continue;
				for (UEdGraphNode* Node : Graph->Nodes)
				{
					UK2Node_CustomEvent* Event = Cast<UK2Node_CustomEvent>(Node);
					if (Event && Event->CustomFunctionName.IsNone())
					{
						Event->CustomFunctionName = FName(TEXT("ReceiveBeginPlay"));
						return;
					}
				}
			}
		});

	TSharedPtr<FJsonObject> Request = BaseRequest(Blueprint, TEXT("42111111-2222-3333-4444-555555555551"), true);
	TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
	Node->SetStringField(TEXT("client_id"), TEXT("compile_error"));
	Node->SetStringField(TEXT("node_class"), TEXT("CustomEvent"));
	TArray<TSharedPtr<FJsonValue>> Nodes;
	Nodes.Add(MakeShared<FJsonValueObject>(Node));
	Request->SetArrayField(TEXT("nodes"), Nodes);

	FCortexGraphPatchInternalOptions Options;
	Options.bPreviewCompile = true;
	Options.bAllowExplicitNodeGuids = true;
	Options.bAllowNodeRemoval = true;
	FCortexGraphPatchOutcome Outcome;
	FCortexCommandResult Error;
	AddExpectedError(TEXT("name conflicts with a native"), EAutomationExpectedErrorFlags::Contains, 1);
	const bool bResult = FCortexGraphPatchOps::Execute(Blueprint, Request, Options, Outcome, Error);
	TestTrue(FString::Printf(TEXT("preview compile reports compile failure as success: %s"), *Error.ErrorMessage), bResult);
	TestEqual(TEXT("compile status failed"), Outcome.CompileStatus, FString(TEXT("failed")));
	TestEqual(TEXT("rollback status restored"), Outcome.RollbackStatus, FString(TEXT("restored")));
	TestEqual(TEXT("target compile counted"), Outcome.TargetCompileCount, 1);
	TestEqual(TEXT("recovery compile counted"), Outcome.RecoveryCompileCount, 1);
	TestFalse(TEXT("compile failure preview does not block"), Outcome.bBlocked);
	TestEqual(TEXT("node count restored"), CountNodes(Blueprint), NodesBefore);
	TestEqual(TEXT("authoring hash restored"),
		FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash")), HashBefore);
	TestEqual(TEXT("generated state restored"), FCortexGraphPatchState::ComputeGeneratedStateDigest(Blueprint), GeneratedBefore);
	TestEqual(TEXT("dirty flag restored"), Package->IsDirty(), bDirtyBefore);

	Cleanup(Package, Blueprint, FDelegateHandle());
	return true;
}

#endif
