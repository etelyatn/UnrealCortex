#include "Misc/AutomationTest.h"

#include "CortexCommandRouter.h"
#include "CortexGraphCommandHandler.h"
#include "CortexGraphTestContentRoot.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "Kismet/KismetMathLibrary.h"
#include "Kismet/KismetStringLibrary.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/KismetEditorUtilities.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphIssue334Test
{
/**
 * EventGraph:
 *   EntryA -then-> PrintA -then-> PrintB
 *   PrintA.InString <- ConvA <- AddA            (pure chain)
 *   PrintB.InString <- ConvB <- EntryB.Value    (pure node fed by an impure event)
 *   EntryB -then-> PrintC                       (another routine)
 */
struct FFixture
{
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = nullptr;
	UEdGraph* Graph = nullptr;
	UK2Node_CustomEvent* EntryA = nullptr;
	UK2Node_CustomEvent* EntryB = nullptr;
	UK2Node_CallFunction* PrintA = nullptr;
	UK2Node_CallFunction* PrintB = nullptr;
	UK2Node_CallFunction* PrintC = nullptr;
	UK2Node_CallFunction* ConvA = nullptr;
	UK2Node_CallFunction* AddA = nullptr;
	UK2Node_CallFunction* ConvB = nullptr;
};

UK2Node_CallFunction* AddCall(UEdGraph* Graph, UClass* Owner, const TCHAR* FunctionName)
{
	UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph);
	Node->CreateNewGuid();
	Node->SetFromFunction(Owner->FindFunctionByName(FunctionName));
	Graph->AddNode(Node, false, false);
	Node->AllocateDefaultPins();
	return Node;
}

UK2Node_CustomEvent* AddEvent(UEdGraph* Graph, const TCHAR* EventName)
{
	UK2Node_CustomEvent* Node = NewObject<UK2Node_CustomEvent>(Graph);
	Node->CreateNewGuid();
	Node->CustomFunctionName = FName(EventName);
	Graph->AddNode(Node, false, false);
	Node->AllocateDefaultPins();
	return Node;
}

void Link(UEdGraphNode* From, const TCHAR* FromPin, UEdGraphNode* To, const TCHAR* ToPin)
{
	From->FindPinChecked(FName(FromPin), EGPD_Output)->MakeLinkTo(To->FindPinChecked(FName(ToPin), EGPD_Input));
}

