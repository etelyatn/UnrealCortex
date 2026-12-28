#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"

#include "CortexCommandRouter.h"
#include "CortexGraphCommandHandler.h"
#include "Operations/CortexGraphPatchPlacement.h"
#include "Operations/CortexGraphPatchState.h"
#include "CortexGraphTestContentRoot.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameMode.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CallParentFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_IfThenElse.h"
#include "K2Node_VariableGet.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "NodeFactory.h"
#include "SGraphNode.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

/**
 * Issue 315: apply_patch placement of patch-created nodes and incremental auto_layout targets.
 *
 * Every case drives the real router route. Established nodes are arranged directly in the fixture
 * graph (far from the origin where the report requires it), and the patch creates only the nodes
 * under test.
 */
namespace CortexGraphIssue315Test
{
	struct FIssue315Fixture
	{
		UPackage* Package = nullptr;
		UBlueprint* Blueprint = nullptr;
		UEdGraph* Graph = nullptr;
	};

	inline void Issue315Cleanup(FIssue315Fixture& Fixture)
	{
		if (GEditor && GEditor->Trans)
		{
			GEditor->Trans->Reset(FText::FromString(TEXT("CortexGraphIssue315Cleanup")));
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

	inline bool Issue315CreateFixture(FAutomationTestBase& Test, const TCHAR* Name, FIssue315Fixture& Out)
	{
		FString OwnedPackageName;
		Out.Package = CreateCortexGraphTestPackage(Name, OwnedPackageName);
		Out.Blueprint = FKismetEditorUtilities::CreateBlueprint(
			AActor::StaticClass(), Out.Package, FName(Name), BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		if (!Test.TestNotNull(TEXT("fixture Blueprint created"), Out.Blueprint))
		{
			return false;
		}
		Out.Graph = FBlueprintEditorUtils::FindEventGraph(Out.Blueprint);
		if (!Test.TestNotNull(TEXT("fixture event graph exists"), Out.Graph))
		{
			return false;
		}
		FEdGraphPinType BoolType;
		BoolType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
		FBlueprintEditorUtils::AddMemberVariable(Out.Blueprint, TEXT("bReady"), BoolType);
		return true;
	}

	inline UK2Node_CustomEvent* Issue315AddEvent(UEdGraph* Graph, const TCHAR* Name, const int32 X, const int32 Y)
	{
		UK2Node_CustomEvent* Event = NewObject<UK2Node_CustomEvent>(Graph);
		Event->CustomFunctionName = FName(Name);
		Event->CreateNewGuid();
		Event->AllocateDefaultPins();
		Event->NodePosX = X;
		Event->NodePosY = Y;
		Graph->AddNode(Event, true, false);
		return Event;
	}

	inline UK2Node_CallFunction* Issue315AddPrint(UEdGraph* Graph, const int32 X, const int32 Y)
	{
		UK2Node_CallFunction* Call = NewObject<UK2Node_CallFunction>(Graph);
		Call->FunctionReference.SetExternalMember(
			FName(TEXT("PrintString")), UKismetSystemLibrary::StaticClass());
		Call->CreateNewGuid();
		Call->AllocateDefaultPins();
		Call->NodePosX = X;
		Call->NodePosY = Y;
		Graph->AddNode(Call, true, false);
		return Call;
	}

	inline void Issue315Link(UEdGraphNode* From, const TCHAR* FromPin, UEdGraphNode* To, const TCHAR* ToPin)
	{
		UEdGraphPin* Output = From->FindPinChecked(FName(FromPin), EGPD_Output);
		UEdGraphPin* Input = To->FindPinChecked(FName(ToPin), EGPD_Input);
		Output->MakeLinkTo(Input);
	}

	inline FIntPoint Issue315MeasureBody(UEdGraphNode* Node)
	{
		const TSharedPtr<SGraphNode> Widget = FNodeFactory::CreateNodeWidget(Node);
		if (!Widget.IsValid())
		{
			return FIntPoint(200, 100);
		}
		Widget->SlatePrepass(1.0f);
		const FVector2D Body = Widget->GetDesiredSize();
		return FIntPoint(FMath::Max(1, FMath::CeilToInt(Body.X)), FMath::Max(1, FMath::CeilToInt(Body.Y)));
	}

	inline FIntPoint Issue315Position(UEdGraphNode* Node)
	{
		return FIntPoint(Node->NodePosX, Node->NodePosY);
	}

	inline bool Issue315Overlaps(const FIntPoint& APosition, const FIntPoint& ASize,
		const FIntPoint& BPosition, const FIntPoint& BSize)
	{
		return APosition.X < BPosition.X + BSize.X && BPosition.X < APosition.X + ASize.X
			&& APosition.Y < BPosition.Y + BSize.Y && BPosition.Y < APosition.Y + ASize.Y;
	}

	inline UEdGraphNode* Issue315FindNodeByGuid(UBlueprint* Blueprint, const FString& GuidText)
	{
		FGuid Guid;
		if (!Blueprint || !FGuid::Parse(GuidText, Guid))
		{
			return nullptr;
		}
		TArray<UEdGraph*> Graphs;
		Blueprint->GetAllGraphs(Graphs);
		for (UEdGraph* Graph : Graphs)
		{
			if (!Graph) continue;
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node && Node->NodeGuid == Guid) return Node;
			}
		}
		return nullptr;
	}

	inline UEdGraphNode* Issue315MappedNode(UBlueprint* Blueprint, const TSharedPtr<FJsonObject>& Data, const TCHAR* ClientId)
	{
		const TSharedPtr<FJsonObject>* Mappings = nullptr;
		if (!Data.IsValid() || !Data->TryGetObjectField(TEXT("node_mappings"), Mappings)
			|| !Mappings || !(*Mappings)->HasField(ClientId))
		{
			return nullptr;
		}
		return Issue315FindNodeByGuid(Blueprint, (*Mappings)->GetStringField(ClientId));
	}

	inline TSharedPtr<FJsonObject> Issue315PositionJson(const int32 X, const int32 Y)
	{
		TSharedPtr<FJsonObject> Position = MakeShared<FJsonObject>();
		Position->SetNumberField(TEXT("x"), X);
		Position->SetNumberField(TEXT("y"), Y);
		return Position;
	}

	inline TSharedPtr<FJsonObject> Issue315PlacementJson(const FString& Anchor, const TCHAR* Side,
		const TOptional<int32>& Gap = TOptional<int32>())
	{
		TSharedPtr<FJsonObject> Placement = MakeShared<FJsonObject>();
		Placement->SetStringField(TEXT("relative_to"), Anchor);
		Placement->SetStringField(TEXT("side"), Side);
		if (Gap.IsSet())
		{
			Placement->SetNumberField(TEXT("gap"), Gap.GetValue());
		}
		return Placement;
	}

	inline TSharedPtr<FJsonObject> Issue315Node(const TCHAR* ClientId, const TCHAR* NodeClass,
		const TSharedPtr<FJsonObject>& Params = nullptr)
	{
		TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
		Node->SetStringField(TEXT("client_id"), ClientId);
		Node->SetStringField(TEXT("node_class"), NodeClass);
		if (Params.IsValid())
		{
			Node->SetObjectField(TEXT("params"), Params);
		}
		return Node;
	}

	inline TSharedPtr<FJsonObject> Issue315Endpoint(const TCHAR* ClientId, const TCHAR* Pin)
	{
		TSharedPtr<FJsonObject> Endpoint = MakeShared<FJsonObject>();
		Endpoint->SetStringField(TEXT("client_id"), ClientId);
		Endpoint->SetStringField(TEXT("pin"), Pin);
		return Endpoint;
	}

	inline TSharedPtr<FJsonObject> Issue315GuidEndpoint(const FGuid& Guid, const TCHAR* Pin)
	{
		TSharedPtr<FJsonObject> Endpoint = MakeShared<FJsonObject>();
		Endpoint->SetStringField(TEXT("node_guid"), Guid.ToString());
		Endpoint->SetStringField(TEXT("pin"), Pin);
		return Endpoint;
	}

	inline TSharedPtr<FJsonObject> Issue315Edge(const TSharedPtr<FJsonObject>& From, const TSharedPtr<FJsonObject>& To)
	{
		TSharedPtr<FJsonObject> Edge = MakeShared<FJsonObject>();
		Edge->SetObjectField(TEXT("from"), From);
		Edge->SetObjectField(TEXT("to"), To);
		return Edge;
	}

	inline TSharedPtr<FJsonObject> Issue315Request(UBlueprint* Blueprint, UEdGraph* Graph, const FString& PatchId)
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
		Request->SetArrayField(TEXT("nodes"), TArray<TSharedPtr<FJsonValue>>());
		Request->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
		Request->SetBoolField(TEXT("dry_run"), true);
		Request->SetBoolField(TEXT("compile"), false);
		Request->SetBoolField(TEXT("save"), false);
		Request->SetBoolField(TEXT("allow_noop"), false);
		return Request;
	}

