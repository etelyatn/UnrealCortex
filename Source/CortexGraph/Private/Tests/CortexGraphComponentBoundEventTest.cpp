// Issue 372: configured component-bound events (K2Node_ComponentBoundEvent) through the typed
// graph contract. Proves the widget-designer route, the native component-property route, the
// apply_patch family/readback/replay and every refusal path leaves the graph unchanged.

#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"

#include "CortexCommandRouter.h"
#include "CortexGraphCommandHandler.h"
#include "CortexGraphComponentBoundEventTestTypes.h"
#include "CortexGraphTestContentRoot.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/ComponentDelegateBinding.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_Event.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Operations/CortexGraphPatchState.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/TextBlock.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphComponentBoundEventTest
{
const TCHAR* const ButtonWidgetName = TEXT("MenuButton");
const TCHAR* const HiddenTextName = TEXT("HiddenText");
const TCHAR* const EventGraphName = TEXT("EventGraph");

void Cleanup(UPackage* Package, UBlueprint* Blueprint)
{
	if (GEditor != nullptr && GEditor->Trans != nullptr)
	{
		GEditor->Trans->Reset(FText::FromString(TEXT("CortexGraphComponentBoundEventTestCleanup")));
	}
	if (Blueprint != nullptr)
	{
		Blueprint->ClearFlags(RF_Standalone);
		CortexTest::Retire(Blueprint);
	}
	if (Package != nullptr)
	{
		Package->ClearFlags(RF_Standalone);
		CortexTest::Retire(Package);
	}
}

/**
 * Widget Blueprint fixture: a canvas with a variable button (the bindable component), a
 * non-variable text block, and an event graph. The Blueprint is compiled so the skeleton class
 * declares the widget variable property, matching the engine's BindToEventProperty precondition.
 */
UWidgetBlueprint* CreateWidgetFixture(UPackage*& OutPackage, const TCHAR* AssetName)
{
	FString OwnedPackageName;
	OutPackage = CreateCortexGraphTestPackage(AssetName, OwnedPackageName);
	UWidgetBlueprint* Blueprint = NewObject<UWidgetBlueprint>(
		OutPackage, UWidgetBlueprint::StaticClass(), FName(AssetName),
		RF_Public | RF_Standalone | RF_Transactional);
	Blueprint->ParentClass = UUserWidget::StaticClass();
	Blueprint->WidgetTree = NewObject<UWidgetTree>(Blueprint, UWidgetTree::StaticClass(), TEXT("WidgetTree"));

	UCanvasPanel* Root = Blueprint->WidgetTree->ConstructWidget<UCanvasPanel>(
		UCanvasPanel::StaticClass(), TEXT("Root"));
	Blueprint->WidgetTree->RootWidget = Root;

	UButton* Button = Blueprint->WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), FName(ButtonWidgetName));
	Button->bIsVariable = true;
	Root->AddChild(Button);

	UTextBlock* HiddenText = Blueprint->WidgetTree->ConstructWidget<UTextBlock>(
		UTextBlock::StaticClass(), FName(HiddenTextName));
	HiddenText->bIsVariable = false;
	Root->AddChild(HiddenText);

	UEdGraph* EventGraph = FBlueprintEditorUtils::CreateNewGraph(
		Blueprint, FName(EventGraphName), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	FBlueprintEditorUtils::AddUbergraphPage(Blueprint, EventGraph);

	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	return Blueprint;
}