bool Build(FFixture& F)
{
	FString OwnedPackageName;
	F.Package = CreateCortexGraphTestPackage(TEXT("BP_Issue334Expand"), OwnedPackageName);
	F.Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(), F.Package, FName(TEXT("BP_Issue334Expand")), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (!F.Blueprint || F.Blueprint->UbergraphPages.Num() == 0)
	{
		return false;
	}
	F.Graph = F.Blueprint->UbergraphPages[0];

	F.EntryA = AddEvent(F.Graph, TEXT("EntryA"));
	F.EntryB = AddEvent(F.Graph, TEXT("EntryB"));
	FEdGraphPinType IntType;
	IntType.PinCategory = UEdGraphSchema_K2::PC_Int;
	F.EntryB->CreateUserDefinedPin(TEXT("Value"), IntType, EGPD_Output);

	F.PrintA = AddCall(F.Graph, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
	F.PrintB = AddCall(F.Graph, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
	F.PrintC = AddCall(F.Graph, UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
	F.ConvA = AddCall(F.Graph, UKismetStringLibrary::StaticClass(), TEXT("Conv_IntToString"));
	F.AddA = AddCall(F.Graph, UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"));
	F.ConvB = AddCall(F.Graph, UKismetStringLibrary::StaticClass(), TEXT("Conv_IntToString"));

	Link(F.EntryA, TEXT("then"), F.PrintA, TEXT("execute"));
	Link(F.PrintA, TEXT("then"), F.PrintB, TEXT("execute"));
	Link(F.ConvA, TEXT("ReturnValue"), F.PrintA, TEXT("InString"));
	Link(F.AddA, TEXT("ReturnValue"), F.ConvA, TEXT("InInt"));
	Link(F.ConvB, TEXT("ReturnValue"), F.PrintB, TEXT("InString"));
	Link(F.EntryB, TEXT("Value"), F.ConvB, TEXT("InInt"));
	Link(F.EntryB, TEXT("then"), F.PrintC, TEXT("execute"));
	return true;
}

void Cleanup(FFixture& F)
{
	if (F.Blueprint)
	{
		F.Blueprint->ClearFlags(RF_Standalone);
		F.Blueprint->MarkAsGarbage();
	}
	if (F.Package)
	{
		F.Package->ClearFlags(RF_Standalone);
		F.Package->MarkAsGarbage();
	}
}

TSharedPtr<FJsonObject> Params(const FFixture& F, const TArray<UEdGraphNode*>& Selection, const TCHAR* Expand)
{
	TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
	P->SetStringField(TEXT("asset_path"), F.Blueprint->GetPathName());
	TArray<TSharedPtr<FJsonValue>> Ids;
	for (const UEdGraphNode* Node : Selection)
	{
		Ids.Add(MakeShared<FJsonValueString>(Node->GetName()));
	}
	if (Ids.Num() > 0)
	{
		P->SetArrayField(TEXT("node_ids"), Ids);
	}
	if (Expand)
	{
		P->SetStringField(TEXT("expand"), Expand);
	}
	return P;
}

/** node_id -> node object of a get_subgraph response, in response order. */
TArray<TSharedPtr<FJsonObject>> Nodes(const FCortexCommandResult& Result)
{
	TArray<TSharedPtr<FJsonObject>> Out;
	const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
	if (Result.Data.IsValid() && Result.Data->TryGetArrayField(TEXT("nodes"), Array) && Array)
	{
		for (const TSharedPtr<FJsonValue>& Value : *Array)
		{
			Out.Add(Value->AsObject());
		}
	}
	return Out;
}

TSharedPtr<FJsonObject> FindNode(const TArray<TSharedPtr<FJsonObject>>& Nodes, const UEdGraphNode* Node)
{
	for (const TSharedPtr<FJsonObject>& Obj : Nodes)
	{
		if (Obj.IsValid() && Obj->GetStringField(TEXT("node_id")) == Node->GetName())
		{
			return Obj;
		}
	}
	return nullptr;
}

TSet<FString> Ids(const TArray<TSharedPtr<FJsonObject>>& Nodes)
{
	TSet<FString> Out;
	for (const TSharedPtr<FJsonObject>& Obj : Nodes)
	{
		Out.Add(Obj->GetStringField(TEXT("node_id")));
	}
	return Out;
}

TSet<FString> Ids(const TArray<UEdGraphNode*>& Nodes)
{
	TSet<FString> Out;
	for (const UEdGraphNode* Node : Nodes)
	{
		Out.Add(Node->GetName());
	}
	return Out;
}

bool SameSet(const TSet<FString>& A, const TSet<FString>& B)
{
	return A.Num() == B.Num() && A.Includes(B);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue334SubgraphExpandTest,
	"Cortex.Graph.GetSubgraph.Expand",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexGraphIssue334SubgraphExpandTest::RunTest(const FString& Parameters)
{
	using namespace CortexGraphIssue334Test;

	FFixture F;
	if (!TestTrue(TEXT("fixture builds"), Build(F)))
	{
		Cleanup(F);
		return false;
	}

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.1"), MakeShared<FCortexGraphCommandHandler>());
	auto Run = [&Router](const TSharedPtr<FJsonObject>& P) { return Router.Execute(TEXT("graph.get_subgraph"), P); };

	auto ExpectReason = [this](const TArray<TSharedPtr<FJsonObject>>& Nodes, const UEdGraphNode* Node,
		const TCHAR* Reason, const UEdGraphNode* Via, int32 Depth)
	{
		const TSharedPtr<FJsonObject> Obj = FindNode(Nodes, Node);
		if (!TestTrue(FString::Printf(TEXT("%s included"), *Node->GetName()), Obj.IsValid()))
		{
			return;
		}
		TestEqual(FString::Printf(TEXT("%s included_by"), *Node->GetName()), Obj->GetStringField(TEXT("included_by")), FString(Reason));
		FString ViaNode;
		const bool bHasVia = Obj->TryGetStringField(TEXT("via_node"), ViaNode);
		if (Via)
		{
			TestEqual(FString::Printf(TEXT("%s via_node"), *Node->GetName()), ViaNode, Via->GetName());
		}
		else
		{
			TestFalse(FString::Printf(TEXT("%s has no via_node"), *Node->GetName()), bHasVia);
		}
		TestEqual(FString::Printf(TEXT("%s depth"), *Node->GetName()), static_cast<int32>(Obj->GetNumberField(TEXT("depth"))), Depth);
	};

	// expand=exec adds the downstream exec chain only.
	{
		const FCortexCommandResult R = Run(Params(F, { F.EntryA }, TEXT("exec")));
		if (TestTrue(TEXT("exec expansion succeeds"), R.bSuccess))
		{
			const TArray<TSharedPtr<FJsonObject>> N = Nodes(R);
			TestTrue(TEXT("exec: entry, PrintA, PrintB"), SameSet(Ids(N), Ids({ F.EntryA, F.PrintA, F.PrintB })));
			ExpectReason(N, F.EntryA, TEXT("selected"), nullptr, 0);
			ExpectReason(N, F.PrintA, TEXT("exec"), F.EntryA, 1);
			ExpectReason(N, F.PrintB, TEXT("exec"), F.PrintA, 2);
			TestFalse(TEXT("exec: not truncated"), R.Data->GetBoolField(TEXT("expand_truncated")));
		}
	}

	// expand=data adds the pure feeders transitively.
	{
		const FCortexCommandResult R = Run(Params(F, { F.PrintA }, TEXT("data")));
		if (TestTrue(TEXT("data expansion succeeds"), R.bSuccess))
		{
			const TArray<TSharedPtr<FJsonObject>> N = Nodes(R);
			TestTrue(TEXT("data: PrintA, ConvA, AddA"), SameSet(Ids(N), Ids({ F.PrintA, F.ConvA, F.AddA })));
			ExpectReason(N, F.ConvA, TEXT("data"), F.PrintA, 1);
			ExpectReason(N, F.AddA, TEXT("data"), F.ConvA, 2);
		}
	}

	// expand=data stops at the first impure node.
	{
		const FCortexCommandResult R = Run(Params(F, { F.PrintB }, TEXT("data")));
		if (TestTrue(TEXT("data expansion through impure source succeeds"), R.bSuccess))
		{
			TestTrue(TEXT("data: PrintB and ConvB, never the impure EntryB"), SameSet(Ids(Nodes(R)), Ids({ F.PrintB, F.ConvB })));
		}
	}

	// expand=all: one call returns the complete routine, with edges among the included nodes.
	{
		TSharedPtr<FJsonObject> P = Params(F, { F.EntryA }, TEXT("all"));
		P->SetBoolField(TEXT("include_edges"), true);
		const FCortexCommandResult R = Run(P);
		if (TestTrue(TEXT("all expansion succeeds"), R.bSuccess))
		{
			const TArray<TSharedPtr<FJsonObject>> N = Nodes(R);
			TestTrue(TEXT("all: the EntryA routine and nothing of EntryB"),
				SameSet(Ids(N), Ids({ F.EntryA, F.PrintA, F.PrintB, F.ConvA, F.AddA, F.ConvB })));
			ExpectReason(N, F.ConvB, TEXT("data"), F.PrintB, 3);
			TestEqual(TEXT("all: node_count"), static_cast<int32>(R.Data->GetNumberField(TEXT("node_count"))), 6);
			TestEqual(TEXT("all: five edges inside the routine"), R.Data->GetArrayField(TEXT("edges")).Num(), 5);
		}
	}

	// expand_depth limits the expansion and reports truncation.
	{
		TSharedPtr<FJsonObject> P = Params(F, { F.EntryA }, TEXT("all"));
		P->SetNumberField(TEXT("expand_depth"), 1);
		const FCortexCommandResult R = Run(P);
		if (TestTrue(TEXT("depth-limited expansion succeeds"), R.bSuccess))
		{
			TestTrue(TEXT("depth 1: EntryA and PrintA"), SameSet(Ids(Nodes(R)), Ids({ F.EntryA, F.PrintA })));
			TestTrue(TEXT("depth 1: truncated"), R.Data->GetBoolField(TEXT("expand_truncated")));
		}
	}

	// A single node_id with expand returns the container, not the bare node.
	{
		TSharedPtr<FJsonObject> P = Params(F, {}, TEXT("exec"));
		P->SetStringField(TEXT("node_id"), F.PrintA->GetName());
		const FCortexCommandResult R = Run(P);
		if (TestTrue(TEXT("single node_id expansion succeeds"), R.bSuccess))
		{
			TestTrue(TEXT("single: PrintA and PrintB"), SameSet(Ids(Nodes(R)), Ids({ F.PrintA, F.PrintB })));
		}
	}

	// Without expand the node shape is unchanged.
	{
		const FCortexCommandResult R = Run(Params(F, { F.PrintA }, nullptr));
		if (TestTrue(TEXT("plain selection succeeds"), R.bSuccess))
		{
			const TArray<TSharedPtr<FJsonObject>> N = Nodes(R);
			TestEqual(TEXT("plain: only the selected node"), N.Num(), 1);
			TestFalse(TEXT("plain: no included_by"), N.Num() == 1 && N[0]->HasField(TEXT("included_by")));
			TestFalse(TEXT("plain: no expand_truncated"), R.Data->HasField(TEXT("expand_truncated")));
		}
	}

	// Refusals.
	{
		TestEqual(TEXT("unknown expand mode refused"), Run(Params(F, { F.EntryA }, TEXT("upstream"))).ErrorCode, CortexErrorCodes::InvalidField);
		TestEqual(TEXT("expand without a selection refused"), Run(Params(F, {}, TEXT("exec"))).ErrorCode, CortexErrorCodes::InvalidField);

		TSharedPtr<FJsonObject> NoExpand = Params(F, { F.EntryA }, nullptr);
		NoExpand->SetNumberField(TEXT("expand_depth"), 2);
		TestEqual(TEXT("expand_depth without expand refused"), Run(NoExpand).ErrorCode, CortexErrorCodes::InvalidField);

		TSharedPtr<FJsonObject> Negative = Params(F, { F.EntryA }, TEXT("exec"));
		Negative->SetNumberField(TEXT("expand_depth"), -1);
		TestEqual(TEXT("negative expand_depth refused"), Run(Negative).ErrorCode, CortexErrorCodes::InvalidField);
	}

	Cleanup(F);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue334SearchQueryTest,
	"Cortex.Graph.SearchNodes.QueryAlias",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexGraphIssue334SearchQueryTest::RunTest(const FString& Parameters)
{
	using namespace CortexGraphIssue334Test;

	FFixture F;
	if (!TestTrue(TEXT("fixture builds"), Build(F)))
	{
		Cleanup(F);
		return false;
	}

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.1"), MakeShared<FCortexGraphCommandHandler>());
	auto Search = [&](const TCHAR* Field, const TCHAR* Value)
	{
		TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
		P->SetStringField(TEXT("asset_path"), F.Blueprint->GetPathName());
		P->SetStringField(Field, Value);
		return Router.Execute(TEXT("graph.search_nodes"), P);
	};

	const FCortexCommandResult ByQuery = Search(TEXT("query"), TEXT("EntryA"));
	const FCortexCommandResult ByDisplayName = Search(TEXT("display_name"), TEXT("EntryA"));
	if (TestTrue(TEXT("query accepted"), ByQuery.bSuccess) && TestTrue(TEXT("display_name accepted"), ByDisplayName.bSuccess))
	{
		TestEqual(TEXT("query finds one node"), static_cast<int32>(ByQuery.Data->GetNumberField(TEXT("count"))), 1);
		TestEqual(TEXT("query matches display_name"),
			ByQuery.Data->GetArrayField(TEXT("results"))[0]->AsObject()->GetStringField(TEXT("node_id")), F.EntryA->GetName());
		TestEqual(TEXT("same count as display_name"), ByQuery.Data->GetNumberField(TEXT("count")), ByDisplayName.Data->GetNumberField(TEXT("count")));
	}

	TSharedPtr<FJsonObject> Both = MakeShared<FJsonObject>();
	Both->SetStringField(TEXT("asset_path"), F.Blueprint->GetPathName());
	Both->SetStringField(TEXT("query"), TEXT("EntryA"));
	Both->SetStringField(TEXT("display_name"), TEXT("EntryB"));
	TestEqual(TEXT("query and display_name together refused"), Router.Execute(TEXT("graph.search_nodes"), Both).ErrorCode, CortexErrorCodes::InvalidField);

	Cleanup(F);
	return true;
}

#endif
