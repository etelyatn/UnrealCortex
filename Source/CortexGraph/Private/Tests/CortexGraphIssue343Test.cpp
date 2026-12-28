// Issue 343: graph tool consistency. The apply_patch validation hash commits to the edit, not to the
// execution flags; add_node accepts an agreeing owner_class + combined selector; get_subgraph can
// read a mid-size graph through a pin-free summary whose edges are the lean topology.

#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"

#include "CortexCommandRouter.h"
#include "CortexGraphCommandHandler.h"
#include "CortexGraphTestContentRoot.h"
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
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphIssue343Test
{
	struct FIssue343Fixture
	{
		UPackage* Package = nullptr;
		UBlueprint* Blueprint = nullptr;
		UEdGraph* Graph = nullptr;
		FString OwnedPackageName;
	};

	inline void Issue343Cleanup(FIssue343Fixture& Fixture)
	{
		if (GEditor && GEditor->Trans)
		{
			GEditor->Trans->Reset(FText::FromString(TEXT("CortexGraphIssue343Cleanup")));
		}
		if (Fixture.Blueprint)
		{
			Fixture.Blueprint->ClearFlags(RF_Standalone);
			CortexTest::Retire(Fixture.Blueprint);
			Fixture.Blueprint = nullptr;
		}
		if (Fixture.Package)
		{
			Fixture.Package->ClearFlags(RF_Standalone);
			CortexTest::Retire(Fixture.Package);
			Fixture.Package = nullptr;
		}
		Fixture.Graph = nullptr;
	}

	inline bool Issue343CreateFixture(FAutomationTestBase& Test, const TCHAR* Name, FIssue343Fixture& Out)
	{
		Out.Package = CreateCortexGraphTestPackage(Name, Out.OwnedPackageName);
		Out.Blueprint = FKismetEditorUtilities::CreateBlueprint(
			AActor::StaticClass(), Out.Package, FName(Name), BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		if (!Test.TestNotNull(TEXT("fixture Blueprint created"), Out.Blueprint))
		{
			return false;
		}
		Out.Graph = FBlueprintEditorUtils::FindEventGraph(Out.Blueprint);
		return Test.TestNotNull(TEXT("fixture event graph exists"), Out.Graph);
	}

	inline FCortexCommandRouter Issue343MakeGraphRouter()
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.1"),
			MakeShared<FCortexGraphCommandHandler>());
		return Router;
	}

	inline TSharedPtr<FJsonObject> Issue343PatchRequest(
		UBlueprint* Blueprint, UEdGraph* Graph, const TCHAR* PatchId,
		const bool bDryRun, const bool bCompile, const bool bAllowNoop)
	{
		TSharedPtr<FJsonObject> Request = MakeShared<FJsonObject>();
		Request->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Request->SetStringField(TEXT("patch_id"), PatchId);

		TSharedPtr<FJsonObject> GraphRef = MakeShared<FJsonObject>();
		GraphRef->SetStringField(TEXT("graph_guid"), Graph->GraphGuid.ToString());
		TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
		Target->SetObjectField(TEXT("graph_ref"), GraphRef);
		Request->SetObjectField(TEXT("target"), Target);
		Request->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(Blueprint));

		TSharedPtr<FJsonObject> NodeParams = MakeShared<FJsonObject>();
		NodeParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
		TSharedPtr<FJsonObject> Position = MakeShared<FJsonObject>();
		Position->SetNumberField(TEXT("x"), 200);
		Position->SetNumberField(TEXT("y"), 200);
		TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
		Node->SetStringField(TEXT("client_id"), TEXT("issue343_print"));
		Node->SetStringField(TEXT("node_class"), TEXT("K2Node_CallFunction"));
		Node->SetObjectField(TEXT("params"), NodeParams);
		Node->SetObjectField(TEXT("position"), Position);
		TArray<TSharedPtr<FJsonValue>> Nodes;
		Nodes.Add(MakeShared<FJsonValueObject>(Node));
		Request->SetArrayField(TEXT("nodes"), Nodes);
		Request->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
		Request->SetBoolField(TEXT("dry_run"), bDryRun);
		Request->SetBoolField(TEXT("compile"), bCompile);
		Request->SetBoolField(TEXT("save"), false);
		Request->SetBoolField(TEXT("allow_noop"), bAllowNoop);
		return Request;
	}

	inline UK2Node_CallFunction* Issue343AddPrint(UEdGraph* Graph, const int32 X, const int32 Y)
	{
		UK2Node_CallFunction* Call = NewObject<UK2Node_CallFunction>(Graph);
		Call->FunctionReference.SetExternalMember(FName(TEXT("PrintString")), UKismetSystemLibrary::StaticClass());
		Call->CreateNewGuid();
		Call->AllocateDefaultPins();
		Call->NodePosX = X;
		Call->NodePosY = Y;
		Graph->AddNode(Call, true, false);
		return Call;
	}
}