UBlueprint* CreateActorFixture(UPackage*& OutPackage, const TCHAR* AssetName)
{
	FString OwnedPackageName;
	OutPackage = CreateCortexGraphTestPackage(AssetName, OwnedPackageName);
	return FKismetEditorUtilities::CreateBlueprint(
		ACortexGraphBoundEventTestActor::StaticClass(), OutPackage, FName(AssetName), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
}

/** An empty, uncompiled Widget Blueprint with a widget tree. */
UWidgetBlueprint* CreateHostedWidgetBlueprint(UPackage*& OutPackage, const TCHAR* AssetName, UClass* ParentClass)
{
	FString OwnedPackageName;
	OutPackage = CreateCortexGraphTestPackage(AssetName, OwnedPackageName);
	UWidgetBlueprint* Blueprint = NewObject<UWidgetBlueprint>(
		OutPackage, UWidgetBlueprint::StaticClass(), FName(AssetName),
		RF_Public | RF_Standalone | RF_Transactional);
	Blueprint->ParentClass = ParentClass;
	Blueprint->WidgetTree = NewObject<UWidgetTree>(Blueprint, UWidgetTree::StaticClass(), TEXT("WidgetTree"));
	return Blueprint;
}

/** Adds the event graph and compiles. Call after the tree is built: adding the graph recompiles the skeleton. */
void AddEventGraphAndCompile(UBlueprint* Blueprint)
{
	UEdGraph* EventGraph = FBlueprintEditorUtils::CreateNewGraph(
		Blueprint, FName(EventGraphName), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	FBlueprintEditorUtils::AddUbergraphPage(Blueprint, EventGraph);
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
}

/** Adds an event dispatcher the way the Blueprint editor does: a delegate variable plus its signature graph. */
void AddDispatcher(UBlueprint* Blueprint, const FName Name)
{
	FEdGraphPinType DelegateType;
	DelegateType.PinCategory = UEdGraphSchema_K2::PC_MCDelegate;
	FBlueprintEditorUtils::AddMemberVariable(Blueprint, Name, DelegateType);

	const UEdGraphSchema_K2* Schema = GetDefault<UEdGraphSchema_K2>();
	UEdGraph* Signature = FBlueprintEditorUtils::CreateNewGraph(
		Blueprint, Name, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	Schema->CreateDefaultNodesForGraph(*Signature);
	Schema->CreateFunctionGraphTerminators(*Signature, static_cast<UClass*>(nullptr));
	Schema->AddExtraFunctionFlags(Signature, FUNC_BlueprintCallable | FUNC_BlueprintEvent | FUNC_Public);
	Schema->MarkFunctionEntryAsEditable(Signature, true);
	Blueprint->DelegateSignatureGraphs.Add(Signature);
}

void RegisterGraphDomain(FCortexCommandRouter& Router)
{
	Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.1"), MakeShared<FCortexGraphCommandHandler>());
}

UEdGraph* FindEventGraph(UBlueprint* Blueprint)
{
	return Blueprint != nullptr ? FBlueprintEditorUtils::FindEventGraph(Blueprint) : nullptr;
}

UEdGraphNode* FindNodeByName(UEdGraph* Graph, const FString& NodeId)
{
	if (Graph == nullptr)
	{
		return nullptr;
	}
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (Node != nullptr && Node->GetName() == NodeId)
		{
			return Node;
		}
	}
	return nullptr;
}

TSharedPtr<FJsonObject> BoundEventParams(const FString& ComponentName, const FString& DelegateName)
{
	TSharedPtr<FJsonObject> NodeParams = MakeShared<FJsonObject>();
	NodeParams->SetStringField(TEXT("component_name"), ComponentName);
	NodeParams->SetStringField(TEXT("delegate_name"), DelegateName);
	return NodeParams;
}

FCortexCommandResult AddBoundEvent(
	FCortexCommandRouter& Router,
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& NodeParams,
	const FString& GraphName = FString(EventGraphName))
{
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Params->SetStringField(TEXT("node_class"), TEXT("K2Node_ComponentBoundEvent"));
	Params->SetStringField(TEXT("graph_name"), GraphName);
	if (NodeParams.IsValid())
	{
		Params->SetObjectField(TEXT("params"), NodeParams);
	}
	return Router.Execute(TEXT("graph.add_node"), Params);
}

/** The serialized readback of one node through graph.search_nodes. */
TSharedPtr<FJsonObject> SearchNode(
	FCortexCommandRouter& Router,
	UBlueprint* Blueprint,
	const FString& NodeId,
	const FString& GraphName = FString(EventGraphName))
{
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Params->SetStringField(TEXT("graph_name"), GraphName);
	const FCortexCommandResult Result = Router.Execute(TEXT("graph.search_nodes"), Params);
	if (!Result.bSuccess || !Result.Data.IsValid())
	{
		return nullptr;
	}
	const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
	if (!Result.Data->TryGetArrayField(TEXT("results"), Nodes) || Nodes == nullptr)
	{
		return nullptr;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Nodes)
	{
		const TSharedPtr<FJsonObject> Node = Value.IsValid() ? Value->AsObject() : nullptr;
		if (Node.IsValid() && Node->GetStringField(TEXT("node_id")) == NodeId)
		{
			return Node;
		}
	}
	return nullptr;
}

TSharedPtr<FJsonObject> GraphPatchTarget(UEdGraph* Graph, const TCHAR* GraphKind)
{
	TSharedPtr<FJsonObject> GraphRef = MakeShared<FJsonObject>();
	GraphRef->SetStringField(TEXT("graph_guid"), Graph->GraphGuid.ToString());
	GraphRef->SetStringField(TEXT("graph_kind"), GraphKind);
	TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
	Target->SetObjectField(TEXT("graph_ref"), GraphRef);
	return Target;
}

TSharedPtr<FJsonObject> BuildPatch(
	UBlueprint* Blueprint,
	UEdGraph* Graph,
	const TCHAR* PatchId,
	const FString& ComponentName,
	const FString& DelegateName)
{
	TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
	Node->SetStringField(TEXT("client_id"), TEXT("bound"));
	Node->SetStringField(TEXT("node_class"), TEXT("K2Node_ComponentBoundEvent"));
	Node->SetObjectField(TEXT("params"), BoundEventParams(ComponentName, DelegateName));

	TSharedPtr<FJsonObject> Request = MakeShared<FJsonObject>();
	Request->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Request->SetStringField(TEXT("patch_id"), PatchId);
	Request->SetObjectField(TEXT("target"), GraphPatchTarget(Graph, TEXT("ubergraph")));
	Request->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(Blueprint));
	Request->SetArrayField(TEXT("nodes"), { MakeShared<FJsonValueObject>(Node) });
	Request->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
	Request->SetArrayField(TEXT("pin_updates"), TArray<TSharedPtr<FJsonValue>>());
	Request->SetBoolField(TEXT("dry_run"), true);
	Request->SetBoolField(TEXT("compile"), false);
	Request->SetBoolField(TEXT("save"), false);
	Request->SetBoolField(TEXT("allow_noop"), false);
	return Request;
}

bool RoutePreviewAndApply(
	FCortexCommandRouter& Router,
	const TSharedPtr<FJsonObject>& Request,
	FCortexCommandResult& OutPreview,
	FCortexCommandResult& OutApplied)
{
	Request->SetBoolField(TEXT("dry_run"), true);
	Request->RemoveField(TEXT("expected_validation_hash"));
	OutPreview = Router.Execute(TEXT("graph.apply_patch"), Request);
	if (!OutPreview.bSuccess || !OutPreview.Data.IsValid())
	{
		return false;
	}
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetStringField(TEXT("expected_validation_hash"), OutPreview.Data->GetStringField(TEXT("validation_hash")));
	OutApplied = Router.Execute(TEXT("graph.apply_patch"), Request);
	return OutApplied.bSuccess;
}

void TestConfiguredBoundEvent(
	FAutomationTestBase& Test,
	UEdGraphNode* Node,
	const FString& ComponentName,
	const FString& DelegateName)
{
	const UK2Node_ComponentBoundEvent* BoundEvent = Cast<UK2Node_ComponentBoundEvent>(Node);
	if (!Test.TestNotNull(FString::Printf(TEXT("node '%s' is a component-bound event"), Node ? *Node->GetName() : TEXT("<null>")), BoundEvent))
	{
		return;
	}
	Test.TestEqual(TEXT("component property name"), BoundEvent->ComponentPropertyName.ToString(), ComponentName);
	Test.TestEqual(TEXT("delegate property name"), BoundEvent->DelegatePropertyName.ToString(), DelegateName);
	const FMulticastDelegateProperty* TargetDelegate = BoundEvent->GetTargetDelegateProperty();
	if (Test.TestNotNull(TEXT("delegate property resolves"), TargetDelegate) && TargetDelegate->SignatureFunction != nullptr)
	{
		Test.TestEqual(TEXT("event reference names the delegate signature"),
			BoundEvent->EventReference.GetMemberName(), TargetDelegate->SignatureFunction->GetFName());
	}
	Test.TestNotNull(TEXT("then pin allocated"), BoundEvent->FindPin(UEdGraphSchema_K2::PN_Then, EGPD_Output));
	Test.TestNotNull(TEXT("delegate output pin allocated"), BoundEvent->FindPin(UK2Node_Event::DelegateOutputName, EGPD_Output));
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphComponentBoundEventTest,
	"Cortex.Graph.ComponentBoundEvent",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphComponentBoundEventTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphComponentBoundEventTest;

	FCortexCommandRouter Router;
	RegisterGraphDomain(Router);

	// ── Contract ─────────────────────────────────────────────────────────────
	{
		TSharedPtr<FJsonObject> Describe = MakeShared<FJsonObject>();
		Describe->SetStringField(TEXT("node_class"), TEXT("K2Node_ComponentBoundEvent"));
		const FCortexCommandResult Described = Router.Execute(TEXT("graph.describe_node"), Describe);
		if (TestTrue(FString::Printf(TEXT("ComponentBoundEvent describes: %s"), *Described.ErrorMessage), Described.bSuccess))
		{
			TestTrue(TEXT("supported"), Described.Data->GetBoolField(TEXT("supported")));
			TestEqual(TEXT("canonical class"), Described.Data->GetStringField(TEXT("node_class")), FString(TEXT("K2Node_ComponentBoundEvent")));
			TestTrue(TEXT("component_name is required"),
				Described.Data->GetArrayField(TEXT("required_params")).ContainsByPredicate([](const TSharedPtr<FJsonValue>& Value)
				{
					return Value.IsValid() && Value->AsObject().IsValid()
						&& Value->AsObject()->GetStringField(TEXT("name")) == TEXT("component_name");
				}));
			TestTrue(TEXT("delegate_name is required"),
				Described.Data->GetArrayField(TEXT("required_params")).ContainsByPredicate([](const TSharedPtr<FJsonValue>& Value)
				{
					return Value.IsValid() && Value->AsObject().IsValid()
						&& Value->AsObject()->GetStringField(TEXT("name")) == TEXT("delegate_name");
				}));
			TestTrue(TEXT("prerequisites name the widget variable repair"),
				Described.Data->GetStringField(TEXT("prerequisites")).Contains(TEXT("umg.set_widget_variable")));
		}

		TSharedPtr<FJsonObject> DescribeActorBound = MakeShared<FJsonObject>();
		DescribeActorBound->SetStringField(TEXT("node_class"), TEXT("K2Node_ActorBoundEvent"));
		const FCortexCommandResult ActorBoundDescribed = Router.Execute(TEXT("graph.describe_node"), DescribeActorBound);
		TestFalse(TEXT("ActorBoundEvent is not authorable"), ActorBoundDescribed.bSuccess);
		TestTrue(TEXT("ActorBoundEvent refusal explains the level actor requirement"),
			ActorBoundDescribed.ErrorMessage.Contains(TEXT("level actor")));
	}

	// ── Widget route: designer UButton variable + OnClicked ──────────────────
	{
		UPackage* Package = nullptr;
		UWidgetBlueprint* WidgetBlueprint = CreateWidgetFixture(Package, TEXT("WBP_CortexBoundEvent"));
		if (!TestNotNull(TEXT("widget fixture created"), WidgetBlueprint))
		{
			return false;
		}
		TestTrue(TEXT("widget fixture compiles"), WidgetBlueprint->Status.GetValue() != EBlueprintStatus::BS_Error);
		UEdGraph* EventGraph = FindEventGraph(WidgetBlueprint);
		if (!TestNotNull(TEXT("widget fixture has an event graph"), EventGraph))
		{
			Cleanup(Package, WidgetBlueprint);
			return false;
		}
		const int32 NodeCountBefore = EventGraph->Nodes.Num();

		const FCortexCommandResult Added = AddBoundEvent(
			Router, WidgetBlueprint, BoundEventParams(ButtonWidgetName, TEXT("OnClicked")));
		if (TestTrue(FString::Printf(TEXT("widget component-bound event is created: %s"), *Added.ErrorMessage), Added.bSuccess))
		{
			const FString NodeId = Added.Data->GetStringField(TEXT("node_id"));
			TestEqual(TEXT("response class"), Added.Data->GetStringField(TEXT("class")), FString(TEXT("K2Node_ComponentBoundEvent")));
			TestEqual(TEXT("response component_name"), Added.Data->GetStringField(TEXT("component_name")), FString(ButtonWidgetName));
			TestEqual(TEXT("response delegate_name"), Added.Data->GetStringField(TEXT("delegate_name")), FString(TEXT("OnClicked")));
			TestEqual(TEXT("exactly one node was added"), EventGraph->Nodes.Num(), NodeCountBefore + 1);

			UEdGraphNode* Node = FindNodeByName(EventGraph, NodeId);
			TestConfiguredBoundEvent(*this, Node, ButtonWidgetName, TEXT("OnClicked"));

			// Serialized readback publishes the binding without parsing the title.
			const TSharedPtr<FJsonObject> Readback = SearchNode(Router, WidgetBlueprint, NodeId);
			if (TestTrue(TEXT("the bound event reads back through search_nodes"), Readback.IsValid()))
			{
				TestEqual(TEXT("serialized component_name"), Readback->GetStringField(TEXT("component_name")), FString(ButtonWidgetName));
				TestEqual(TEXT("serialized delegate_name"), Readback->GetStringField(TEXT("delegate_name")), FString(TEXT("OnClicked")));
			}

			// The engine's duplicate guard: the same component/delegate binding exists once.
			const int32 CountBeforeDuplicate = EventGraph->Nodes.Num();
			const FCortexCommandResult Duplicate = AddBoundEvent(
				Router, WidgetBlueprint, BoundEventParams(ButtonWidgetName, TEXT("OnClicked")));
			TestFalse(TEXT("a duplicate binding is refused"), Duplicate.bSuccess);
			TestEqual(TEXT("duplicate refusal is INVALID_OPERATION"), Duplicate.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
			TestTrue(TEXT("duplicate refusal names the existing node"), Duplicate.ErrorMessage.Contains(NodeId));
			TestEqual(TEXT("duplicate refusal adds nothing"), EventGraph->Nodes.Num(), CountBeforeDuplicate);
		}

		// ── Unconfigured and invalid requests leave the graph unchanged ──────
		const int32 Baseline = EventGraph->Nodes.Num();
		auto ExpectRefusal = [&](const TCHAR* Label, const TSharedPtr<FJsonObject>& NodeParams, const FString& Field, const TCHAR* MessageNeedle)
		{
			const FCortexCommandResult Result = AddBoundEvent(Router, WidgetBlueprint, NodeParams);
			TestFalse(FString::Printf(TEXT("%s is refused"), Label), Result.bSuccess);
			TestEqual(FString::Printf(TEXT("%s is INVALID_FIELD"), Label), Result.ErrorCode, FString(CortexErrorCodes::InvalidField));
			if (Result.ErrorDetails.IsValid())
			{
				TestEqual(FString::Printf(TEXT("%s names the field"), Label), Result.ErrorDetails->GetStringField(TEXT("field")), Field);
			}
			if (MessageNeedle != nullptr)
			{
				TestTrue(FString::Printf(TEXT("%s message names '%s'"), Label, MessageNeedle),
					Result.ErrorMessage.Contains(MessageNeedle));
			}
			TestEqual(FString::Printf(TEXT("%s adds nothing"), Label), EventGraph->Nodes.Num(), Baseline);
		};

		ExpectRefusal(TEXT("an unconfigured component-bound event"), nullptr, TEXT("params.component_name"), TEXT("params.component_name"));

		TSharedPtr<FJsonObject> ExtraParams = BoundEventParams(ButtonWidgetName, TEXT("OnClicked"));
		ExtraParams->SetStringField(TEXT("function_name"), TEXT("Actor.ReceiveBeginPlay"));
		ExpectRefusal(TEXT("an extra construction parameter"), ExtraParams, TEXT("params.function_name"), TEXT("component_name"));

		ExpectRefusal(TEXT("an unknown component"), BoundEventParams(TEXT("NoSuchWidget"), TEXT("OnClicked")),
			TEXT("params.component_name"), TEXT("NoSuchWidget"));
		ExpectRefusal(TEXT("a non-variable designer widget"), BoundEventParams(HiddenTextName, TEXT("OnClicked")),
			TEXT("params.component_name"), TEXT("umg.set_widget_variable"));
		ExpectRefusal(TEXT("an unknown delegate"), BoundEventParams(ButtonWidgetName, TEXT("NoSuchDelegate")),
			TEXT("params.delegate_name"), TEXT("NoSuchDelegate"));

		Cleanup(Package, WidgetBlueprint);
	}

	// ── Native route: inherited component property + engine sparse delegate ──
	{
		UPackage* Package = nullptr;
		UBlueprint* Blueprint = CreateActorFixture(Package, TEXT("BP_CortexBoundEventNative"));
		if (!TestNotNull(TEXT("native fixture Blueprint created"), Blueprint))
		{
			return false;
		}
		UEdGraph* EventGraph = FindEventGraph(Blueprint);
		if (!TestNotNull(TEXT("native fixture has an event graph"), EventGraph))
		{
			Cleanup(Package, Blueprint);
			return false;
		}
		const int32 NodeCountBefore = EventGraph->Nodes.Num();

		const FCortexCommandResult Added = AddBoundEvent(
			Router, Blueprint, BoundEventParams(TEXT("Collision"), TEXT("OnComponentBeginOverlap")));
		if (TestTrue(FString::Printf(TEXT("native component-bound event is created: %s"), *Added.ErrorMessage), Added.bSuccess))
		{
			UEdGraphNode* Node = FindNodeByName(EventGraph, Added.Data->GetStringField(TEXT("node_id")));
			TestConfiguredBoundEvent(*this, Node, TEXT("Collision"), TEXT("OnComponentBeginOverlap"));
			if (const UK2Node_ComponentBoundEvent* BoundEvent = Cast<UK2Node_ComponentBoundEvent>(Node))
			{
				TestNotNull(TEXT("the delegate signature allocates SweepResult"),
					BoundEvent->FindPin(TEXT("SweepResult"), EGPD_Output));
				TestNotNull(TEXT("the delegate signature allocates OtherActor"),
					BoundEvent->FindPin(TEXT("OtherActor"), EGPD_Output));
			}
		}
		TestEqual(TEXT("exactly one native node was added"), EventGraph->Nodes.Num(), NodeCountBefore + 1);

		const int32 Baseline = EventGraph->Nodes.Num();
		auto ExpectNativeRefusal = [&](const TCHAR* Label, const TSharedPtr<FJsonObject>& NodeParams, const FString& Field, const TCHAR* MessageNeedle)
		{
			const FCortexCommandResult Result = AddBoundEvent(Router, Blueprint, NodeParams);
			TestFalse(FString::Printf(TEXT("%s is refused"), Label), Result.bSuccess);
			TestEqual(FString::Printf(TEXT("%s is INVALID_FIELD"), Label), Result.ErrorCode, FString(CortexErrorCodes::InvalidField));
			if (Result.ErrorDetails.IsValid())
			{
				TestEqual(FString::Printf(TEXT("%s names the field"), Label), Result.ErrorDetails->GetStringField(TEXT("field")), Field);
			}
			if (MessageNeedle != nullptr)
			{
				TestTrue(FString::Printf(TEXT("%s message names '%s'"), Label, MessageNeedle),
					Result.ErrorMessage.Contains(MessageNeedle));
			}
			TestEqual(FString::Printf(TEXT("%s adds nothing"), Label), EventGraph->Nodes.Num(), Baseline);
		};

		ExpectNativeRefusal(TEXT("a non-object property"), BoundEventParams(TEXT("NotAnObject"), TEXT("OnClicked")),
			TEXT("params.component_name"), TEXT("not an object property"));
		ExpectNativeRefusal(TEXT("a non-Blueprint-visible object property"), BoundEventParams(TEXT("HiddenComponent"), TEXT("OnAssignable")),
			TEXT("params.component_name"), TEXT("not Blueprint-visible"));
		ExpectNativeRefusal(TEXT("a non-BlueprintAssignable delegate"), BoundEventParams(TEXT("TestComponent"), TEXT("OnNotAssignable")),
			TEXT("params.delegate_name"), TEXT("BlueprintAssignable"));

		// The same native component class supplies a bindable delegate.
		const FCortexCommandResult Assignable = AddBoundEvent(
			Router, Blueprint, BoundEventParams(TEXT("TestComponent"), TEXT("OnAssignable")));
		TestTrue(FString::Printf(TEXT("a native BlueprintAssignable delegate binds: %s"), *Assignable.ErrorMessage), Assignable.bSuccess);

		// Bound events are ubergraph-only: a function graph target is refused before mutation.
		UEdGraph* FunctionGraph = FBlueprintEditorUtils::CreateNewGraph(
			Blueprint, TEXT("BoundEventFunction"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		FBlueprintEditorUtils::AddFunctionGraph<UClass>(Blueprint, FunctionGraph, true, nullptr);
		const int32 FunctionNodeCount = FunctionGraph->Nodes.Num();
		// A binding not yet present in the Blueprint, so only the graph-kind rule can refuse it.
		const FCortexCommandResult FunctionRefused = AddBoundEvent(
			Router, Blueprint, BoundEventParams(TEXT("TestComponent"), TEXT("OnAssignable")), TEXT("BoundEventFunction"));
		TestFalse(TEXT("a function graph refuses a component-bound event"), FunctionRefused.bSuccess);
		TestEqual(TEXT("the graph-kind refusal is INVALID_OPERATION"), FunctionRefused.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
		TestTrue(TEXT("the refusal names the ubergraph rule"), FunctionRefused.ErrorMessage.Contains(TEXT("ubergraph")));
		TestEqual(TEXT("the function graph adds nothing"), FunctionGraph->Nodes.Num(), FunctionNodeCount);

		// Actor-bound events cannot be addressed by an asset path; add_node refuses instead of
		// minting the unconfigured "None (None)" node.
		{
			TSharedPtr<FJsonObject> ActorBoundParams = MakeShared<FJsonObject>();
			ActorBoundParams->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
			ActorBoundParams->SetStringField(TEXT("node_class"), TEXT("K2Node_ActorBoundEvent"));
			ActorBoundParams->SetStringField(TEXT("graph_name"), EventGraphName);
			const int32 CountBefore = EventGraph->Nodes.Num();
			const FCortexCommandResult ActorBoundRefused = Router.Execute(TEXT("graph.add_node"), ActorBoundParams);
			TestFalse(TEXT("add_node refuses an actor-bound event"), ActorBoundRefused.bSuccess);
			TestEqual(TEXT("the actor-bound refusal is INVALID_FIELD"), ActorBoundRefused.ErrorCode, FString(CortexErrorCodes::InvalidField));
			TestTrue(TEXT("the actor-bound refusal explains the level actor requirement"),
				ActorBoundRefused.ErrorMessage.Contains(TEXT("level actor")));
			TestEqual(TEXT("the actor-bound refusal adds nothing"), EventGraph->Nodes.Num(), CountBefore);
		}

		Cleanup(Package, Blueprint);
	}

	// ── apply_patch: family, readback, replay and duplicate refusal ──────────
	{
		UPackage* Package = nullptr;
		UWidgetBlueprint* WidgetBlueprint = CreateWidgetFixture(Package, TEXT("WBP_CortexBoundEventPatch"));
		if (!TestNotNull(TEXT("patch fixture created"), WidgetBlueprint))
		{
			return false;
		}
		UEdGraph* EventGraph = FindEventGraph(WidgetBlueprint);
		if (!TestNotNull(TEXT("patch fixture has an event graph"), EventGraph))
		{
			Cleanup(Package, WidgetBlueprint);
			return false;
		}
		const int32 NodeCountBefore = EventGraph->Nodes.Num();

		TSharedPtr<FJsonObject> Request = BuildPatch(
			WidgetBlueprint, EventGraph, TEXT("00000000-0000-0000-0000-000000372001"),
			ButtonWidgetName, TEXT("OnClicked"));
		FCortexCommandResult Preview;
		FCortexCommandResult Applied;
		if (TestTrue(FString::Printf(TEXT("apply_patch preview succeeds: %s"), *Preview.ErrorMessage),
			RoutePreviewAndApply(Router, Request, Preview, Applied)))
		{
			TestEqual(TEXT("apply readback matches"), Applied.Data->GetStringField(TEXT("readback_status")), FString(TEXT("matched")));
			TestEqual(TEXT("apply creates exactly one node"), EventGraph->Nodes.Num(), NodeCountBefore + 1);
			const TSharedPtr<FJsonObject>* Mappings = nullptr;
			FString NodeGuidText;
			if (Applied.Data->TryGetObjectField(TEXT("node_mappings"), Mappings) && Mappings != nullptr
				&& (*Mappings)->TryGetStringField(TEXT("bound"), NodeGuidText))
			{
				UEdGraphNode* Node = nullptr;
				for (UEdGraphNode* Candidate : EventGraph->Nodes)
				{
					if (Candidate != nullptr && Candidate->NodeGuid.ToString() == NodeGuidText)
					{
						Node = Candidate;
					}
				}
				TestConfiguredBoundEvent(*this, Node, ButtonWidgetName, TEXT("OnClicked"));
			}
			else
			{
				AddError(TEXT("apply_patch did not publish the bound node mapping"));
			}

			// Idempotent replay with the same patch id reuses the node and reports unchanged.
			Request->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(WidgetBlueprint));
			FCortexCommandResult ReplayPreview;
			FCortexCommandResult ReplayApplied;
			if (TestTrue(FString::Printf(TEXT("replay preview succeeds: %s"), *ReplayPreview.ErrorMessage),
				RoutePreviewAndApply(Router, Request, ReplayPreview, ReplayApplied)))
			{
				TestEqual(TEXT("replay reports unchanged"),
					ReplayApplied.Data->GetStringField(TEXT("apply_status")), FString(TEXT("unchanged")));
				TestEqual(TEXT("replay keeps one bound node"), EventGraph->Nodes.Num(), NodeCountBefore + 1);
			}

			// A replay that changes the binding must not silently reuse the existing node: the
			// component/delegate pair is part of the planned identity.
			TSharedPtr<FJsonObject> RetargetedRequest = BuildPatch(
				WidgetBlueprint, EventGraph, TEXT("00000000-0000-0000-0000-000000372001"),
				ButtonWidgetName, TEXT("OnPressed"));
			RetargetedRequest->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(WidgetBlueprint));
			const FCortexCommandResult Retargeted = Router.Execute(TEXT("graph.apply_patch"), RetargetedRequest);
			TestFalse(TEXT("a replay that changes the binding is refused"), Retargeted.bSuccess);
			TestTrue(FString::Printf(TEXT("the retargeted replay names the symbol mismatch: %s"), *Retargeted.ErrorMessage),
				Retargeted.ErrorMessage.Contains(TEXT("symbol mismatch")));
			TestEqual(TEXT("the retargeted replay adds nothing"), EventGraph->Nodes.Num(), NodeCountBefore + 1);

			// A different patch id for the same binding is a new identity: the duplicate guard refuses it.
			TSharedPtr<FJsonObject> DuplicateRequest = BuildPatch(
				WidgetBlueprint, EventGraph, TEXT("00000000-0000-0000-0000-000000372002"),
				ButtonWidgetName, TEXT("OnClicked"));
			const FCortexCommandResult Duplicate = Router.Execute(TEXT("graph.apply_patch"), DuplicateRequest);
			TestFalse(TEXT("a patch duplicate binding is refused"), Duplicate.bSuccess);
			TestEqual(TEXT("the patch duplicate is INVALID_OPERATION"), Duplicate.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
			TestTrue(TEXT("the patch duplicate message names the existing binding"),
				Duplicate.ErrorMessage.Contains(TEXT("already binds")));
			TestEqual(TEXT("the refused duplicate adds nothing"), EventGraph->Nodes.Num(), NodeCountBefore + 1);

			// Two new nodes in one patch binding the same pair would create a double binding the
			// live-graph duplicate search cannot see; the planned-binding set refuses the second.
			TSharedPtr<FJsonObject> IntraPatchRequest = BuildPatch(
				WidgetBlueprint, EventGraph, TEXT("00000000-0000-0000-0000-000000372004"),
				ButtonWidgetName, TEXT("OnPressed"));
			TSharedPtr<FJsonObject> SecondNode = MakeShared<FJsonObject>();
			SecondNode->SetStringField(TEXT("client_id"), TEXT("bound_b"));
			SecondNode->SetStringField(TEXT("node_class"), TEXT("K2Node_ComponentBoundEvent"));
			SecondNode->SetObjectField(TEXT("params"), BoundEventParams(ButtonWidgetName, TEXT("OnPressed")));
			TArray<TSharedPtr<FJsonValue>> IntraPatchNodes = IntraPatchRequest->GetArrayField(TEXT("nodes"));
			IntraPatchNodes.Add(MakeShared<FJsonValueObject>(SecondNode));
			IntraPatchRequest->SetArrayField(TEXT("nodes"), IntraPatchNodes);
			const FCortexCommandResult IntraPatchDuplicate = Router.Execute(TEXT("graph.apply_patch"), IntraPatchRequest);
			TestFalse(TEXT("two nodes binding the same pair in one patch are refused"), IntraPatchDuplicate.bSuccess);
			TestEqual(TEXT("the intra-patch duplicate is INVALID_OPERATION"), IntraPatchDuplicate.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
			TestTrue(TEXT("the intra-patch duplicate names the pair"),
				IntraPatchDuplicate.ErrorMessage.Contains(TEXT("another new node in this patch")));
			TestEqual(TEXT("the refused intra-patch duplicate adds nothing"), EventGraph->Nodes.Num(), NodeCountBefore + 1);

			// A bad delegate is refused at preview before any mutation.
			TSharedPtr<FJsonObject> BadRequest = BuildPatch(
				WidgetBlueprint, EventGraph, TEXT("00000000-0000-0000-0000-000000372003"),
				ButtonWidgetName, TEXT("NoSuchDelegate"));
			const FCortexCommandResult BadPreview = Router.Execute(TEXT("graph.apply_patch"), BadRequest);
			TestFalse(TEXT("a bad delegate patch is refused"), BadPreview.bSuccess);
			TestEqual(TEXT("the bad delegate patch is INVALID_FIELD"), BadPreview.ErrorCode, FString(CortexErrorCodes::InvalidField));
			TestEqual(TEXT("the refused patch adds nothing"), EventGraph->Nodes.Num(), NodeCountBefore + 1);
		}

		Cleanup(Package, WidgetBlueprint);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphComponentBoundEventChildWidgetTest,
	"Cortex.Graph.ComponentBoundEventChildWidget",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphComponentBoundEventChildWidgetTest::RunTest(const FString& Parameters)
{
	using namespace CortexGraphComponentBoundEventTest;

	const FName DelegateName(TEXT("OnPicked"));

	// The child Widget Blueprint declares its own event dispatcher.
	UPackage* ChildPackage = nullptr;
	UWidgetBlueprint* Child = CreateHostedWidgetBlueprint(
		ChildPackage, TEXT("WBP_CortexBoundEventChild"), UUserWidget::StaticClass());
	AddDispatcher(Child, DelegateName);
	FKismetEditorUtilities::CompileBlueprint(Child);

	// The host binds a native property typed UWidget to an instance of that child.
	UPackage* HostPackage = nullptr;
	UWidgetBlueprint* Host = CreateHostedWidgetBlueprint(
		HostPackage, TEXT("WBP_CortexBoundEventHost"), UCortexGraphBoundEventTestHostWidget::StaticClass());
	Host->WidgetTree->RootWidget = Host->WidgetTree->ConstructWidget<UWidget>(
		TSubclassOf<UWidget>(Child->GeneratedClass), TEXT("Child"));
	AddEventGraphAndCompile(Host);

	// A Widget Blueprint derived from the host inherits the tree and has none of its own.
	UPackage* DerivedPackage = nullptr;
	UWidgetBlueprint* Derived = CreateHostedWidgetBlueprint(
		DerivedPackage, TEXT("WBP_CortexBoundEventDerived"), Host->GeneratedClass);
	AddEventGraphAndCompile(Derived);

	FCortexCommandRouter Router;
	RegisterGraphDomain(Router);

	for (UWidgetBlueprint* Blueprint : { Host, Derived })
	{
		const FCortexCommandResult Added = AddBoundEvent(
			Router, Blueprint, BoundEventParams(TEXT("Child"), DelegateName.ToString()));
		if (!TestTrue(FString::Printf(TEXT("%s binds the child widget's dispatcher: %s"),
			*Blueprint->GetName(), *Added.ErrorMessage), Added.bSuccess))
		{
			continue;
		}
		const UK2Node_ComponentBoundEvent* Event = Cast<UK2Node_ComponentBoundEvent>(
			FindNodeByName(FindEventGraph(Blueprint), Added.Data->GetStringField(TEXT("node_id"))));
		if (!TestNotNull(TEXT("the bound event node exists"), Event))
		{
			continue;
		}
		TestTrue(TEXT("the delegate owner is the child widget class"),
			Event->DelegateOwnerClass.Get() == Child->GeneratedClass);

		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		TestTrue(TEXT("the Blueprint compiles without errors or warnings"), Blueprint->Status == BS_UpToDate);
		const UComponentDelegateBinding* Binding = Cast<UComponentDelegateBinding>(
			UBlueprintGeneratedClass::GetDynamicBindingObject(
				Blueprint->GeneratedClass, UComponentDelegateBinding::StaticClass()));
		TestTrue(TEXT("the compiled class binds Child.OnPicked"),
			Binding != nullptr && Binding->ComponentDelegateBindings.ContainsByPredicate(
				[DelegateName](const FBlueprintComponentDelegateBinding& Entry)
				{
					return Entry.ComponentPropertyName == TEXT("Child") && Entry.DelegatePropertyName == DelegateName;
				}));

		// The node this route creates is a live binding, so retire_entries has to recognise it as one.
		TSharedPtr<FJsonObject> GraphRef = MakeShared<FJsonObject>();
		GraphRef->SetStringField(TEXT("graph_guid"), FindEventGraph(Blueprint)->GraphGuid.ToString());
		TSharedPtr<FJsonObject> Source = MakeShared<FJsonObject>();
		Source->SetObjectField(TEXT("graph_ref"), GraphRef);
		Source->SetArrayField(TEXT("entry_node_guids"), { MakeShared<FJsonValueString>(Event->NodeGuid.ToString()) });
		TSharedPtr<FJsonObject> Migration = MakeShared<FJsonObject>();
		Migration->SetStringField(TEXT("op"), TEXT("retire_entries"));
		Migration->SetObjectField(TEXT("source"), Source);
		TSharedPtr<FJsonObject> Retire = MakeShared<FJsonObject>();
		Retire->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Retire->SetStringField(TEXT("patch_id"), TEXT("00000000-0000-0000-0000-000000474001"));
		Retire->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(Blueprint));
		Retire->SetArrayField(TEXT("nodes"), {});
		Retire->SetArrayField(TEXT("connections"), {});
		Retire->SetArrayField(TEXT("pin_updates"), {});
		Retire->SetBoolField(TEXT("dry_run"), true);
		Retire->SetBoolField(TEXT("compile"), false);
		Retire->SetBoolField(TEXT("save"), false);
		Retire->SetBoolField(TEXT("allow_noop"), false);
		Retire->SetObjectField(TEXT("migration"), Migration);
		const FCortexCommandResult Retired = Router.Execute(TEXT("graph.apply_patch"), Retire);
		TestTrue(FString::Printf(TEXT("%s previews the retirement of the child binding: %s"),
			*Blueprint->GetName(), *Retired.ErrorMessage), Retired.bSuccess);
	}

	const FCortexCommandResult Refused = AddBoundEvent(
		Router, Host, BoundEventParams(TEXT("Child"), TEXT("NoSuchDelegate")));
	TestFalse(TEXT("an unknown delegate is still refused"), Refused.bSuccess);
	TestTrue(TEXT("the refusal names the actual widget class"),
		Refused.ErrorMessage.Contains(Child->GeneratedClass->GetName()));

	Cleanup(DerivedPackage, Derived);
	Cleanup(HostPackage, Host);
	Cleanup(ChildPackage, Child);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
