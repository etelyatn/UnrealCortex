#include "Misc/AutomationTest.h"

#include "CortexGraphIssue277TestTypes.h"
#include "K2Node_CallFunction.h"
#include "K2Node_Event.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

/**
 * Issue 283 item 2: graph.remove_nodes cannot remove an EventGraph event together with the execution chain it owns.
 * `cascade_exec_chain` adds every downstream exec node driven only from the removal set, while a node driven from
 * outside the set (a shared event or a retargeted entry) stays. The preview and the apply publish the same set, and
 * a keep-set or a non-boolean cascade flag is refused before anything changes.
 */
namespace CortexGraphIssue283Test
{
	UEdGraphPin* ExecInput(UEdGraphNode* Node)
	{
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin != nullptr && Pin->Direction == EGPD_Input && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
			{
				return Pin;
			}
		}
		return nullptr;
	}

	UEdGraphPin* ExecOutput(UEdGraphNode* Node)
	{
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin != nullptr && Pin->Direction == EGPD_Output && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
			{
				return Pin;
			}
		}
		return nullptr;
	}

	UK2Node_CallFunction* MakePrint(UEdGraph* Graph)
	{
		UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph);
		Node->CreateNewGuid();
		Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString")));
		Graph->AddNode(Node, false, false);
		Node->AllocateDefaultPins();
		return Node;
	}

	UK2Node_Event* AddOverride(UBlueprint* Blueprint, UEdGraph* EventGraph, const FName Function)
	{
		int32 PosY = 0;
		return FKismetEditorUtilities::AddDefaultEventNode(
			Blueprint, EventGraph, Function, ACortexGraphIssue277Actor::StaticClass(), PosY);
	}

	FCortexCommandResult Remove(
		FCortexCommandRouter& Router,
		const UBlueprint* Blueprint,
		const UEdGraph* Graph,
		const TCHAR* IdField,
		const TArray<FString>& Ids,
		const bool bDryRun,
		const bool bCascade)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Params->SetStringField(TEXT("graph_name"), Graph->GetName());
		Params->SetArrayField(IdField, CortexGraphIssue277Test::StringArray(Ids));
		Params->SetBoolField(TEXT("dry_run"), bDryRun);
		Params->SetBoolField(TEXT("cascade_exec_chain"), bCascade);
		return Router.Execute(TEXT("graph.remove_nodes"), Params);
	}

	bool ContainsString(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, const FString& Value)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Object.IsValid() || !Object->TryGetArrayField(Field, Values) || Values == nullptr)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Entry : *Values)
		{
			if (Entry.IsValid() && Entry->AsString() == Value)
			{
				return true;
			}
		}
		return false;
	}

	const TSharedPtr<FJsonObject> FindOverrideEvent(const FCortexCommandResult& Result, const FName Function)
	{
		const TArray<TSharedPtr<FJsonValue>>* Events = nullptr;
		if (!Result.Data.IsValid() || !Result.Data->TryGetArrayField(TEXT("override_events"), Events) || Events == nullptr)
		{
			return nullptr;
		}
		return CortexGraphIssue277Test::FindObjectByField(*Events, TEXT("function"), Function.ToString());
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue283RemoveNodesCascadeTest,
	"Cortex.Graph.Issue283.RemoveNodes.CascadeExecChain",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue283RemoveNodesCascadeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue277Test;
	using namespace CortexGraphIssue283Test;

	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CreateBlueprint(ACortexGraphIssue277Actor::StaticClass(), TEXT("BP_Issue283Cascade"), Package);
	if (!TestNotNull(TEXT("fixture Blueprint created"), Blueprint))
	{
		return false;
	}
	UEdGraph* EventGraph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
	UK2Node_Event* Event = EventGraph != nullptr ? AddOverride(Blueprint, EventGraph, TEXT("NativeHook")) : nullptr;
	UK2Node_CallFunction* First = EventGraph != nullptr ? MakePrint(EventGraph) : nullptr;
	UK2Node_CallFunction* Second = EventGraph != nullptr ? MakePrint(EventGraph) : nullptr;
	if (!TestTrue(TEXT("the fixture event and exclusive chain exist"), Event && First && Second))
	{
		Cleanup(Package, Blueprint);
		return false;
	}
	ExecOutput(Event)->MakeLinkTo(ExecInput(First));
	ExecOutput(First)->MakeLinkTo(ExecInput(Second));

	FCortexCommandRouter Router;
	RegisterIssue277GraphDomain(Router);
	const int32 NodesBefore = EventGraph->Nodes.Num();
	const FString EventName = Event->GetName();
	const FString FirstName = First->GetName();
	const FString SecondName = Second->GetName();

	// The preview adds the exclusively owned exec chain and changes nothing.
	{
		const FCortexCommandResult Preview = Remove(
			Router, Blueprint, EventGraph, TEXT("node_ids"), { EventName }, true, true);
		if (TestTrue(FString::Printf(TEXT("the cascade preview succeeds: %s"), *Preview.ErrorMessage), Preview.bSuccess))
		{
			TestEqual(TEXT("the event and its two downstream nodes are the removal set"),
				static_cast<int32>(Preview.Data->GetNumberField(TEXT("removed_count"))), 3);
			TestTrue(TEXT("the event is listed"), ContainsString(Preview.Data, TEXT("removed_node_ids"), EventName));
			TestTrue(TEXT("the first downstream node is listed"), ContainsString(Preview.Data, TEXT("removed_node_ids"), FirstName));
			TestTrue(TEXT("the second downstream node is listed"), ContainsString(Preview.Data, TEXT("removed_node_ids"), SecondName));
			TestFalse(TEXT("the selected event is not a cascade addition"),
				ContainsString(Preview.Data, TEXT("cascade_node_ids"), EventName));
			TestTrue(TEXT("the first downstream node is a cascade addition"),
				ContainsString(Preview.Data, TEXT("cascade_node_ids"), FirstName));
			TestTrue(TEXT("the second downstream node is a cascade addition"),
				ContainsString(Preview.Data, TEXT("cascade_node_ids"), SecondName));
			TestTrue(TEXT("the flag is echoed"), Preview.Data->GetBoolField(TEXT("cascade_exec_chain")));
			TestTrue(TEXT("the override pre-flight still names the event"),
				FindOverrideEvent(Preview, TEXT("NativeHook")).IsValid());
		}
		TestEqual(TEXT("a preview removes nothing"), EventGraph->Nodes.Num(), NodesBefore);
	}

	// The apply removes exactly the previewed set.
	{
		const FCortexCommandResult Applied = Remove(
			Router, Blueprint, EventGraph, TEXT("node_ids"), { EventName }, false, true);
		if (TestTrue(FString::Printf(TEXT("the cascade apply succeeds: %s"), *Applied.ErrorMessage), Applied.bSuccess))
		{
			TestEqual(TEXT("the applied set is the previewed set"),
				static_cast<int32>(Applied.Data->GetNumberField(TEXT("removed_count"))), 3);
			TestFalse(TEXT("the selected event is not a cascade addition"),
				ContainsString(Applied.Data, TEXT("cascade_node_ids"), EventName));
		}
		TestEqual(TEXT("the whole chain is gone"), EventGraph->Nodes.Num(), NodesBefore - 3);
		TestNull(TEXT("the event node is gone"), FindNode(EventGraph, EventName));
		TestNull(TEXT("the first downstream node is gone"), FindNode(EventGraph, FirstName));
		TestNull(TEXT("the second downstream node is gone"), FindNode(EventGraph, SecondName));
	}

	// The Blueprint still compiles after the event override is retired.
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	TestTrue(TEXT("the Blueprint compiles after the cascade"),
		Blueprint->Status == BS_UpToDate || Blueprint->Status == BS_UpToDateWithWarnings);

	Cleanup(Package, Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue283RemoveNodesCascadeSharedTest,
	"Cortex.Graph.Issue283.RemoveNodes.CascadeExecChainPreservesShared",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue283RemoveNodesCascadeSharedTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue277Test;
	using namespace CortexGraphIssue283Test;

	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CreateBlueprint(ACortexGraphIssue277Actor::StaticClass(), TEXT("BP_Issue283CascadeShared"), Package);
	if (!TestNotNull(TEXT("fixture Blueprint created"), Blueprint))
	{
		return false;
	}
	UEdGraph* EventGraph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
	UK2Node_Event* First = EventGraph != nullptr ? AddOverride(Blueprint, EventGraph, TEXT("NativeHook")) : nullptr;
	UK2Node_Event* Second = EventGraph != nullptr ? AddOverride(Blueprint, EventGraph, TEXT("ImplementableHook")) : nullptr;
	UK2Node_CallFunction* Shared = EventGraph != nullptr ? MakePrint(EventGraph) : nullptr;
	if (!TestTrue(TEXT("the fixture events and shared node exist"), First && Second && Shared))
	{
		Cleanup(Package, Blueprint);
		return false;
	}
	ExecOutput(First)->MakeLinkTo(ExecInput(Shared));
	ExecOutput(Second)->MakeLinkTo(ExecInput(Shared));

	FCortexCommandRouter Router;
	RegisterIssue277GraphDomain(Router);
	const int32 NodesBefore = EventGraph->Nodes.Num();

	// A node driven by another event is not exclusively owned by the selected event.
	{
		const FCortexCommandResult Preview = Remove(
			Router, Blueprint, EventGraph, TEXT("node_ids"), { First->GetName() }, true, true);
		if (TestTrue(FString::Printf(TEXT("the shared-chain preview succeeds: %s"), *Preview.ErrorMessage), Preview.bSuccess))
		{
			TestEqual(TEXT("only the selected event is removed"), static_cast<int32>(Preview.Data->GetNumberField(TEXT("removed_count"))), 1);
			TestTrue(TEXT("the shared node is not in the removal set"),
				!ContainsString(Preview.Data, TEXT("removed_node_ids"), Shared->GetName()));
		}

		const FCortexCommandResult Applied = Remove(
			Router, Blueprint, EventGraph, TEXT("node_ids"), { First->GetName() }, false, true);
		TestTrue(FString::Printf(TEXT("the shared-chain apply succeeds: %s"), *Applied.ErrorMessage), Applied.bSuccess);
		TestEqual(TEXT("only the selected event is gone"), EventGraph->Nodes.Num(), NodesBefore - 1);
		TestNull(TEXT("the selected event is gone"), FindNode(EventGraph, First->GetName()));
		TestNotNull(TEXT("the other event remains"), FindNode(EventGraph, Second->GetName()));
		TestNotNull(TEXT("the shared node remains"), FindNode(EventGraph, Shared->GetName()));
	}

	Cleanup(Package, Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue283RemoveNodesCascadeRefusalsTest,
	"Cortex.Graph.Issue283.RemoveNodes.CascadeExecChainRefusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue283RemoveNodesCascadeRefusalsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue277Test;
	using namespace CortexGraphIssue283Test;

	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CreateBlueprint(ACortexGraphIssue277Actor::StaticClass(), TEXT("BP_Issue283CascadeRefusals"), Package);
	if (!TestNotNull(TEXT("fixture Blueprint created"), Blueprint))
	{
		return false;
	}
	UEdGraph* EventGraph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
	UK2Node_Event* Event = EventGraph != nullptr ? AddOverride(Blueprint, EventGraph, TEXT("NativeHook")) : nullptr;
	UK2Node_CallFunction* Print = EventGraph != nullptr ? MakePrint(EventGraph) : nullptr;
	if (!TestTrue(TEXT("the fixture event and downstream node exist"), Event && Print))
	{
		Cleanup(Package, Blueprint);
		return false;
	}
	ExecOutput(Event)->MakeLinkTo(ExecInput(Print));

	FCortexCommandRouter Router;
	RegisterIssue277GraphDomain(Router);
	const int32 NodesBefore = EventGraph->Nodes.Num();

	{
		const FCortexCommandResult KeepSet = Remove(
			Router, Blueprint, EventGraph, TEXT("keep_node_ids"), { Print->GetName() }, true, true);
		TestFalse(TEXT("a keep-set cannot cascade"), KeepSet.bSuccess);
		TestEqual(TEXT("the keep-set refusal is INVALID_FIELD"), KeepSet.ErrorCode, FString(CortexErrorCodes::InvalidField));
	}

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Params->SetStringField(TEXT("graph_name"), EventGraph->GetName());
		Params->SetArrayField(TEXT("node_ids"), StringArray({ Event->GetName() }));
		Params->SetBoolField(TEXT("dry_run"), true);
		Params->SetStringField(TEXT("cascade_exec_chain"), TEXT("true"));
		const FCortexCommandResult NonBoolean = Router.Execute(TEXT("graph.remove_nodes"), Params);
		TestFalse(TEXT("a non-boolean cascade flag is refused"), NonBoolean.bSuccess);
		TestEqual(TEXT("the non-boolean refusal is INVALID_FIELD"), NonBoolean.ErrorCode, FString(CortexErrorCodes::InvalidField));
	}

	TestEqual(TEXT("refusals remove nothing"), EventGraph->Nodes.Num(), NodesBefore);

	Cleanup(Package, Blueprint);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