// ============================================================================
// The preview hash commits to the edit only: the same edit applies with a
// different compile/allow_noop, and a wrong hash still fails STALE_PRECONDITION.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue343PatchHashTest,
	"Cortex.Graph.Issue343.PatchHash.ExecutionFlagsIgnored",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue343PatchHashTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue343Test;

	FIssue343Fixture Fixture;
	if (!Issue343CreateFixture(*this, TEXT("BP_Issue343Hash"), Fixture))
	{
		Issue343Cleanup(Fixture);
		return false;
	}
	FCortexCommandRouter Router = Issue343MakeGraphRouter();
	const TCHAR* PatchId = TEXT("00000000-0000-0000-0000-000000343001");

	const TSharedPtr<FJsonObject> DryRequest = Issue343PatchRequest(Fixture.Blueprint, Fixture.Graph, PatchId, true, true, false);
	const FCortexCommandResult DryResult = Router.Execute(TEXT("graph.apply_patch"), DryRequest);
	if (!TestTrue(FString::Printf(TEXT("The dry run succeeds: %s"), *DryResult.ErrorMessage), DryResult.bSuccess))
	{
		Issue343Cleanup(Fixture);
		return false;
	}
	FString ValidationHash;
	TestTrue(TEXT("The dry run publishes validation_hash"), DryResult.Data.IsValid() && DryResult.Data->TryGetStringField(TEXT("validation_hash"), ValidationHash));
	TestFalse(TEXT("validation_hash is not empty"), ValidationHash.IsEmpty());

	// Same edit, different execution policy: the preview's hash must authorize it.
	const TSharedPtr<FJsonObject> ApplyRequest = Issue343PatchRequest(Fixture.Blueprint, Fixture.Graph, PatchId, false, false, true);
	ApplyRequest->SetStringField(TEXT("expected_validation_hash"), ValidationHash);
	const FCortexCommandResult ApplyResult = Router.Execute(TEXT("graph.apply_patch"), ApplyRequest);
	TestTrue(FString::Printf(TEXT("The apply accepts the preview hash with compile=false and allow_noop=true: %s"), *ApplyResult.ErrorMessage), ApplyResult.bSuccess);

	// A wrong hash is still refused, and the refusal names the parameter.
	const TSharedPtr<FJsonObject> StaleRequest = Issue343PatchRequest(Fixture.Blueprint, Fixture.Graph, PatchId, false, false, true);
	StaleRequest->SetStringField(TEXT("expected_validation_hash"), TEXT("0000000000000000000000000000000000000000000000000000000000000000"));
	const FCortexCommandResult StaleResult = Router.Execute(TEXT("graph.apply_patch"), StaleRequest);
	TestFalse(TEXT("A wrong validation hash is refused"), StaleResult.bSuccess);
	TestEqual(TEXT("The refusal is STALE_PRECONDITION"), StaleResult.ErrorCode, FString(CortexErrorCodes::StalePrecondition));
	TestTrue(TEXT("The refusal names expected_validation_hash"), StaleResult.ErrorMessage.Contains(TEXT("expected_validation_hash")));

	Issue343Cleanup(Fixture);
	return true;
}

