#include "Misc/AutomationTest.h"

#include "CortexGraphIssue341TestTypes.h"
#include "CortexGraphIssue277TestTypes.h"
#include "Dom/JsonObject.h"
#include "EdGraph/EdGraph.h"
#include "K2Node_Event.h"
#include "Kismet2/BlueprintEditorUtils.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

/**
 * Issue 341 item 2: an event node can outlive the event it was written for. When the parent function became a plain
 * BlueprintCallable function the node overrides nothing, so forcing it into PIE still fails to compile and
 * remove_nodes reports no native default. `overridable` says whether the declaration is a Blueprint event at all;
 * `has_native_default` is only claimed for a genuinely overridable declaration.
 */
namespace CortexGraphIssue341Test
{
	UK2Node_Event* MakeEventNode(UEdGraph* Graph, UClass* OwnerClass, const TCHAR* FunctionName)
	{
		UK2Node_Event* Event = NewObject<UK2Node_Event>(Graph);
		Event->EventReference.SetExternalMember(FName(FunctionName), OwnerClass);
		Event->bOverrideFunction = true;
		Event->CreateNewGuid();
		Graph->AddNode(Event, false, false);
		return Event;
	}

	TSharedPtr<FJsonObject> EntryFor(const FCortexCommandResult& Result, const TCHAR* FunctionName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Events = nullptr;
		if (!Result.Data.IsValid() || !Result.Data->TryGetArrayField(TEXT("override_events"), Events) || Events == nullptr)
		{
			return nullptr;
		}
		return CortexGraphIssue277Test::FindObjectByField(*Events, TEXT("function"), FunctionName);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue341RemoveNodesDeadEventOverrideTest,
	"Cortex.Graph.Issue341.RemoveNodes.DeadEventOverride",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue341RemoveNodesDeadEventOverrideTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue277Test;
	using namespace CortexGraphIssue341Test;

	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CreateBlueprint(ACortexGraphIssue341Actor::StaticClass(), TEXT("BP_Issue341DeadEventOverride"), Package);
	if (!TestNotNull(TEXT("fixture Blueprint created"), Blueprint))
	{
		Cleanup(Package, Blueprint);
		return false;
	}
	UEdGraph* EventGraph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
	if (!TestNotNull(TEXT("the event graph exists"), EventGraph))
	{
		Cleanup(Package, Blueprint);
		return false;
	}

	UClass* const FixtureClass = ACortexGraphIssue341Actor::StaticClass();
	UK2Node_Event* const PlainEvent = MakeEventNode(EventGraph, FixtureClass, TEXT("PlainHook"));
	UK2Node_Event* const RealEvent = MakeEventNode(EventGraph, FixtureClass, TEXT("EventHook"));

	FCortexCommandRouter Router;
	RegisterIssue277GraphDomain(Router);

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Params->SetStringField(TEXT("graph_name"), EventGraph->GetName());
	Params->SetArrayField(TEXT("node_ids"), StringArray({ PlainEvent->GetName(), RealEvent->GetName() }));
	Params->SetBoolField(TEXT("dry_run"), true);

	const FCortexCommandResult Preview = Router.Execute(TEXT("graph.remove_nodes"), Params);
	if (TestTrue(FString::Printf(TEXT("the preview succeeds: %s"), *Preview.ErrorMessage), Preview.bSuccess))
	{
		const FString FixtureClassPath = FixtureClass->GetPathName();

		const TSharedPtr<FJsonObject> Plain = EntryFor(Preview, TEXT("PlainHook"));
		if (TestTrue(TEXT("the dead event override is reported"), Plain.IsValid()))
		{
			TestTrue(TEXT("the declaration resolves"), Plain->GetBoolField(TEXT("declaration_resolved")));
			TestEqual(TEXT("declared_in is the native fixture class"), Plain->GetStringField(TEXT("declared_in")), FixtureClassPath);
			TestTrue(TEXT("the declaring class is native"), Plain->GetBoolField(TEXT("native_declaration")));
			TestFalse(TEXT("a plain BlueprintCallable function is not an overridable event"),
				Plain->GetBoolField(TEXT("overridable")));
			TestFalse(TEXT("a plain BlueprintCallable function has no native default to fall back to"),
				Plain->GetBoolField(TEXT("has_native_default")));
		}

		const TSharedPtr<FJsonObject> Real = EntryFor(Preview, TEXT("EventHook"));
		if (TestTrue(TEXT("the real override is reported"), Real.IsValid()))
		{
			TestTrue(TEXT("a BlueprintNativeEvent is overridable"), Real->GetBoolField(TEXT("overridable")));
			TestTrue(TEXT("a BlueprintNativeEvent has a native default"), Real->GetBoolField(TEXT("has_native_default")));
		}
	}

	// The report is informational: the dead event node is still removed (the dry run first removed nothing).
	Params->SetBoolField(TEXT("dry_run"), false);
	const FCortexCommandResult Applied = Router.Execute(TEXT("graph.remove_nodes"), Params);
	if (TestTrue(FString::Printf(TEXT("the removal succeeds: %s"), *Applied.ErrorMessage), Applied.bSuccess))
	{
		TestEqual(TEXT("both event nodes were removed"),
			static_cast<int32>(Applied.Data->GetNumberField(TEXT("removed_count"))), 2);
	}
	TestNull(TEXT("the dead event node is gone"), FindNode(EventGraph, PlainEvent->GetName()));
	TestNull(TEXT("the real override node is gone"), FindNode(EventGraph, RealEvent->GetName()));

	Cleanup(Package, Blueprint);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