	inline void Issue315SetNodes(const TSharedPtr<FJsonObject>& Request, const TArray<TSharedPtr<FJsonObject>>& Nodes)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const TSharedPtr<FJsonObject>& Node : Nodes)
		{
			Values.Add(MakeShared<FJsonValueObject>(Node));
		}
		Request->SetArrayField(TEXT("nodes"), Values);
	}

	inline void Issue315SetEdges(const TCHAR* Field, const TSharedPtr<FJsonObject>& Request,
		const TArray<TSharedPtr<FJsonObject>>& Edges)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const TSharedPtr<FJsonObject>& Edge : Edges)
		{
			Values.Add(MakeShared<FJsonValueObject>(Edge));
		}
		Request->SetArrayField(Field, Values);
	}

	inline FCortexCommandRouter Issue315MakeRouter()
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.1"),
			MakeShared<FCortexGraphCommandHandler>());
		return Router;
	}

	inline TSharedPtr<FJsonObject> Issue315Preview(FAutomationTestBase& Test, FCortexCommandRouter& Router,
		const TSharedPtr<FJsonObject>& Request)
	{
		const FCortexCommandResult Result = Router.Execute(TEXT("graph.apply_patch"), Request);
		Test.TestTrue(FString::Printf(TEXT("preview succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess && Result.Data.IsValid() ? Result.Data : nullptr;
	}

	/** Applies the exact previewed request after echoing its validation hash. */
	inline TSharedPtr<FJsonObject> Issue315ApplyPreviewed(FAutomationTestBase& Test, FCortexCommandRouter& Router,
		const TSharedPtr<FJsonObject>& Request, const TSharedPtr<FJsonObject>& PreviewData)
	{
		if (!PreviewData.IsValid() || !PreviewData->HasField(TEXT("validation_hash")))
		{
			Test.AddError(TEXT("preview did not publish a validation hash"));
			return nullptr;
		}
		Request->SetBoolField(TEXT("dry_run"), false);
		Request->SetStringField(TEXT("expected_validation_hash"), PreviewData->GetStringField(TEXT("validation_hash")));
		const FCortexCommandResult Result = Router.Execute(TEXT("graph.apply_patch"), Request);
		Test.TestTrue(FString::Printf(TEXT("apply succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess && Result.Data.IsValid() ? Result.Data : nullptr;
	}

	inline bool Issue315TryGetPosition(const TSharedPtr<FJsonObject>& Data, const TCHAR* ClientId, FIntPoint& Out)
	{
		const TSharedPtr<FJsonObject>* Positions = nullptr;
		const TSharedPtr<FJsonObject>* Position = nullptr;
		if (!Data.IsValid() || !Data->TryGetObjectField(TEXT("node_positions"), Positions) || !Positions
			|| !(*Positions)->TryGetObjectField(ClientId, Position) || !Position)
		{
			return false;
		}
		Out.X = static_cast<int32>((*Position)->GetIntegerField(TEXT("x")));
		Out.Y = static_cast<int32>((*Position)->GetIntegerField(TEXT("y")));
		return true;
	}

	inline bool Issue315HasLayoutShift(const TSharedPtr<FJsonObject>& Data, const FGuid& NodeGuid, FIntPoint& OutTo)
	{
		const TSharedPtr<FJsonObject>* Layout = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Shifted = nullptr;
		if (!Data.IsValid() || !Data->TryGetObjectField(TEXT("layout"), Layout) || !Layout
			|| !(*Layout)->TryGetArrayField(TEXT("shifted_nodes"), Shifted) || !Shifted)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Shifted)
		{
			const TSharedPtr<FJsonObject> Shift = Value.IsValid() ? Value->AsObject() : nullptr;
			const TSharedPtr<FJsonObject>* To = nullptr;
			FString GuidText;
			FGuid ShiftGuid;
			if (!Shift.IsValid() || !Shift->TryGetStringField(TEXT("node_guid"), GuidText)
				|| !FGuid::Parse(GuidText, ShiftGuid) || ShiftGuid != NodeGuid
				|| !Shift->TryGetObjectField(TEXT("to"), To) || !To)
			{
				continue;
			}
			OutTo.X = static_cast<int32>((*To)->GetIntegerField(TEXT("x")));
			OutTo.Y = static_cast<int32>((*To)->GetIntegerField(TEXT("y")));
			return true;
		}
		return false;
	}

	inline bool Issue315HasDiagnostic(const TSharedPtr<FJsonObject>& Data, const TCHAR* Needle)
	{
		const TArray<TSharedPtr<FJsonValue>>* Diagnostics = nullptr;
		if (!Data.IsValid() || !Data->TryGetArrayField(TEXT("diagnostics"), Diagnostics) || !Diagnostics)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Diagnostics)
		{
			if (Value.IsValid() && Value->AsString().Contains(Needle)) return true;
		}
		return false;
	}

	inline UEdGraph* Issue315MakePlanningGraph(UBlueprint* Outer)
	{
		UEdGraph* Graph = NewObject<UEdGraph>(Outer, NAME_None, RF_Transient);
		Graph->Schema = UEdGraphSchema_K2::StaticClass();
		return Graph;
	}

	inline UK2Node_IfThenElse* Issue315AddPlannedBranch(UEdGraph* Graph)
	{
		UK2Node_IfThenElse* Node = NewObject<UK2Node_IfThenElse>(Graph);
		Node->CreateNewGuid();
		Node->AllocateDefaultPins();
		Graph->AddNode(Node, false, false);
		return Node;
	}

	inline UK2Node_CustomEvent* Issue315AddPlannedEvent(UEdGraph* Graph)
	{
		UK2Node_CustomEvent* Node = NewObject<UK2Node_CustomEvent>(Graph);
		Node->CustomFunctionName = TEXT("OnPlanned");
		Node->CreateNewGuid();
		Node->AllocateDefaultPins();
		Graph->AddNode(Node, false, false);
		return Node;
	}

	inline TSharedPtr<FJsonObject> Issue315EntryEndpoint(const TCHAR* Pin)
	{
		TSharedPtr<FJsonObject> Endpoint = MakeShared<FJsonObject>();
		Endpoint->SetBoolField(TEXT("entry"), true);
		Endpoint->SetStringField(TEXT("pin"), Pin);
		return Endpoint;
	}

	inline TSharedPtr<FJsonObject> Issue315ParentCallEndpoint(const TCHAR* Pin)
	{
		TSharedPtr<FJsonObject> Endpoint = MakeShared<FJsonObject>();
		Endpoint->SetBoolField(TEXT("parent_call"), true);
		Endpoint->SetStringField(TEXT("pin"), Pin);
		return Endpoint;
	}

	inline TSharedPtr<FJsonObject> Issue315ResultEndpoint(const TCHAR* Pin)
	{
		TSharedPtr<FJsonObject> Endpoint = MakeShared<FJsonObject>();
		Endpoint->SetBoolField(TEXT("result"), true);
		Endpoint->SetStringField(TEXT("pin"), Pin);
		return Endpoint;
	}

	/** Branch + pure getter inserted between an established event and an established print call. */
	inline TSharedPtr<FJsonObject> Issue315InsertionRequest(
		UBlueprint* Blueprint, UEdGraph* Graph, const FString& PatchId,
		UK2Node_CustomEvent* Event, UK2Node_CallFunction* Print)
	{
		TSharedPtr<FJsonObject> Request = Issue315Request(Blueprint, Graph, PatchId);
		TArray<TSharedPtr<FJsonObject>> Nodes;
		Nodes.Add(Issue315Node(TEXT("branch"), TEXT("IfThenElse")));
		TSharedPtr<FJsonObject> Variable = MakeShared<FJsonObject>();
		Variable->SetStringField(TEXT("variable_name"), TEXT("bReady"));
		Nodes.Add(Issue315Node(TEXT("condition"), TEXT("VariableGet"), Variable));
		Issue315SetNodes(Request, Nodes);

		TArray<TSharedPtr<FJsonObject>> Disconnects;
		Disconnects.Add(Issue315Edge(
			Issue315GuidEndpoint(Event->NodeGuid, TEXT("then")),
			Issue315GuidEndpoint(Print->NodeGuid, TEXT("execute"))));
		Issue315SetEdges(TEXT("disconnect"), Request, Disconnects);

		TArray<TSharedPtr<FJsonObject>> Connections;
		Connections.Add(Issue315Edge(
			Issue315GuidEndpoint(Event->NodeGuid, TEXT("then")),
			Issue315Endpoint(TEXT("branch"), TEXT("Execute"))));
		Connections.Add(Issue315Edge(
			Issue315Endpoint(TEXT("branch"), TEXT("then")),
			Issue315GuidEndpoint(Print->NodeGuid, TEXT("execute"))));
		Connections.Add(Issue315Edge(
			Issue315Endpoint(TEXT("condition"), TEXT("bReady")),
			Issue315Endpoint(TEXT("branch"), TEXT("Condition"))));
		Issue315SetEdges(TEXT("connections"), Request, Connections);
		return Request;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue315InsertionTest,
	"Cortex.Graph.Issue315.Placement.Insertion",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue315InsertionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue315Test;

	FIssue315Fixture Fixture;
	if (!Issue315CreateFixture(*this, TEXT("BP_Issue315Insertion"), Fixture)) { Issue315Cleanup(Fixture); return false; }
	UK2Node_CustomEvent* Event = Issue315AddEvent(Fixture.Graph, TEXT("OnInsertion"), 0, 6900);
	UK2Node_CallFunction* Print = Issue315AddPrint(Fixture.Graph, 1700, 6900);
	Issue315Link(Event, TEXT("then"), Print, TEXT("execute"));

	FCortexCommandRouter Router = Issue315MakeRouter();
	const TSharedPtr<FJsonObject> Request = Issue315InsertionRequest(
		Fixture.Blueprint, Fixture.Graph, FGuid::NewGuid().ToString(), Event, Print);
	const TSharedPtr<FJsonObject> Preview = Issue315Preview(*this, Router, Request);
	if (!Preview.IsValid()) { Issue315Cleanup(Fixture); return false; }

	FIntPoint PlannedBranch;
	FIntPoint PlannedCondition;
	if (!TestTrue(TEXT("preview reports the branch position"), Issue315TryGetPosition(Preview, TEXT("branch"), PlannedBranch))
		|| !TestTrue(TEXT("preview reports the getter position"), Issue315TryGetPosition(Preview, TEXT("condition"), PlannedCondition)))
	{
		Issue315Cleanup(Fixture);
		return false;
	}

	const TSharedPtr<FJsonObject> Applied = Issue315ApplyPreviewed(*this, Router, Request, Preview);
	if (!Applied.IsValid()) { Issue315Cleanup(Fixture); return false; }

	UEdGraphNode* Branch = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("branch"));
	UEdGraphNode* Condition = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("condition"));
	if (!TestNotNull(TEXT("the branch exists"), Branch) || !TestNotNull(TEXT("the getter exists"), Condition))
	{
		Issue315Cleanup(Fixture);
		return false;
	}

	const FIntPoint EventPosition = Issue315Position(Event);
	const FIntPoint EventSize = Issue315MeasureBody(Event);
	const FIntPoint PrintPosition = Issue315Position(Print);
	const FIntPoint BranchPosition = Issue315Position(Branch);
	const FIntPoint BranchSize = Issue315MeasureBody(Branch);
	const FIntPoint ConditionPosition = Issue315Position(Condition);
	const FIntPoint ConditionSize = Issue315MeasureBody(Condition);

	TestTrue(TEXT("the branch lands between the linked nodes horizontally"),
		BranchPosition.X > EventPosition.X + EventSize.X && BranchPosition.X + BranchSize.X <= PrintPosition.X);
	TestEqual(TEXT("the branch is top-aligned with its predecessor"), BranchPosition.Y, EventPosition.Y);
	TestTrue(TEXT("the getter lands left of the branch"), ConditionPosition.X + ConditionSize.X <= BranchPosition.X);
	TestTrue(TEXT("the getter starts at or below the branch's top edge"), ConditionPosition.Y >= BranchPosition.Y);
	TestTrue(TEXT("the getter stays near the branch"),
		ConditionPosition.Y <= BranchPosition.Y + BranchSize.Y + ConditionSize.Y + 80);
	TestTrue(TEXT("the getter does not overlap the branch"),
		!Issue315Overlaps(ConditionPosition, ConditionSize, BranchPosition, BranchSize));
	TestTrue(TEXT("the branch does not overlap the established predecessor"),
		!Issue315Overlaps(BranchPosition, BranchSize, EventPosition, EventSize));
	TestTrue(TEXT("the branch does not overlap the established successor"),
		!Issue315Overlaps(BranchPosition, BranchSize, PrintPosition, Issue315MeasureBody(Print)));
	TestTrue(TEXT("the preview and apply agree on the branch position"), PlannedBranch == BranchPosition);
	TestTrue(TEXT("the preview and apply agree on the getter position"), PlannedCondition == ConditionPosition);

	FIntPoint ReportedBranch;
	FIntPoint ReportedCondition;
	TestTrue(TEXT("the apply result reports the branch position"),
		Issue315TryGetPosition(Applied, TEXT("branch"), ReportedBranch));
	TestTrue(TEXT("the apply result reports the getter position"),
		Issue315TryGetPosition(Applied, TEXT("condition"), ReportedCondition));
	TestTrue(TEXT("the reported branch position is the live position"), ReportedBranch == BranchPosition);
	TestTrue(TEXT("the reported getter position is the live position"), ReportedCondition == ConditionPosition);

	// Read back through the public read command: the planned coordinates are the graph state.
	TSharedPtr<FJsonObject> ReadParams = MakeShared<FJsonObject>();
	ReadParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	ReadParams->SetStringField(TEXT("node_id"), Branch->GetName());
	ReadParams->SetBoolField(TEXT("compact"), false);
	const FCortexCommandResult Read = Router.Execute(TEXT("graph.get_subgraph"), ReadParams);
	TestTrue(TEXT("the branch reads back"), Read.bSuccess && Read.Data.IsValid());
	if (Read.bSuccess && Read.Data.IsValid())
	{
		const TSharedPtr<FJsonObject>* ReadPosition = nullptr;
		if (TestTrue(TEXT("the read carries a position"),
			Read.Data->TryGetObjectField(TEXT("position"), ReadPosition) && ReadPosition))
		{
			TestEqual(TEXT("read x matches the live position"),
				static_cast<int32>((*ReadPosition)->GetIntegerField(TEXT("x"))), BranchPosition.X);
			TestEqual(TEXT("read y matches the live position"),
				static_cast<int32>((*ReadPosition)->GetIntegerField(TEXT("y"))), BranchPosition.Y);
		}
	}

	Issue315Cleanup(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue315TwoInsertionsTest,
	"Cortex.Graph.Issue315.Placement.TwoInsertions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue315TwoInsertionsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue315Test;

	FIssue315Fixture Fixture;
	if (!Issue315CreateFixture(*this, TEXT("BP_Issue315TwoInsertions"), Fixture)) { Issue315Cleanup(Fixture); return false; }
	UK2Node_CustomEvent* EventA = Issue315AddEvent(Fixture.Graph, TEXT("OnA"), 0, 6900);
	UK2Node_CallFunction* PrintA = Issue315AddPrint(Fixture.Graph, 1700, 6900);
	Issue315Link(EventA, TEXT("then"), PrintA, TEXT("execute"));
	UK2Node_CustomEvent* EventB = Issue315AddEvent(Fixture.Graph, TEXT("OnB"), 0, 9000);
	UK2Node_CallFunction* PrintB = Issue315AddPrint(Fixture.Graph, 1700, 9000);
	Issue315Link(EventB, TEXT("then"), PrintB, TEXT("execute"));

	TSharedPtr<FJsonObject> Request = Issue315Request(Fixture.Blueprint, Fixture.Graph, FGuid::NewGuid().ToString());
	TArray<TSharedPtr<FJsonObject>> Nodes;
	Nodes.Add(Issue315Node(TEXT("branch_a"), TEXT("IfThenElse")));
	TSharedPtr<FJsonObject> VariableA = MakeShared<FJsonObject>();
	VariableA->SetStringField(TEXT("variable_name"), TEXT("bReady"));
	Nodes.Add(Issue315Node(TEXT("get_a"), TEXT("VariableGet"), VariableA));
	Nodes.Add(Issue315Node(TEXT("branch_b"), TEXT("IfThenElse")));
	TSharedPtr<FJsonObject> VariableB = MakeShared<FJsonObject>();
	VariableB->SetStringField(TEXT("variable_name"), TEXT("bReady"));
	Nodes.Add(Issue315Node(TEXT("get_b"), TEXT("VariableGet"), VariableB));
	Issue315SetNodes(Request, Nodes);

	TArray<TSharedPtr<FJsonObject>> Disconnects;
	Disconnects.Add(Issue315Edge(Issue315GuidEndpoint(EventA->NodeGuid, TEXT("then")),
		Issue315GuidEndpoint(PrintA->NodeGuid, TEXT("execute"))));
	Disconnects.Add(Issue315Edge(Issue315GuidEndpoint(EventB->NodeGuid, TEXT("then")),
		Issue315GuidEndpoint(PrintB->NodeGuid, TEXT("execute"))));
	Issue315SetEdges(TEXT("disconnect"), Request, Disconnects);

	TArray<TSharedPtr<FJsonObject>> Connections;
	auto AddChain = [&Connections](const FGuid& EventGuid, const TCHAR* BranchId, const TCHAR* GetterId, const FGuid& PrintGuid)
	{
		Connections.Add(Issue315Edge(Issue315GuidEndpoint(EventGuid, TEXT("then")),
			Issue315Endpoint(BranchId, TEXT("Execute"))));
		Connections.Add(Issue315Edge(Issue315Endpoint(BranchId, TEXT("then")),
			Issue315GuidEndpoint(PrintGuid, TEXT("execute"))));
		Connections.Add(Issue315Edge(Issue315Endpoint(GetterId, TEXT("bReady")),
			Issue315Endpoint(BranchId, TEXT("Condition"))));
	};
	AddChain(EventA->NodeGuid, TEXT("branch_a"), TEXT("get_a"), PrintA->NodeGuid);
	AddChain(EventB->NodeGuid, TEXT("branch_b"), TEXT("get_b"), PrintB->NodeGuid);
	Issue315SetEdges(TEXT("connections"), Request, Connections);

	FCortexCommandRouter Router = Issue315MakeRouter();
	const TSharedPtr<FJsonObject> Preview = Issue315Preview(*this, Router, Request);
	if (!Preview.IsValid()) { Issue315Cleanup(Fixture); return false; }
	const TSharedPtr<FJsonObject> Applied = Issue315ApplyPreviewed(*this, Router, Request, Preview);
	if (!Applied.IsValid()) { Issue315Cleanup(Fixture); return false; }

	struct FPlaced
	{
		const TCHAR* ClientId;
		UEdGraphNode* Node;
		FIntPoint Position;
		FIntPoint Size;
	};
	TArray<FPlaced> Placed;
	for (const TCHAR* ClientId : { TEXT("branch_a"), TEXT("get_a"), TEXT("branch_b"), TEXT("get_b") })
	{
		UEdGraphNode* Node = Issue315MappedNode(Fixture.Blueprint, Applied, ClientId);
		if (!TestNotNull(FString::Printf(TEXT("%s exists"), ClientId), Node)) continue;
		Placed.Add({ ClientId, Node, Issue315Position(Node), Issue315MeasureBody(Node) });
	}
	for (int32 Left = 0; Left < Placed.Num(); ++Left)
	{
		TestFalse(FString::Printf(TEXT("%s was positioned away from the origin"), Placed[Left].ClientId),
			Placed[Left].Position == FIntPoint::ZeroValue);
		for (int32 Right = Left + 1; Right < Placed.Num(); ++Right)
		{
			TestFalse(FString::Printf(TEXT("%s and %s do not share a position"),
				Placed[Left].ClientId, Placed[Right].ClientId),
				Placed[Left].Position == Placed[Right].Position);
			TestFalse(FString::Printf(TEXT("%s and %s do not overlap"),
				Placed[Left].ClientId, Placed[Right].ClientId),
				Issue315Overlaps(Placed[Left].Position, Placed[Left].Size,
					Placed[Right].Position, Placed[Right].Size));
		}
	}
	const FIntPoint EventAPosition = Issue315Position(EventA);
	const FIntPoint EventASize = Issue315MeasureBody(EventA);
	const FIntPoint EventBPosition = Issue315Position(EventB);
	const FIntPoint EventBSize = Issue315MeasureBody(EventB);
	for (const FPlaced& Entry : Placed)
	{
		const bool bOverlapsEstablished =
			Issue315Overlaps(Entry.Position, Entry.Size, EventAPosition, EventASize)
			|| Issue315Overlaps(Entry.Position, Entry.Size, EventBPosition, EventBSize)
			|| Issue315Overlaps(Entry.Position, Entry.Size, Issue315Position(PrintA), Issue315MeasureBody(PrintA))
			|| Issue315Overlaps(Entry.Position, Entry.Size, Issue315Position(PrintB), Issue315MeasureBody(PrintB));
		TestFalse(FString::Printf(TEXT("%s does not overlap an established body"), Entry.ClientId),
			bOverlapsEstablished);
	}
	UEdGraphNode* BranchA = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("branch_a"));
	UEdGraphNode* BranchB = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("branch_b"));
	UEdGraphNode* GetA = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("get_a"));
	UEdGraphNode* GetB = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("get_b"));
	if (BranchA && BranchB && GetA && GetB)
	{
		TestEqual(TEXT("branch_a is top-aligned with event A"), BranchA->NodePosY, EventA->NodePosY);
		TestEqual(TEXT("branch_b is top-aligned with event B"), BranchB->NodePosY, EventB->NodePosY);
		TestTrue(TEXT("get_a is left of branch_a"),
			GetA->NodePosX + Issue315MeasureBody(GetA).X <= BranchA->NodePosX);
		TestTrue(TEXT("get_b is left of branch_b"),
			GetB->NodePosX + Issue315MeasureBody(GetB).X <= BranchB->NodePosX);
	}

	Issue315Cleanup(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue315MakeRoomTest,
	"Cortex.Graph.Issue315.Placement.MakeRoom",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue315MakeRoomTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue315Test;

	FIssue315Fixture Fixture;
	if (!Issue315CreateFixture(*this, TEXT("BP_Issue315MakeRoom"), Fixture)) { Issue315Cleanup(Fixture); return false; }
	UK2Node_CustomEvent* Event = Issue315AddEvent(Fixture.Graph, TEXT("OnMakeRoom"), 0, 0);
	UK2Node_CallFunction* Print = Issue315AddPrint(Fixture.Graph, 350, 0);
	Issue315Link(Event, TEXT("then"), Print, TEXT("execute"));

	FCortexCommandRouter Router = Issue315MakeRouter();
	TSharedPtr<FJsonObject> Request = Issue315InsertionRequest(
		Fixture.Blueprint, Fixture.Graph, FGuid::NewGuid().ToString(), Event, Print);
	TSharedPtr<FJsonObject> LayoutOptions = MakeShared<FJsonObject>();
	LayoutOptions->SetBoolField(TEXT("make_room"), true);
	Request->SetObjectField(TEXT("layout"), LayoutOptions);

	const TSharedPtr<FJsonObject> Preview = Issue315Preview(*this, Router, Request);
	if (!Preview.IsValid()) { Issue315Cleanup(Fixture); return false; }
	FIntPoint ShiftedPrint;
	if (!TestTrue(TEXT("the preview lists the established successor as shifted"),
		Issue315HasLayoutShift(Preview, Print->NodeGuid, ShiftedPrint)))
	{
		Issue315Cleanup(Fixture);
		return false;
	}
	TestTrue(TEXT("make-room shifts the successor right"), ShiftedPrint.X > 350);
	TestEqual(TEXT("make-room shifts only horizontally"), ShiftedPrint.Y, 0);
	FIntPoint PlannedBranch;
	TestTrue(TEXT("the preview reports the branch position"),
		Issue315TryGetPosition(Preview, TEXT("branch"), PlannedBranch));

	const TSharedPtr<FJsonObject> Applied = Issue315ApplyPreviewed(*this, Router, Request, Preview);
	if (!Applied.IsValid()) { Issue315Cleanup(Fixture); return false; }
	TestTrue(TEXT("the established successor moved to the previewed position"),
		Issue315Position(Print) == ShiftedPrint);
	UEdGraphNode* Branch = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("branch"));
	if (TestNotNull(TEXT("the branch exists"), Branch))
	{
		const FIntPoint EventPosition = Issue315Position(Event);
		const FIntPoint EventSize = Issue315MeasureBody(Event);
		const FIntPoint BranchPosition = Issue315Position(Branch);
		const FIntPoint BranchSize = Issue315MeasureBody(Branch);
		TestTrue(TEXT("the branch lands between the predecessor and the shifted successor"),
			BranchPosition.X > EventPosition.X + EventSize.X
				&& BranchPosition.X + BranchSize.X <= Issue315Position(Print).X);
		TestFalse(TEXT("the branch does not overlap the shifted successor"),
			Issue315Overlaps(BranchPosition, BranchSize, Issue315Position(Print), Issue315MeasureBody(Print)));
	}

	// Control: without make_room the established successor never moves.
	FIssue315Fixture ControlFixture;
	if (!Issue315CreateFixture(*this, TEXT("BP_Issue315NoMakeRoom"), ControlFixture)) { Issue315Cleanup(ControlFixture); return false; }
	UK2Node_CustomEvent* ControlEvent = Issue315AddEvent(ControlFixture.Graph, TEXT("OnControl"), 0, 0);
	UK2Node_CallFunction* ControlPrint = Issue315AddPrint(ControlFixture.Graph, 350, 0);
	Issue315Link(ControlEvent, TEXT("then"), ControlPrint, TEXT("execute"));
	TSharedPtr<FJsonObject> ControlRequest = Issue315InsertionRequest(
		ControlFixture.Blueprint, ControlFixture.Graph, FGuid::NewGuid().ToString(), ControlEvent, ControlPrint);
	const TSharedPtr<FJsonObject> ControlPreview = Issue315Preview(*this, Router, ControlRequest);
	FIntPoint Unused;
	TestFalse(TEXT("without make_room no node is shifted"),
		Issue315HasLayoutShift(ControlPreview, ControlPrint->NodeGuid, Unused));
	const TSharedPtr<FJsonObject> ControlApplied = Issue315ApplyPreviewed(*this, Router, ControlRequest, ControlPreview);
	TestTrue(TEXT("the no-make-room apply succeeds"), ControlApplied.IsValid());
	if (ControlApplied.IsValid())
	{
		TestEqual(TEXT("the established successor keeps its position"), ControlPrint->NodePosX, 350);
		UEdGraphNode* ControlBranch = Issue315MappedNode(ControlFixture.Blueprint, ControlApplied, TEXT("branch"));
		if (TestNotNull(TEXT("the control branch exists"), ControlBranch))
		{
			TestFalse(TEXT("the control branch still avoids the established successor"),
				Issue315Overlaps(Issue315Position(ControlBranch), Issue315MeasureBody(ControlBranch),
					Issue315Position(ControlPrint), Issue315MeasureBody(ControlPrint)));
			UEdGraphNode* ControlGetter = Issue315MappedNode(ControlFixture.Blueprint, ControlApplied, TEXT("condition"));
			if (TestNotNull(TEXT("the control getter exists"), ControlGetter))
			{
				TestTrue(TEXT("the getter stays left of the branch's final position"),
					ControlGetter->NodePosX + Issue315MeasureBody(ControlGetter).X <= ControlBranch->NodePosX);
				TestTrue(TEXT("the getter follows the branch after its collision move"),
					FMath::Abs(ControlGetter->NodePosY - ControlBranch->NodePosY)
						<= Issue315MeasureBody(ControlGetter).Y + 80);
			}
		}
	}

	Issue315Cleanup(ControlFixture);
	Issue315Cleanup(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue315AutoLayoutNodeIdsTest,
	"Cortex.Graph.Issue315.Layout.NodeIdsPreserveOrigin",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue315AutoLayoutNodeIdsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue315Test;

	FIssue315Fixture Fixture;
	if (!Issue315CreateFixture(*this, TEXT("BP_Issue315LayoutNodeIds"), Fixture)) { Issue315Cleanup(Fixture); return false; }
	UK2Node_CustomEvent* OriginEvent = Issue315AddEvent(Fixture.Graph, TEXT("OnOrigin"), 0, 0);
	UK2Node_IfThenElse* NewBranch = NewObject<UK2Node_IfThenElse>(Fixture.Graph);
	NewBranch->CreateNewGuid();
	NewBranch->AllocateDefaultPins();
	NewBranch->NodePosX = 0;
	NewBranch->NodePosY = 0;
	Fixture.Graph->AddNode(NewBranch, true, false);
	Issue315Link(OriginEvent, TEXT("then"), NewBranch, TEXT("Execute"));

	FCortexCommandRouter Router = Issue315MakeRouter();
	TSharedPtr<FJsonObject> LayoutParams = MakeShared<FJsonObject>();
	LayoutParams->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	LayoutParams->SetStringField(TEXT("graph_name"), Fixture.Graph->GetName());
	LayoutParams->SetStringField(TEXT("mode"), TEXT("incremental"));
	TArray<TSharedPtr<FJsonValue>> Targets;
	Targets.Add(MakeShared<FJsonValueString>(NewBranch->GetName()));
	LayoutParams->SetArrayField(TEXT("node_ids"), Targets);

	const FCortexCommandResult Layout = Router.Execute(TEXT("graph.auto_layout"), LayoutParams);
	const TSharedPtr<FJsonObject> Data = Layout.bSuccess && Layout.Data.IsValid() ? Layout.Data : nullptr;
	TestTrue(TEXT("incremental layout with a target set succeeds"), Layout.bSuccess);
	if (Data.IsValid())
	{
		TestEqual(TEXT("exactly the target node changed"), Data->GetNumberField(TEXT("changed_node_count")), 1.0);
		TestFalse(TEXT("the layout is not reported unchanged"), Data->GetBoolField(TEXT("unchanged")));
	}
	TestEqual(TEXT("the legitimate origin node keeps x"), OriginEvent->NodePosX, 0);
	TestEqual(TEXT("the legitimate origin node keeps y"), OriginEvent->NodePosY, 0);
	TestTrue(TEXT("the target node is placed right of its established predecessor"),
		NewBranch->NodePosX > OriginEvent->NodePosX + Issue315MeasureBody(OriginEvent).X);
	TestNotEqual(TEXT("the target node leaves the origin"), NewBranch->NodePosX, 0);

	// node_ids is an incremental-mode target set, and every id must resolve.
	LayoutParams->SetStringField(TEXT("mode"), TEXT("full"));
	const FCortexCommandResult FullRefused = Router.Execute(TEXT("graph.auto_layout"), LayoutParams);
	TestFalse(TEXT("node_ids with full mode is refused"), FullRefused.bSuccess);
	TestEqual(TEXT("node_ids with full mode is INVALID_FIELD"), FullRefused.ErrorCode, FString(CortexErrorCodes::InvalidField));
	LayoutParams->SetStringField(TEXT("mode"), TEXT("incremental"));

	TArray<TSharedPtr<FJsonValue>> UnknownTargets;
	UnknownTargets.Add(MakeShared<FJsonValueString>(TEXT("NoSuchNode")));
	LayoutParams->SetArrayField(TEXT("node_ids"), UnknownTargets);
	const FCortexCommandResult UnknownRefused = Router.Execute(TEXT("graph.auto_layout"), LayoutParams);
	TestFalse(TEXT("an unknown target is refused"), UnknownRefused.bSuccess);
	TestEqual(TEXT("an unknown target is NODE_NOT_FOUND"), UnknownRefused.ErrorCode, FString(CortexErrorCodes::NodeNotFound));

	Issue315Cleanup(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue315RelativePlacementTest,
	"Cortex.Graph.Issue315.Placement.RelativePlacement",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue315RelativePlacementTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue315Test;

	FIssue315Fixture Fixture;
	if (!Issue315CreateFixture(*this, TEXT("BP_Issue315RelativePlacement"), Fixture)) { Issue315Cleanup(Fixture); return false; }
	UK2Node_CustomEvent* AnchorEvent = Issue315AddEvent(Fixture.Graph, TEXT("OnAnchor"), 0, 6900);

	FCortexCommandRouter Router = Issue315MakeRouter();
	TSharedPtr<FJsonObject> Request = Issue315Request(Fixture.Blueprint, Fixture.Graph, FGuid::NewGuid().ToString());
	TSharedPtr<FJsonObject> BranchNode = Issue315Node(TEXT("branch"), TEXT("IfThenElse"));
	BranchNode->SetObjectField(TEXT("position"), Issue315PositionJson(1000, 1000));
	TSharedPtr<FJsonObject> Variable = MakeShared<FJsonObject>();
	Variable->SetStringField(TEXT("variable_name"), TEXT("bReady"));
	TSharedPtr<FJsonObject> GetterNode = Issue315Node(TEXT("getter"), TEXT("VariableGet"), Variable);
	GetterNode->SetObjectField(TEXT("placement"), Issue315PlacementJson(TEXT("branch"), TEXT("left"), TOptional<int32>(120)));
	TSharedPtr<FJsonObject> BelowNode = Issue315Node(TEXT("below"), TEXT("VariableGet"), Variable);
	BelowNode->SetObjectField(TEXT("placement"), Issue315PlacementJson(AnchorEvent->NodeGuid.ToString(), TEXT("below"), TOptional<int32>(50)));
	TArray<TSharedPtr<FJsonObject>> Nodes = { BranchNode, GetterNode, BelowNode };
	Issue315SetNodes(Request, Nodes);

	const TSharedPtr<FJsonObject> Preview = Issue315Preview(*this, Router, Request);
	if (!Preview.IsValid()) { Issue315Cleanup(Fixture); return false; }
	const TSharedPtr<FJsonObject> Applied = Issue315ApplyPreviewed(*this, Router, Request, Preview);
	if (!Applied.IsValid()) { Issue315Cleanup(Fixture); return false; }

	UEdGraphNode* Branch = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("branch"));
	UEdGraphNode* Getter = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("getter"));
	UEdGraphNode* Below = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("below"));
	if (!TestNotNull(TEXT("the branch exists"), Branch) || !TestNotNull(TEXT("the getter exists"), Getter)
		|| !TestNotNull(TEXT("the below node exists"), Below))
	{
		Issue315Cleanup(Fixture);
		return false;
	}
	TestEqual(TEXT("the explicit branch position is exact (x)"), Branch->NodePosX, 1000);
	TestEqual(TEXT("the explicit branch position is exact (y)"), Branch->NodePosY, 1000);
	TestEqual(TEXT("the getter sits left of its planned anchor by the requested gap"),
		Getter->NodePosX, 1000 - Issue315MeasureBody(Getter).X - 120);
	TestEqual(TEXT("the getter is top-aligned with its planned anchor"), Getter->NodePosY, 1000);
	TestEqual(TEXT("a placement against an existing node uses its body"), Below->NodePosY,
		AnchorEvent->NodePosY + Issue315MeasureBody(AnchorEvent).Y + 50);

	// A placement cycle is an authoring error and adds nothing.
	const int32 NodesBefore = Fixture.Graph->Nodes.Num();
	TSharedPtr<FJsonObject> Cycle = Issue315Request(Fixture.Blueprint, Fixture.Graph, FGuid::NewGuid().ToString());
	TSharedPtr<FJsonObject> CycleA = Issue315Node(TEXT("cycle_a"), TEXT("VariableGet"), Variable);
	CycleA->SetObjectField(TEXT("placement"), Issue315PlacementJson(TEXT("cycle_b"), TEXT("left"), TOptional<int32>()));
	TSharedPtr<FJsonObject> CycleB = Issue315Node(TEXT("cycle_b"), TEXT("VariableGet"), Variable);
	CycleB->SetObjectField(TEXT("placement"), Issue315PlacementJson(TEXT("cycle_a"), TEXT("left"), TOptional<int32>()));
	TArray<TSharedPtr<FJsonObject>> CycleNodes = { CycleA, CycleB };
	Issue315SetNodes(Cycle, CycleNodes);
	const FCortexCommandResult CycleResult = Router.Execute(TEXT("graph.apply_patch"), Cycle);
	TestFalse(TEXT("a placement cycle is refused"), CycleResult.bSuccess);
	TestEqual(TEXT("a placement cycle is INVALID_OPERATION"), CycleResult.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
	TestEqual(TEXT("a placement cycle adds nothing"), Fixture.Graph->Nodes.Num(), NodesBefore);

	// An unknown anchor is NODE_NOT_FOUND.
	TSharedPtr<FJsonObject> Unknown = Issue315Request(Fixture.Blueprint, Fixture.Graph, FGuid::NewGuid().ToString());
	TSharedPtr<FJsonObject> UnknownNode = Issue315Node(TEXT("unknown_anchor"), TEXT("VariableGet"), Variable);
	UnknownNode->SetObjectField(TEXT("placement"), Issue315PlacementJson(TEXT("NoSuchAnchor"), TEXT("right"), TOptional<int32>()));
	TArray<TSharedPtr<FJsonObject>> UnknownNodes = { UnknownNode };
	Issue315SetNodes(Unknown, UnknownNodes);
	const FCortexCommandResult UnknownResult = Router.Execute(TEXT("graph.apply_patch"), Unknown);
	TestFalse(TEXT("an unknown placement anchor is refused"), UnknownResult.bSuccess);
	TestEqual(TEXT("an unknown placement anchor is NODE_NOT_FOUND"), UnknownResult.ErrorCode, FString(CortexErrorCodes::NodeNotFound));

	// position and placement are mutually exclusive.
	TSharedPtr<FJsonObject> Both = Issue315Request(Fixture.Blueprint, Fixture.Graph, FGuid::NewGuid().ToString());
	TSharedPtr<FJsonObject> BothNode = Issue315Node(TEXT("both"), TEXT("IfThenElse"));
	BothNode->SetObjectField(TEXT("position"), Issue315PositionJson(0, 0));
	BothNode->SetObjectField(TEXT("placement"), Issue315PlacementJson(TEXT("branch"), TEXT("right"), TOptional<int32>()));
	TArray<TSharedPtr<FJsonObject>> BothNodes = { BothNode };
	Issue315SetNodes(Both, BothNodes);
	const FCortexCommandResult BothResult = Router.Execute(TEXT("graph.apply_patch"), Both);
	TestFalse(TEXT("position together with placement is refused"), BothResult.bSuccess);
	TestEqual(TEXT("position together with placement is INVALID_FIELD"), BothResult.ErrorCode, FString(CortexErrorCodes::InvalidField));

	Issue315Cleanup(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue315ExplicitPositionTest,
	"Cortex.Graph.Issue315.Placement.ExplicitPositionUnchanged",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue315ExplicitPositionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue315Test;

	FIssue315Fixture Fixture;
	if (!Issue315CreateFixture(*this, TEXT("BP_Issue315ExplicitPosition"), Fixture)) { Issue315Cleanup(Fixture); return false; }
	UK2Node_CustomEvent* Event = Issue315AddEvent(Fixture.Graph, TEXT("OnExplicit"), 0, 6900);

	FCortexCommandRouter Router = Issue315MakeRouter();
	TSharedPtr<FJsonObject> Request = Issue315Request(Fixture.Blueprint, Fixture.Graph, FGuid::NewGuid().ToString());
	TSharedPtr<FJsonObject> BranchNode = Issue315Node(TEXT("explicit"), TEXT("IfThenElse"));
	// Deliberately overlapping the established event: an explicit position is exact and is never adjusted.
	BranchNode->SetObjectField(TEXT("position"), Issue315PositionJson(10, 6900));
	TArray<TSharedPtr<FJsonObject>> Nodes = { BranchNode };
	Issue315SetNodes(Request, Nodes);

	const TSharedPtr<FJsonObject> Preview = Issue315Preview(*this, Router, Request);
	if (!Preview.IsValid()) { Issue315Cleanup(Fixture); return false; }
	const TSharedPtr<FJsonObject> Applied = Issue315ApplyPreviewed(*this, Router, Request, Preview);
	if (!Applied.IsValid()) { Issue315Cleanup(Fixture); return false; }

	UEdGraphNode* Branch = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("explicit"));
	if (!TestNotNull(TEXT("the explicit node exists"), Branch)) { Issue315Cleanup(Fixture); return false; }
	TestEqual(TEXT("the explicit x is exact"), Branch->NodePosX, 10);
	TestEqual(TEXT("the explicit y is exact"), Branch->NodePosY, 6900);
	FIntPoint Reported;
	TestTrue(TEXT("the result reports the explicit position"), Issue315TryGetPosition(Applied, TEXT("explicit"), Reported));
	TestTrue(TEXT("the reported explicit position is the live position"), Reported == FIntPoint(10, 6900));
	FIntPoint Shifted;
	TestFalse(TEXT("no established node is shifted without make_room"), Issue315HasLayoutShift(Applied, Event->NodeGuid, Shifted));

	Issue315Cleanup(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue315UnplacedDiagnosticTest,
	"Cortex.Graph.Issue315.Placement.UnplacedDiagnostic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue315UnplacedDiagnosticTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue315Test;

	FIssue315Fixture Fixture;
	if (!Issue315CreateFixture(*this, TEXT("BP_Issue315Unplaced"), Fixture)) { Issue315Cleanup(Fixture); return false; }

	FCortexCommandRouter Router = Issue315MakeRouter();
	TSharedPtr<FJsonObject> Request = Issue315Request(Fixture.Blueprint, Fixture.Graph, FGuid::NewGuid().ToString());
	TSharedPtr<FJsonObject> Variable = MakeShared<FJsonObject>();
	Variable->SetStringField(TEXT("variable_name"), TEXT("bReady"));
	TSharedPtr<FJsonObject> Node = Issue315Node(TEXT("lonely"), TEXT("VariableGet"), Variable);
	TArray<TSharedPtr<FJsonObject>> Nodes = { Node };
	Issue315SetNodes(Request, Nodes);

	const TSharedPtr<FJsonObject> Preview = Issue315Preview(*this, Router, Request);
	if (!Preview.IsValid()) { Issue315Cleanup(Fixture); return false; }
	TestTrue(TEXT("the preview names the unplaced node"), Issue315HasDiagnostic(Preview, TEXT("UNPLACED_NODE")));
	FIntPoint Planned;
	TestTrue(TEXT("the preview reports the sentinel position"), Issue315TryGetPosition(Preview, TEXT("lonely"), Planned));
	TestTrue(TEXT("the unplaced node stays at the origin"), Planned == FIntPoint::ZeroValue);

	const TSharedPtr<FJsonObject> Applied = Issue315ApplyPreviewed(*this, Router, Request, Preview);
	if (!Applied.IsValid()) { Issue315Cleanup(Fixture); return false; }
	TestTrue(TEXT("the apply result keeps the unplaced diagnostic"), Issue315HasDiagnostic(Applied, TEXT("UNPLACED_NODE")));
	UEdGraphNode* Live = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("lonely"));
	if (TestNotNull(TEXT("the unplaced node exists"), Live))
	{
		TestEqual(TEXT("the unplaced node keeps x"), Live->NodePosX, 0);
		TestEqual(TEXT("the unplaced node keeps y"), Live->NodePosY, 0);
	}

	Issue315Cleanup(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue315ReservedLocatorMakeRoomTest,
	"Cortex.Graph.Issue315.Placement.MakeRoomReservedLocators",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue315ReservedLocatorMakeRoomTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue315Test;

	FIssue315Fixture Fixture;
	if (!Issue315CreateFixture(*this, TEXT("BP_Issue315ReservedShift"), Fixture)) { Issue315Cleanup(Fixture); return false; }
	UK2Node_CallFunction* LiveEntry = Issue315AddPrint(Fixture.Graph, 0, 6900);
	UK2Node_CallFunction* LiveResult = Issue315AddPrint(Fixture.Graph, 350, 6900);
	Issue315Link(LiveEntry, TEXT("then"), LiveResult, TEXT("execute"));

	UEdGraph* Planning = Issue315MakePlanningGraph(Fixture.Blueprint);
	UK2Node_IfThenElse* Branch = Issue315AddPlannedBranch(Planning);
	auto MakeClone = [Planning](UK2Node_CallFunction* Live)
	{
		UK2Node_CallFunction* Clone = NewObject<UK2Node_CallFunction>(Planning);
		Clone->FunctionReference = Live->FunctionReference;
		Clone->CreateNewGuid();
		Clone->NodeGuid = Live->NodeGuid;
		Clone->NodePosX = Live->NodePosX;
		Clone->NodePosY = Live->NodePosY;
		Clone->AllocateDefaultPins();
		Planning->AddNode(Clone, false, false);
		return Clone;
	};
	UK2Node_CallFunction* EntryClone = MakeClone(LiveEntry);
	UK2Node_CallFunction* ResultClone = MakeClone(LiveResult);
	TMap<FString, UEdGraphNode*> Reserved;
	Reserved.Add(TEXT("entry"), EntryClone);
	Reserved.Add(TEXT("result"), ResultClone);

	FCortexPatchPlacementNode Node;
	Node.ClientId = TEXT("branch");
	Node.PlannedNode = Branch;
	Node.bCreated = true;
	const TArray<FCortexPatchPlacementNode> Nodes = { Node };
	const TArray<FCortexPatchPlacementEdge> Connections = {
		{ TEXT("entry"), TEXT("then"), TEXT("branch"), TEXT("execute"), true },
		{ TEXT("branch"), TEXT("then"), TEXT("result"), TEXT("execute"), true }
	};
	const TArray<FCortexPatchPlacementEdge> Disconnects = {
		{ TEXT("entry"), TEXT("then"), TEXT("result"), TEXT("execute"), true }
	};
	FCortexPatchLayoutPlan Plan;
	FCortexCommandResult Error;
	if (!TestTrue(TEXT("the reserved-locator plan succeeds"), FCortexGraphPatchPlacement::Plan(
		Fixture.Graph, Reserved, Nodes, Connections, Disconnects, true, Plan, Error)))
	{
		Issue315Cleanup(Fixture);
		return false;
	}
	TestEqual(TEXT("one established node is shifted exactly once"), Plan.Shifts.Num(), 1);
	if (Plan.Shifts.Num() == 1)
	{
		TestTrue(TEXT("the shifted node is the live successor"), Plan.Shifts[0].NodeGuid == LiveResult->NodeGuid);
		TestEqual(TEXT("the shift starts at the live position"), Plan.Shifts[0].From.X, 350);
		TestTrue(TEXT("the shift moves the successor right"), Plan.Shifts[0].To.X > 350);
	}
	const FIntPoint* BranchPosition = Plan.Positions.Find(TEXT("branch"));
	if (TestNotNull(TEXT("the branch is positioned"), BranchPosition))
	{
		TestEqual(TEXT("the branch sits after the live entry"),
			BranchPosition->X, LiveEntry->NodePosX + Issue315MeasureBody(LiveEntry).X + 80);
		TestEqual(TEXT("the branch keeps the entry row"), BranchPosition->Y, 6900);
	}

	Issue315Cleanup(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue315ExecOrderIndependenceTest,
	"Cortex.Graph.Issue315.Placement.ExecOrderIndependence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue315ExecOrderIndependenceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue315Test;

	FIssue315Fixture Fixture;
	if (!Issue315CreateFixture(*this, TEXT("BP_Issue315ExecOrder"), Fixture)) { Issue315Cleanup(Fixture); return false; }
	UK2Node_CallFunction* LiveA = Issue315AddPrint(Fixture.Graph, 0, 6900);
	UK2Node_CallFunction* LiveC = Issue315AddPrint(Fixture.Graph, 3000, 6900);
	UK2Node_CallFunction* LiveD = Issue315AddPrint(Fixture.Graph, 1200, 6900);

	UEdGraph* Planning = Issue315MakePlanningGraph(Fixture.Blueprint);
	UK2Node_IfThenElse* First = Issue315AddPlannedBranch(Planning);
	UK2Node_IfThenElse* Second = Issue315AddPlannedBranch(Planning);

	FCortexPatchPlacementNode SecondRequest;
	SecondRequest.ClientId = TEXT("second");
	SecondRequest.PlannedNode = Second;
	SecondRequest.bCreated = true;
	FCortexPatchPlacementNode FirstRequest;
	FirstRequest.ClientId = TEXT("first");
	FirstRequest.PlannedNode = First;
	FirstRequest.bCreated = true;
	// The dependent exec node is listed before its created predecessor on purpose.
	const TArray<FCortexPatchPlacementNode> Nodes = { SecondRequest, FirstRequest };
	const TArray<FCortexPatchPlacementEdge> Connections = {
		{ LiveA->NodeGuid.ToString(), TEXT("then"), TEXT("first"), TEXT("execute"), true },
		{ TEXT("first"), TEXT("then"), TEXT("second"), TEXT("execute"), true },
		// A data producer that is already placed must not pull the exec node while its exec predecessor is unresolved.
		{ LiveD->NodeGuid.ToString(), TEXT("then"), TEXT("second"), TEXT("self"), false },
		// A data-like outgoing link must not pull the exec node left while its exec predecessor is unresolved.
		{ TEXT("second"), TEXT("then"), LiveC->NodeGuid.ToString(), TEXT("self"), false }
	};
	FCortexPatchLayoutPlan Plan;
	FCortexCommandResult Error;
	if (!TestTrue(TEXT("the order-independence plan succeeds"), FCortexGraphPatchPlacement::Plan(
		Fixture.Graph, TMap<FString, UEdGraphNode*>(), Nodes, Connections,
		TArray<FCortexPatchPlacementEdge>(), false, Plan, Error)))
	{
		Issue315Cleanup(Fixture);
		return false;
	}
	const FIntPoint* FirstPosition = Plan.Positions.Find(TEXT("first"));
	const FIntPoint* SecondPosition = Plan.Positions.Find(TEXT("second"));
	if (TestNotNull(TEXT("the first node is positioned"), FirstPosition)
		&& TestNotNull(TEXT("the second node is positioned"), SecondPosition))
	{
		TestEqual(TEXT("the second node sits after the first, not left of the data consumer"),
			SecondPosition->X, FirstPosition->X + Issue315MeasureBody(First).X + 80);
		TestEqual(TEXT("the second node keeps the exec row"), SecondPosition->Y, FirstPosition->Y);
	}

	Issue315Cleanup(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue315NewEventImplementationTest,
	"Cortex.Graph.Issue315.Placement.NewEventImplementation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue315NewEventImplementationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue315Test;

	FIssue315Fixture Fixture;
	if (!Issue315CreateFixture(*this, TEXT("BP_Issue315NewEvent"), Fixture)) { Issue315Cleanup(Fixture); return false; }
	UK2Node_CallFunction* Established = Issue315AddPrint(Fixture.Graph, 400, 0);

	FCortexCommandRouter Router = Issue315MakeRouter();
	TSharedPtr<FJsonObject> Request = Issue315Request(Fixture.Blueprint, Fixture.Graph, FGuid::NewGuid().ToString());
	TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> Implementation = MakeShared<FJsonObject>();
	Implementation->SetStringField(TEXT("owner_class"), TEXT("/Script/Engine.Actor"));
	Implementation->SetStringField(TEXT("function_name"), TEXT("ReceiveDestroyed"));
	Target->SetObjectField(TEXT("implementation"), Implementation);
	Request->SetObjectField(TEXT("target"), Target);
	TSharedPtr<FJsonObject> Note = Issue315Node(TEXT("note"), TEXT("CallFunction"));
	TSharedPtr<FJsonObject> NoteParams = MakeShared<FJsonObject>();
	NoteParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	Note->SetObjectField(TEXT("params"), NoteParams);
	Issue315SetNodes(Request, { Note });
	Issue315SetEdges(TEXT("connections"), Request, {
		Issue315Edge(Issue315EntryEndpoint(TEXT("then")), Issue315Endpoint(TEXT("note"), TEXT("execute")))
	});

	const TSharedPtr<FJsonObject> Preview = Issue315Preview(*this, Router, Request);
	if (!Preview.IsValid()) { Issue315Cleanup(Fixture); return false; }
	const TSharedPtr<FJsonObject> Applied = Issue315ApplyPreviewed(*this, Router, Request, Preview);
	if (!Applied.IsValid()) { Issue315Cleanup(Fixture); return false; }
	UEdGraphNode* LiveNote = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("note"));
	if (!TestNotNull(TEXT("the new event node exists"), LiveNote)) { Issue315Cleanup(Fixture); return false; }
	const FIntPoint NotePosition = Issue315Position(LiveNote);
	const FIntPoint NoteSize = Issue315MeasureBody(LiveNote);
	for (UEdGraphNode* Other : Fixture.Graph->Nodes)
	{
		if (!Other || Other == LiveNote) continue;
		TestFalse(FString::Printf(TEXT("the new event node does not overlap %s"), *Other->GetName()),
			Issue315Overlaps(NotePosition, NoteSize, Issue315Position(Other), Issue315MeasureBody(Other)));
	}

	Issue315Cleanup(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue315NewFunctionImplementationTest,
	"Cortex.Graph.Issue315.Placement.NewFunctionImplementation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue315NewFunctionImplementationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue315Test;

	FIssue315Fixture Fixture;
	FString OwnedPackageName;
	Fixture.Package = CreateCortexGraphTestPackage(TEXT("BP_Issue315NewFunction"), OwnedPackageName);
	Fixture.Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AGameMode::StaticClass(), Fixture.Package, FName("BP_Issue315NewFunction"), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (!TestNotNull(TEXT("game mode fixture Blueprint created"), Fixture.Blueprint)) { Issue315Cleanup(Fixture); return false; }
	Fixture.Graph = FBlueprintEditorUtils::FindEventGraph(Fixture.Blueprint);
	if (!TestNotNull(TEXT("game mode event graph exists"), Fixture.Graph)) { Issue315Cleanup(Fixture); return false; }

	FCortexCommandRouter Router = Issue315MakeRouter();
	TSharedPtr<FJsonObject> Request = Issue315Request(Fixture.Blueprint, Fixture.Graph, FGuid::NewGuid().ToString());
	TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> Implementation = MakeShared<FJsonObject>();
	Implementation->SetStringField(TEXT("owner_class"), TEXT("/Script/Engine.GameMode"));
	Implementation->SetStringField(TEXT("function_name"), TEXT("ReadyToStartMatch"));
	Target->SetObjectField(TEXT("implementation"), Implementation);
	Request->SetObjectField(TEXT("target"), Target);
	TSharedPtr<FJsonObject> Note = Issue315Node(TEXT("note"), TEXT("CallFunction"));
	TSharedPtr<FJsonObject> NoteParams = MakeShared<FJsonObject>();
	NoteParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	Note->SetObjectField(TEXT("params"), NoteParams);
	Issue315SetNodes(Request, { Note });
	Issue315SetEdges(TEXT("disconnect"), Request, {
		Issue315Edge(Issue315EntryEndpoint(TEXT("then")), Issue315ResultEndpoint(TEXT("execute")))
	});
	Issue315SetEdges(TEXT("connections"), Request, {
		Issue315Edge(Issue315EntryEndpoint(TEXT("then")), Issue315Endpoint(TEXT("note"), TEXT("execute"))),
		Issue315Edge(Issue315Endpoint(TEXT("note"), TEXT("then")), Issue315ResultEndpoint(TEXT("execute")))
	});

	const TSharedPtr<FJsonObject> Preview = Issue315Preview(*this, Router, Request);
	if (!Preview.IsValid()) { Issue315Cleanup(Fixture); return false; }
	const TSharedPtr<FJsonObject> Applied = Issue315ApplyPreviewed(*this, Router, Request, Preview);
	if (!Applied.IsValid()) { Issue315Cleanup(Fixture); return false; }
	UEdGraphNode* LiveNote = Issue315MappedNode(Fixture.Blueprint, Applied, TEXT("note"));
	if (!TestNotNull(TEXT("the new function node exists"), LiveNote)) { Issue315Cleanup(Fixture); return false; }
	UEdGraph* ImplementationGraph = LiveNote->GetGraph();
	if (!TestNotNull(TEXT("the new function graph exists"), ImplementationGraph)) { Issue315Cleanup(Fixture); return false; }
	const FIntPoint NotePosition = Issue315Position(LiveNote);
	const FIntPoint NoteSize = Issue315MeasureBody(LiveNote);
	for (UEdGraphNode* Other : ImplementationGraph->Nodes)
	{
		if (!Other || Other == LiveNote) continue;
		TestFalse(FString::Printf(TEXT("the new function node does not overlap %s"), *Other->GetName()),
			Issue315Overlaps(NotePosition, NoteSize, Issue315Position(Other), Issue315MeasureBody(Other)));
	}

	Issue315Cleanup(Fixture);
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue315CreatedChainTest,
	"Cortex.Graph.Issue315.Placement.CreatedChainTerminatesAtEstablished",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue315CreatedChainTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue315Test;

	FIssue315Fixture Fixture;
	if (!Issue315CreateFixture(*this, TEXT("BP_Issue315CreatedChain"), Fixture)) { Issue315Cleanup(Fixture); return false; }
	UK2Node_CallFunction* Established = Issue315AddPrint(Fixture.Graph, 3000, 6900);

	UEdGraph* Planning = Issue315MakePlanningGraph(Fixture.Blueprint);
	UK2Node_CustomEvent* Event = Issue315AddPlannedEvent(Planning);
	UK2Node_IfThenElse* Print = Issue315AddPlannedBranch(Planning);
	FCortexPatchPlacementNode EventRequest;
	EventRequest.ClientId = TEXT("evt");
	EventRequest.PlannedNode = Event;
	EventRequest.bCreated = true;
	FCortexPatchPlacementNode PrintRequest;
	PrintRequest.ClientId = TEXT("print");
	PrintRequest.PlannedNode = Print;
	PrintRequest.bCreated = true;
	const TArray<FCortexPatchPlacementNode> Nodes = { EventRequest, PrintRequest };
	const TArray<FCortexPatchPlacementEdge> Connections = {
		{ TEXT("evt"), TEXT("then"), TEXT("print"), TEXT("execute"), true },
		{ TEXT("print"), TEXT("then"), Established->NodeGuid.ToString(), TEXT("self"), false }
	};
	FCortexPatchLayoutPlan Plan;
	FCortexCommandResult Error;
	if (!TestTrue(TEXT("the created chain plan succeeds"), FCortexGraphPatchPlacement::Plan(
		Fixture.Graph, TMap<FString, UEdGraphNode*>(), Nodes, Connections,
		TArray<FCortexPatchPlacementEdge>(), false, Plan, Error)))
	{
		Issue315Cleanup(Fixture);
		return false;
	}
	const FIntPoint* EventPosition = Plan.Positions.Find(TEXT("evt"));
	const FIntPoint* PrintPosition = Plan.Positions.Find(TEXT("print"));
	if (TestNotNull(TEXT("the created event is positioned"), EventPosition)
		&& TestNotNull(TEXT("the created print is positioned"), PrintPosition))
	{
		TestEqual(TEXT("the created event is not reported unplaced"), Plan.UnplacedClientIds.Num(), 0);
		TestTrue(TEXT("the created print lands left of the established successor"),
			PrintPosition->X + Issue315MeasureBody(Print).X + 80 <= Established->NodePosX);
		TestTrue(TEXT("the created event lands left of the created print"),
			EventPosition->X + Issue315MeasureBody(Event).X + 80 <= PrintPosition->X);
	}

	Issue315Cleanup(Fixture);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