// ============================================================================
// add_node accepts owner_class together with an agreeing combined selector, and
// names both parameters when they disagree.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue343AddNodeSelectorTest,
	"Cortex.Graph.Issue343.AddNode.SelectorForms",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue343AddNodeSelectorTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue343Test;

	FIssue343Fixture Fixture;
	if (!Issue343CreateFixture(*this, TEXT("BP_Issue343Selector"), Fixture))
	{
		Issue343Cleanup(Fixture);
		return false;
	}
	FCortexCommandRouter Router = Issue343MakeGraphRouter();

	TSharedPtr<FJsonObject> AgreeingParams = MakeShared<FJsonObject>();
	AgreeingParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	AgreeingParams->SetStringField(TEXT("owner_class"), TEXT("/Script/Engine.KismetSystemLibrary"));
	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	AddParams->SetStringField(TEXT("node_class"), TEXT("K2Node_CallFunction"));
	AddParams->SetObjectField(TEXT("params"), AgreeingParams);
	const FCortexCommandResult Agreeing = Router.Execute(TEXT("graph.add_node"), AddParams);
	TestTrue(FString::Printf(TEXT("owner_class + agreeing combined selector adds the node: %s"), *Agreeing.ErrorMessage), Agreeing.bSuccess);

	// Equivalent spellings of the same owner class are not a conflict; the node resolves the property.
	TSharedPtr<FJsonObject> VariableParams = MakeShared<FJsonObject>();
	VariableParams->SetStringField(TEXT("variable_name"), TEXT("Tags"));
	VariableParams->SetStringField(TEXT("owner_class"), TEXT("/Script/Engine.Actor"));
	VariableParams->SetStringField(TEXT("variable_class"), TEXT("Actor"));
	TSharedPtr<FJsonObject> VariableAddParams = MakeShared<FJsonObject>();
	VariableAddParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	VariableAddParams->SetStringField(TEXT("node_class"), TEXT("K2Node_VariableGet"));
	VariableAddParams->SetObjectField(TEXT("params"), VariableParams);
	const FCortexCommandResult VariableResult = Router.Execute(TEXT("graph.add_node"), VariableAddParams);
	TestTrue(FString::Printf(TEXT("owner_class + an equivalent variable_class is not a conflict: %s"), *VariableResult.ErrorMessage), VariableResult.bSuccess);

	// A malformed combined selector names the field that must change.
	TSharedPtr<FJsonObject> MalformedParams = MakeShared<FJsonObject>();
	MalformedParams->SetStringField(TEXT("function_name"), TEXT("Foo.Bar.Baz"));
	TSharedPtr<FJsonObject> MalformedAddParams = MakeShared<FJsonObject>();
	MalformedAddParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	MalformedAddParams->SetStringField(TEXT("node_class"), TEXT("K2Node_CallFunction"));
	MalformedAddParams->SetObjectField(TEXT("params"), MalformedParams);
	const FCortexCommandResult Malformed = Router.Execute(TEXT("graph.add_node"), MalformedAddParams);
	TestFalse(TEXT("A malformed combined selector is refused"), Malformed.bSuccess);
	TestTrue(TEXT("The malformed-selector refusal names function_name"), Malformed.ErrorMessage.Contains(TEXT("function_name")));

	// A selector whose owner differs from owner_class is still refused, and the refusal names both
	// fields so the caller knows which one to change.
	TSharedPtr<FJsonObject> DisagreeingParams = MakeShared<FJsonObject>();
	DisagreeingParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	DisagreeingParams->SetStringField(TEXT("owner_class"), TEXT("/Script/Engine.Actor"));
	TSharedPtr<FJsonObject> RefusedParams = MakeShared<FJsonObject>();
	RefusedParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	RefusedParams->SetStringField(TEXT("node_class"), TEXT("K2Node_CallFunction"));
	RefusedParams->SetObjectField(TEXT("params"), DisagreeingParams);
	const FCortexCommandResult Disagreeing = Router.Execute(TEXT("graph.add_node"), RefusedParams);
	TestFalse(TEXT("A disagreeing owner_class is refused"), Disagreeing.bSuccess);
	TestTrue(TEXT("The refusal names owner_class"), Disagreeing.ErrorMessage.Contains(TEXT("owner_class")));
	TestTrue(TEXT("The refusal names function_name"), Disagreeing.ErrorMessage.Contains(TEXT("function_name")));

	// An unresolvable owner keeps its own class not-found error instead of being reported as a conflict.
	TSharedPtr<FJsonObject> MissingOwnerParams = MakeShared<FJsonObject>();
	MissingOwnerParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	MissingOwnerParams->SetStringField(TEXT("owner_class"), TEXT("NoSuchIssue343Class"));
	TSharedPtr<FJsonObject> MissingOwnerAddParams = MakeShared<FJsonObject>();
	MissingOwnerAddParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	MissingOwnerAddParams->SetStringField(TEXT("node_class"), TEXT("K2Node_CallFunction"));
	MissingOwnerAddParams->SetObjectField(TEXT("params"), MissingOwnerParams);
	const FCortexCommandResult MissingOwner = Router.Execute(TEXT("graph.add_node"), MissingOwnerAddParams);
	TestFalse(TEXT("An unresolvable owner_class is refused"), MissingOwner.bSuccess);
	TestFalse(TEXT("The unresolvable-owner refusal is not reported as a conflict"), MissingOwner.ErrorMessage.Contains(TEXT("Conflicting")));
	TestTrue(TEXT("The refusal names the unknown class"), MissingOwner.ErrorMessage.Contains(TEXT("NoSuchIssue343Class")));

	Issue343Cleanup(Fixture);
	return true;
}

