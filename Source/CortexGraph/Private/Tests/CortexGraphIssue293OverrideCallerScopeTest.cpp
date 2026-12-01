// Issue 293: the remove_nodes override pre-flight must not attribute calls to the removed override that dispatch
// through another Blueprint's parent class, and it must not count the declaring engine package's referencers.

#include "Misc/AutomationTest.h"

#include "AssetRegistry/IAssetRegistry.h"
#include "CortexGraphIssue277TestTypes.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CallParentFunction.h"
#include "K2Node_Event.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphIssue293Test
{
	using namespace CortexGraphIssue277Test;

	/**
	 * Target (child of the native fixture actor) overrides NativeHook. Sibling is an unrelated child of the same
	 * fixture class and calls its own parent's NativeHook plus its own NativeHook; Subclass is a child of Target with a
	 * self-context call; Owner calls NativeHook through a reference typed as Target's class.
	 */
	struct FCallerScopeFixture
	{
		UPackage* TargetPackage = nullptr;
		UPackage* SiblingPackage = nullptr;
		UPackage* SubclassPackage = nullptr;
		UPackage* OwnerPackage = nullptr;
		UBlueprint* Target = nullptr;
		UBlueprint* Sibling = nullptr;
		UBlueprint* Subclass = nullptr;
		UBlueprint* Owner = nullptr;
		UEdGraph* TargetGraph = nullptr;
		UEdGraph* SiblingGraph = nullptr;
		UEdGraph* SubclassGraph = nullptr;
		UEdGraph* OwnerGraph = nullptr;
		UK2Node_Event* TargetEvent = nullptr;
		UK2Node_CallParentFunction* SiblingParentCall = nullptr;
		UK2Node_CallFunction* SiblingSelfCall = nullptr;
		UK2Node_CallFunction* SubclassSelfCall = nullptr;
		UK2Node_CallFunction* OwnerTargetCall = nullptr;
	};

	UK2Node_CallFunction* MakeSelfCall(UEdGraph* Graph, const FName FunctionName)
	{
		UK2Node_CallFunction* Call = NewObject<UK2Node_CallFunction>(Graph);
		Call->FunctionReference.SetSelfMember(FunctionName);
		Call->CreateNewGuid();
		Graph->AddNode(Call, false, false);
		Call->AllocateDefaultPins();
		return Call;
	}

	UK2Node_CallFunction* MakeCallThroughClass(UEdGraph* Graph, const FName FunctionName, UClass* TargetClass)
	{
		UK2Node_CallFunction* Call = NewObject<UK2Node_CallFunction>(Graph);
		Call->FunctionReference.SetExternalMember(FunctionName, TargetClass);
		Call->CreateNewGuid();
		Graph->AddNode(Call, false, false);
		Call->AllocateDefaultPins();
		return Call;
	}

	bool Build(FAutomationTestBase& Test, FCallerScopeFixture& Out)
	{
		Out.Target = CreateBlueprint(ACortexGraphIssue277Actor::StaticClass(), TEXT("BP_Issue293Target"), Out.TargetPackage);
		Out.Sibling = CreateBlueprint(ACortexGraphIssue277Actor::StaticClass(), TEXT("BP_Issue293Sibling"), Out.SiblingPackage);
		if (!Test.TestTrue(TEXT("fixture Blueprints created"), Out.Target != nullptr && Out.Sibling != nullptr)
			|| !Test.TestTrue(TEXT("the target has a generated class"), Out.Target && Out.Target->GeneratedClass != nullptr))
		{
			return false;
		}
		UClass* const TargetClass = Out.Target->GeneratedClass.Get();
		Out.Subclass = CreateBlueprint(TargetClass, TEXT("BP_Issue293Subclass"), Out.SubclassPackage);
		Out.Owner = CreateBlueprint(AActor::StaticClass(), TEXT("BP_Issue293Owner"), Out.OwnerPackage);
		if (!Test.TestTrue(TEXT("the subclass and owner fixtures are created"), Out.Subclass != nullptr && Out.Owner != nullptr))
		{
			return false;
		}
		Out.TargetGraph = FBlueprintEditorUtils::FindEventGraph(Out.Target);
		Out.SiblingGraph = FBlueprintEditorUtils::FindEventGraph(Out.Sibling);
		Out.SubclassGraph = FBlueprintEditorUtils::FindEventGraph(Out.Subclass);
		Out.OwnerGraph = FBlueprintEditorUtils::FindEventGraph(Out.Owner);
		if (!Test.TestTrue(TEXT("all event graphs exist"),
			Out.TargetGraph && Out.SiblingGraph && Out.SubclassGraph && Out.OwnerGraph))
		{
			return false;
		}

		UFunction* const NativeHook = ACortexGraphIssue277Actor::StaticClass()->FindFunctionByName(TEXT("NativeHook"));
		if (!Test.TestNotNull(TEXT("the fixture function resolves"), NativeHook))
		{
			return false;
		}
		int32 PosY = 0;
		Out.TargetEvent = FKismetEditorUtilities::AddDefaultEventNode(
			Out.Target, Out.TargetGraph, FName(TEXT("NativeHook")), ACortexGraphIssue277Actor::StaticClass(), PosY);

		// A call parent call in the sibling: its reference names the declaring class, its dispatch starts at the
		// sibling's own parent class (the same fixture class), so it can never enter the target's override.
		Out.SiblingParentCall = NewObject<UK2Node_CallParentFunction>(Out.SiblingGraph);
		Out.SiblingParentCall->SetFromFunction(NativeHook);
		Out.SiblingParentCall->CreateNewGuid();
		Out.SiblingGraph->AddNode(Out.SiblingParentCall, false, false);
		Out.SiblingParentCall->AllocateDefaultPins();

		Out.SiblingSelfCall = MakeSelfCall(Out.SiblingGraph, TEXT("NativeHook"));
		Out.SubclassSelfCall = MakeSelfCall(Out.SubclassGraph, TEXT("NativeHook"));
		Out.OwnerTargetCall = MakeCallThroughClass(Out.OwnerGraph, TEXT("NativeHook"), TargetClass);

		return Test.TestTrue(TEXT("the target override event exists and is an override"),
				Out.TargetEvent != nullptr && Out.TargetEvent->bOverrideFunction)
			&& Test.TestTrue(TEXT("fixture precondition: the parent call still carries the declaring class"),
				Out.SiblingParentCall->FunctionReference.GetMemberParentClass() == ACortexGraphIssue277Actor::StaticClass());
	}

	void Release(FCallerScopeFixture& Fixture)
	{
		Cleanup(Fixture.TargetPackage, Fixture.Target);
		Cleanup(Fixture.SiblingPackage, Fixture.Sibling);
		Cleanup(Fixture.SubclassPackage, Fixture.Subclass);
		Cleanup(Fixture.OwnerPackage, Fixture.Owner);
	}

	/** A dry-run removal of one event; the override pre-flight is the same for preview and apply. */
	FCortexCommandResult Preview(FCortexCommandRouter& Router, const UBlueprint* Blueprint, const UEdGraph* Graph, const UEdGraphNode* Node)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Params->SetStringField(TEXT("graph_name"), Graph->GetName());
		Params->SetArrayField(TEXT("node_ids"), StringArray({ Node->GetName() }));
		Params->SetBoolField(TEXT("dry_run"), true);
		return Router.Execute(TEXT("graph.remove_nodes"), Params);
	}

	TSharedPtr<FJsonObject> FindEntry(const FCortexCommandResult& Result, const TCHAR* Function)
	{
		const TArray<TSharedPtr<FJsonValue>>* Events = nullptr;
		if (!Result.Data.IsValid() || !Result.Data->TryGetArrayField(TEXT("override_events"), Events) || Events == nullptr)
		{
			return nullptr;
		}
		return FindObjectByField(*Events, TEXT("function"), Function);
	}

	bool HasCaller(const TSharedPtr<FJsonObject>& Entry, const UEdGraphNode* Node)
	{
		const TArray<TSharedPtr<FJsonValue>>* Callers = nullptr;
		return Entry.IsValid() && Entry->TryGetArrayField(TEXT("blueprint_callers"), Callers) && Callers != nullptr
			&& FindObjectByField(*Callers, TEXT("node_guid"), Node->NodeGuid.ToString()).IsValid();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue293OverrideCallerScopeTest,
	"Cortex.Graph.Issue293.RemoveNodes.CallerScope",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue293OverrideCallerScopeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue293Test;

	FCallerScopeFixture Fixture;
	if (!Build(*this, Fixture))
	{
		Release(Fixture);
		return false;
	}
	FCortexCommandRouter Router;
	RegisterIssue277GraphDomain(Router);

	const FCortexCommandResult Result = Preview(Router, Fixture.Target, Fixture.TargetGraph, Fixture.TargetEvent);
	if (TestTrue(FString::Printf(TEXT("the preview succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		const TSharedPtr<FJsonObject> Entry = FindEntry(Result, TEXT("NativeHook"));
		if (TestTrue(TEXT("NativeHook is reported"), Entry.IsValid()))
		{
			TestFalse(TEXT("a sibling's Call Parent is not a caller of the removed override"),
				HasCaller(Entry, Fixture.SiblingParentCall));
			TestFalse(TEXT("a sibling's self-context call is not a caller of the removed override"),
				HasCaller(Entry, Fixture.SiblingSelfCall));
			TestTrue(TEXT("a subclass's self-context call is a caller"),
				HasCaller(Entry, Fixture.SubclassSelfCall));
			TestTrue(TEXT("an owner's call through the removed Blueprint's class is a caller"),
				HasCaller(Entry, Fixture.OwnerTargetCall));
		}
	}

	Release(Fixture);
	return true;
}

/**
 * Every Widget Blueprint asset references the declaring /Script engine package, so walking the class chain for
 * referencers reports the whole unloaded widget corpus for an engine event. Only referencers of the removed
 * Blueprint's own package can contain a call dispatched to its class.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue293OverrideEngineReferencersTest,
	"Cortex.Graph.Issue293.RemoveNodes.EngineEventReferencers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue293OverrideEngineReferencersTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue277Test;
	using namespace CortexGraphIssue293Test;

	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CreateBlueprint(AActor::StaticClass(), TEXT("BP_Issue293EngineEvent"), Package);
	if (!TestNotNull(TEXT("fixture Blueprint created"), Blueprint)) { return false; }
	UEdGraph* EventGraph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
	int32 PosY = 0;
	UK2Node_Event* BeginPlay = EventGraph != nullptr
		? FKismetEditorUtilities::AddDefaultEventNode(Blueprint, EventGraph, FName(TEXT("ReceiveBeginPlay")), AActor::StaticClass(), PosY)
		: nullptr;
	if (!TestTrue(TEXT("the ReceiveBeginPlay override exists"), BeginPlay != nullptr && BeginPlay->bOverrideFunction))
	{
		Cleanup(Package, Blueprint);
		return false;
	}

	FCortexCommandRouter Router;
	RegisterIssue277GraphDomain(Router);
	const FCortexCommandResult Result = Preview(Router, Blueprint, EventGraph, BeginPlay);
	if (TestTrue(FString::Printf(TEXT("the preview succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
	{
		const TSharedPtr<FJsonObject> Entry = FindEntry(Result, TEXT("ReceiveBeginPlay"));
		if (TestTrue(TEXT("ReceiveBeginPlay is reported"), Entry.IsValid()))
		{
			TestTrue(TEXT("a native engine declaration is still reported"), Entry->GetBoolField(TEXT("native_declaration")));
			TestEqual(TEXT("declared_in is AActor"), Entry->GetStringField(TEXT("declared_in")), AActor::StaticClass()->GetPathName());
			TestEqual(TEXT("an unsaved Blueprint has no unloaded referencers"),
				static_cast<int32>(Entry->GetNumberField(TEXT("unloaded_referencer_count"))), 0);

			// The old chain walk also listed every unloaded referencer of /Script/Engine; this package has none.
			IAssetRegistry* const AssetRegistry = IAssetRegistry::Get();
			const bool bRegistryReady = AssetRegistry != nullptr && !AssetRegistry->IsLoadingAssets();
			TestEqual(TEXT("completeness is claimed when the Blueprint's package has no unloaded referencers"),
				Entry->GetBoolField(TEXT("blueprint_callers_complete")), bRegistryReady);

			const TArray<TSharedPtr<FJsonValue>>* Listed = nullptr;
			if (TestTrue(TEXT("unloaded_referencers is published"),
				Entry->TryGetArrayField(TEXT("unloaded_referencers"), Listed) && Listed != nullptr))
			{
				TestEqual(TEXT("the list is empty"), Listed->Num(), 0);
			}
		}
	}

	Cleanup(Package, Blueprint);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