// ============================================================================
// get_subgraph detail=summary: nodes without pins, edges as the lean topology.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue343SubgraphSummaryTest,
	"Cortex.Graph.Issue343.GetSubgraph.Summary",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue343SubgraphSummaryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue343Test;

	FIssue343Fixture Fixture;
	if (!Issue343CreateFixture(*this, TEXT("BP_Issue343Summary"), Fixture))
	{
		Issue343Cleanup(Fixture);
		return false;
	}
	UK2Node_CallFunction* First = Issue343AddPrint(Fixture.Graph, 0, 0);
	UK2Node_CallFunction* Second = Issue343AddPrint(Fixture.Graph, 400, 0);
	First->FindPinChecked(UEdGraphSchema_K2::PN_Then, EGPD_Output)
		->MakeLinkTo(Second->FindPinChecked(UEdGraphSchema_K2::PN_Execute, EGPD_Input));

	FCortexCommandRouter Router = Issue343MakeGraphRouter();

	TSharedPtr<FJsonObject> SummaryParams = MakeShared<FJsonObject>();
	SummaryParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	SummaryParams->SetStringField(TEXT("graph_name"), TEXT("EventGraph"));
	SummaryParams->SetStringField(TEXT("detail"), TEXT("summary"));
	const FCortexCommandResult Summary = Router.Execute(TEXT("graph.get_subgraph"), SummaryParams);
	if (!TestTrue(FString::Printf(TEXT("detail=summary succeeds: %s"), *Summary.ErrorMessage), Summary.bSuccess))
	{
		Issue343Cleanup(Fixture);
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
	TestTrue(TEXT("summary carries nodes"), Summary.Data.IsValid() && Summary.Data->TryGetArrayField(TEXT("nodes"), Nodes) && Nodes != nullptr);
	if (Nodes != nullptr)
	{
		TestEqual(TEXT("summary returns every node"), Nodes->Num(), Fixture.Graph->Nodes.Num());
		for (const TSharedPtr<FJsonValue>& Value : *Nodes)
		{
			const TSharedPtr<FJsonObject> NodeObject = Value.IsValid() ? Value->AsObject() : nullptr;
			TestFalse(TEXT("summary nodes carry no pins array"), NodeObject.IsValid() && NodeObject->HasField(TEXT("pins")));
		}
	}
	const TArray<TSharedPtr<FJsonValue>>* Edges = nullptr;
	TestTrue(TEXT("summary includes edges by default"), Summary.Data.IsValid() && Summary.Data->TryGetArrayField(TEXT("edges"), Edges) && Edges != nullptr);
	if (Edges != nullptr)
	{
		TestEqual(TEXT("summary reports the one link"), Edges->Num(), 1);
	}
	FString Detail;
	TestTrue(TEXT("summary echoes detail"), Summary.Data.IsValid() && Summary.Data->TryGetStringField(TEXT("detail"), Detail));
	TestEqual(TEXT("detail is summary"), Detail, FString(TEXT("summary")));

	TSharedPtr<FJsonObject> NoEdgesParams = MakeShared<FJsonObject>(*SummaryParams);
	NoEdgesParams->SetBoolField(TEXT("include_edges"), false);
	const FCortexCommandResult NoEdges = Router.Execute(TEXT("graph.get_subgraph"), NoEdgesParams);
	TestTrue(TEXT("summary with include_edges=false succeeds"), NoEdges.bSuccess);
	TestFalse(TEXT("include_edges=false suppresses the edges array"), NoEdges.Data.IsValid() && NoEdges.Data->HasField(TEXT("edges")));

	TSharedPtr<FJsonObject> FullParams = MakeShared<FJsonObject>(*SummaryParams);
	FullParams->SetStringField(TEXT("detail"), TEXT("full"));
	const FCortexCommandResult Full = Router.Execute(TEXT("graph.get_subgraph"), FullParams);
	TestTrue(TEXT("detail=full succeeds"), Full.bSuccess);
	const TArray<TSharedPtr<FJsonValue>>* FullNodes = nullptr;
	TestTrue(TEXT("full carries nodes"), Full.Data.IsValid() && Full.Data->TryGetArrayField(TEXT("nodes"), FullNodes) && FullNodes != nullptr);
	if (FullNodes != nullptr && FullNodes->Num() > 0 && (*FullNodes)[0].IsValid())
	{
		const TSharedPtr<FJsonObject> FirstFullNode = (*FullNodes)[0]->AsObject();
		TestTrue(TEXT("full nodes keep their pins"), FirstFullNode.IsValid() && FirstFullNode->HasField(TEXT("pins")));
	}

	TSharedPtr<FJsonObject> BadDetailParams = MakeShared<FJsonObject>(*SummaryParams);
	BadDetailParams->SetStringField(TEXT("detail"), TEXT("everything"));
	const FCortexCommandResult BadDetail = Router.Execute(TEXT("graph.get_subgraph"), BadDetailParams);
	TestFalse(TEXT("An unknown detail is refused"), BadDetail.bSuccess);
	TestTrue(TEXT("The refusal names detail"), BadDetail.ErrorMessage.Contains(TEXT("detail")));
	TestTrue(TEXT("The refusal names the accepted values"), BadDetail.ErrorMessage.Contains(TEXT("summary")) && BadDetail.ErrorMessage.Contains(TEXT("full")));

	Issue343Cleanup(Fixture);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
