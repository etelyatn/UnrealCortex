#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"
#include "Operations/CortexGraphPatchOps.h"
#include "CortexGraphCommandHandler.h"
#include "CortexAssetMutationGuard.h"
#include "Operations/CortexGraphPatchState.h"
#include "CortexGraphTestContentRoot.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameMode.h"
#include "EdGraph/EdGraph.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "UObject/GarbageCollection.h"
#include "Dom/JsonObject.h"
#include "K2Node_Composite.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_GenericCreateObject.h"
#include "EdGraphSchema_K2.h"
#include "Components/SceneComponent.h"
#include "Curves/CurveFloat.h"
#include "K2Node_Event.h"
#include "Tests/CortexGraphIssue277TestTypes.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS
namespace CortexGraphPatchApplyTest
{
static UBlueprint* MakeBlueprint(UPackage*& OutPackage, const TCHAR* Name = TEXT("BP_PatchApply_T07"))
{
	OutPackage = CreatePackage(*FString::Printf(TEXT("/Temp/%s"), Name));
	return FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(), OutPackage, FName(Name), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
}

static TSharedPtr<FJsonObject> MakeRequest(UBlueprint* Blueprint, const int32 NodeCount = 1)
{
	EnsureCortexGraphTestTempContentRoot();
	TSharedPtr<FJsonObject> Request = MakeShared<FJsonObject>();
	Request->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Request->SetStringField(TEXT("patch_id"), TEXT("00000000-0000-0000-0000-000000000007"));
	TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> GraphRef = MakeShared<FJsonObject>();
	UEdGraph* Graph = Blueprint->UbergraphPages[0];
	GraphRef->SetStringField(TEXT("graph_guid"), Graph->GraphGuid.ToString());
	GraphRef->SetStringField(TEXT("graph_kind"), TEXT("ubergraph"));
	Target->SetObjectField(TEXT("graph_ref"), GraphRef);
	Request->SetObjectField(TEXT("target"), Target);
	Request->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(Blueprint));
	TArray<TSharedPtr<FJsonValue>> Nodes;
	for (int32 Index = 0; Index < NodeCount; ++Index)
	{
		TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
		Node->SetStringField(TEXT("client_id"), FString::Printf(TEXT("self%d"), Index));
		Node->SetStringField(TEXT("node_class"), TEXT("Self"));
		if (Index == 0)
		{
			TSharedPtr<FJsonObject> Position = MakeShared<FJsonObject>();
			Position->SetNumberField(TEXT("x"), 240);
			Position->SetNumberField(TEXT("y"), 120);
			Node->SetObjectField(TEXT("position"), Position);
		}
		Nodes.Add(MakeShared<FJsonValueObject>(Node));
	}
	Request->SetArrayField(TEXT("nodes"), Nodes);
	TArray<TSharedPtr<FJsonValue>> Empty;
	Request->SetArrayField(TEXT("connections"), Empty);
	Request->SetBoolField(TEXT("dry_run"), true);
	Request->SetBoolField(TEXT("compile"), false);
	Request->SetBoolField(TEXT("save"), false);
	Request->SetBoolField(TEXT("allow_noop"), false);
	return Request;
}

static void Cleanup(UPackage* Package, UBlueprint* Blueprint)
{
	if (GEditor && GEditor->Trans)
	{
		GEditor->Trans->Reset(FText::FromString(TEXT("CortexGraphPatchApplyTestCleanup")));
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
}
}

static int32 CountPinsNamed(const UEdGraphNode* Node, const FName Name)
{
	int32 Count = 0;
	if (Node)
	{
		for (const UEdGraphPin* Pin : Node->Pins)
		{
			Count += Pin && Pin->PinName == Name ? 1 : 0;
		}
	}
	return Count;
}

static UK2Node_Composite* AddComposite(UEdGraph* RootGraph)
{
	UK2Node_Composite* Composite = NewObject<UK2Node_Composite>(RootGraph);
	Composite->CreateNewGuid();
	RootGraph->AddNode(Composite, true, false);
	Composite->PostPlacedNewNode();
	return Composite;
}

static bool PrepareForApply(
	UBlueprint* Blueprint,
	const TSharedPtr<FJsonObject>& Request,
	FCortexGraphPreparedPatch& OutPrepared,
	FCortexCommandResult& OutError)
{
	FCortexGraphPreparedPatch Preview;
	if (!FCortexGraphPatchOps::Preflight(Blueprint, Request, Preview, OutError))
	{
		return false;
	}
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetStringField(TEXT("expected_validation_hash"), Preview.ValidationHash);
	return FCortexGraphPatchOps::Preflight(Blueprint, Request, OutPrepared, OutError);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchApplyBasicTest,
	"Cortex.Graph.Authoring.Apply.Basic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchApplyBasicTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CortexGraphPatchApplyTest::MakeBlueprint(Package);
	TestNotNull(TEXT("fixture Blueprint created"), Blueprint);
	if (!Blueprint) return false;

	TSharedPtr<FJsonObject> Request = CortexGraphPatchApplyTest::MakeRequest(Blueprint);
	FCortexGraphPreparedPatch Preview;
	FCortexCommandResult Error;
	TestTrue(FString::Printf(TEXT("preview succeeds: %s"), *Error.ErrorMessage),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Preview, Error));
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetStringField(TEXT("expected_validation_hash"), Preview.ValidationHash);
	FCortexGraphPreparedPatch Prepared;
	TestTrue(FString::Printf(TEXT("apply preflight succeeds: %s"), *Error.ErrorMessage),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Prepared, Error));
	const int32 NodesBefore = Blueprint->UbergraphPages[0]->Nodes.Num();
	TestTrue(FString::Printf(TEXT("prepared patch applies: %s"), *Error.ErrorMessage),
		FCortexGraphPatchOps::Apply(Blueprint, Prepared, Error));
	TestEqual(TEXT("apply adds exactly the planned node"), Blueprint->UbergraphPages[0]->Nodes.Num(), NodesBefore + 1);
	TestTrue(TEXT("apply transaction undoes"), GEditor && GEditor->UndoTransaction());
	TestEqual(TEXT("undo restores graph node count"), Blueprint->UbergraphPages[0]->Nodes.Num(), NodesBefore);
	TestTrue(TEXT("apply transaction redoes"), GEditor && GEditor->RedoTransaction());
	TestEqual(TEXT("redo reapplies graph node count"), Blueprint->UbergraphPages[0]->Nodes.Num(), NodesBefore + 1);
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	TestEqual(TEXT("applied graph survives garbage collection"), Blueprint->UbergraphPages[0]->Nodes.Num(), NodesBefore + 1);

	FCortexAssetMutationGuard::Block(Blueprint, TEXT("forced verification failure"));
	TestFalse(TEXT("blocked asset refuses a second graph mutation before side effects"),
		FCortexGraphPatchOps::Apply(Blueprint, Prepared, Error));
	TestEqual(TEXT("blocked mutation preserves graph nodes"), Blueprint->UbergraphPages[0]->Nodes.Num(), NodesBefore + 1);
	TestTrue(TEXT("blocked asset remains readable"),
		FCortexGraphPatchState::ComputeFingerprint(Blueprint).IsValid());
	TSharedPtr<FJsonObject> GuardedParams = MakeShared<FJsonObject>();
	GuardedParams->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	FCortexGraphCommandHandler GraphHandler;
	TestFalse(TEXT("normal graph mutation dispatch refuses blocked asset"),
		GraphHandler.Execute(TEXT("add_node"), GuardedParams).bSuccess);
	TestTrue(TEXT("normal graph read dispatch remains available"),
		GraphHandler.Execute(TEXT("list_graphs"), GuardedParams).bSuccess);
	CortexGraphPatchApplyTest::Cleanup(Package, Blueprint);
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchApplyRecoveryTest,
	"Cortex.Graph.Authoring.Apply.Recovery",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchApplyRecoveryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CortexGraphPatchApplyTest::MakeBlueprint(Package, TEXT("BP_PatchApplyRecovery_T07"));
	TestNotNull(TEXT("recovery fixture Blueprint created"), Blueprint);
	if (!Blueprint) return false;

	UPackage* SentinelPackage = CreatePackage(TEXT("/Temp/BP_PatchApplyRecovery_Sentinel_T07"));
	SentinelPackage->MarkPackageDirty();
	const FString FingerprintBefore = FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash"));
	TSharedPtr<FJsonObject> Request = CortexGraphPatchApplyTest::MakeRequest(Blueprint, 2);
	const TArray<TSharedPtr<FJsonValue>>& RecoveryNodes = Request->GetArrayField(TEXT("nodes"));
	TSharedPtr<FJsonObject> RecoveryCall = RecoveryNodes[0]->AsObject();
	RecoveryCall->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
	TSharedPtr<FJsonObject> CallParams = MakeShared<FJsonObject>();
	CallParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	RecoveryCall->SetObjectField(TEXT("params"), CallParams);
	TSharedPtr<FJsonObject> Defaults = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> StringLiteral = MakeShared<FJsonObject>();
	StringLiteral->SetStringField(TEXT("kind"), TEXT("string"));
	StringLiteral->SetStringField(TEXT("value"), TEXT("recovery"));
	Defaults->SetObjectField(TEXT("InString"), StringLiteral);
	RecoveryCall->SetObjectField(TEXT("defaults"), Defaults);
	TSharedPtr<FJsonObject> RecoverySecondCall = RecoveryNodes[1]->AsObject();
	RecoverySecondCall->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
	TSharedPtr<FJsonObject> SecondCallParams = MakeShared<FJsonObject>();
	SecondCallParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	RecoverySecondCall->SetObjectField(TEXT("params"), SecondCallParams);
	TSharedPtr<FJsonObject> Connection = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> From = MakeShared<FJsonObject>();
	From->SetStringField(TEXT("client_id"), TEXT("self0"));
	From->SetStringField(TEXT("pin"), TEXT("then"));
	TSharedPtr<FJsonObject> To = MakeShared<FJsonObject>();
	To->SetStringField(TEXT("client_id"), TEXT("self1"));
	To->SetStringField(TEXT("pin"), TEXT("execute"));
	Connection->SetObjectField(TEXT("from"), From);
	Connection->SetObjectField(TEXT("to"), To);
	TArray<TSharedPtr<FJsonValue>> Connections;
	Connections.Add(MakeShared<FJsonValueObject>(Connection));
	Request->SetArrayField(TEXT("connections"), Connections);
	FCortexGraphPreparedPatch Preview;
	FCortexCommandResult Error;
	TestTrue(FString::Printf(TEXT("recovery preview succeeds: %s"), *Error.ErrorMessage),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Preview, Error));
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetStringField(TEXT("expected_validation_hash"), Preview.ValidationHash);
	FCortexGraphPreparedPatch Prepared;
	TestTrue(FString::Printf(TEXT("recovery apply preflight succeeds: %s"), *Error.ErrorMessage),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Prepared, Error));
	FCortexGraphPatchOps::SetApplyFaultPointForTesting(TEXT("first_default"));
	TestFalse(TEXT("fault after first default fails application"),
		FCortexGraphPatchOps::Apply(Blueprint, Prepared, Error));
	FCortexGraphPatchOps::ClearApplyFaultPointForTesting();
	TestEqual(TEXT("default fault restores exact authoring fingerprint"),
		FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash")), FingerprintBefore);
	Request->SetBoolField(TEXT("dry_run"), true);
	Request->RemoveField(TEXT("expected_validation_hash"));
	TestTrue(TEXT("post-default recovery preview succeeds"),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Preview, Error));
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetStringField(TEXT("expected_validation_hash"), Preview.ValidationHash);
	TestTrue(TEXT("post-default recovery apply preflight succeeds"),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Prepared, Error));
	FCortexGraphPatchOps::SetApplyFaultPointForTesting(TEXT("layout"));
	TestFalse(TEXT("fault after layout fails application"),
		FCortexGraphPatchOps::Apply(Blueprint, Prepared, Error));
	FCortexGraphPatchOps::ClearApplyFaultPointForTesting();
	TestEqual(TEXT("layout fault restores exact authoring fingerprint"),
		FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash")), FingerprintBefore);
	FCortexGraphPreparedPatch LayoutPreview;
	Request->SetBoolField(TEXT("dry_run"), true);
	Request->RemoveField(TEXT("expected_validation_hash"));
	TestTrue(TEXT("post-layout recovery preview succeeds"),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, LayoutPreview, Error));
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetStringField(TEXT("expected_validation_hash"), LayoutPreview.ValidationHash);
	TestTrue(TEXT("post-layout recovery apply preflight succeeds"),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Prepared, Error));
	FCortexGraphPatchOps::SetApplyFaultPointForTesting(TEXT("first_link"));
	TestFalse(TEXT("fault after first link fails application"),
		FCortexGraphPatchOps::Apply(Blueprint, Prepared, Error));
	FCortexGraphPatchOps::ClearApplyFaultPointForTesting();
	TestEqual(TEXT("link fault restores exact authoring fingerprint"),
		FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash")), FingerprintBefore);
	Request->SetBoolField(TEXT("dry_run"), true);
	Request->RemoveField(TEXT("expected_validation_hash"));
	TestTrue(TEXT("post-link recovery preview succeeds"),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Preview, Error));
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetStringField(TEXT("expected_validation_hash"), Preview.ValidationHash);
	TestTrue(TEXT("post-link recovery apply preflight succeeds"),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Prepared, Error));

	FCortexGraphPatchOps::SetApplyFaultPointForTesting(TEXT("second_node"));
	TestFalse(TEXT("fault after second node fails application"),
		FCortexGraphPatchOps::Apply(Blueprint, Prepared, Error));
	FCortexGraphPatchOps::ClearApplyFaultPointForTesting();
	TestEqual(TEXT("fault recovery restores exact authoring fingerprint"),
		FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash")), FingerprintBefore);
	TestTrue(TEXT("fault recovery preserves unrelated dirty sentinel"), SentinelPackage->IsDirty());
	Request->SetBoolField(TEXT("dry_run"), true);
	Request->RemoveField(TEXT("expected_validation_hash"));
	TestTrue(TEXT("pre-verification-failure preview succeeds"),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Preview, Error));
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetStringField(TEXT("expected_validation_hash"), Preview.ValidationHash);
	TestTrue(TEXT("pre-verification-failure apply preflight succeeds"),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Prepared, Error));
	FCortexGraphPatchOps::SetApplyFaultPointForTesting(TEXT("verification_failure"));
	TestFalse(TEXT("forced recovery verification failure blocks the asset"),
		FCortexGraphPatchOps::Apply(Blueprint, Prepared, Error));
	FCortexGraphPatchOps::ClearApplyFaultPointForTesting();
	TestTrue(TEXT("blocked asset remains readable after verification failure"),
		FCortexGraphPatchState::ComputeFingerprint(Blueprint).IsValid());
	CortexGraphPatchApplyTest::Cleanup(Package, Blueprint);
	SentinelPackage->ClearFlags(RF_Standalone);
	CortexTest::Retire(SentinelPackage);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchApplyImplementationRecoveryTest,
	"Cortex.Graph.Authoring.Apply.ImplementationRecovery",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchApplyImplementationRecoveryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AGameMode::StaticClass(), Package = CreatePackage(TEXT("/Temp/BP_PatchImplementation_T07")),
		FName("BP_PatchImplementation_T07"), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	TestNotNull(TEXT("implementation fixture Blueprint created"), Blueprint);
	if (!Blueprint) return false;

	TSharedPtr<FJsonObject> Request = CortexGraphPatchApplyTest::MakeRequest(Blueprint);
	TSharedPtr<FJsonObject> Target = Request->GetObjectField(TEXT("target"));
	Target->RemoveField(TEXT("graph_ref"));
	TSharedPtr<FJsonObject> Implementation = MakeShared<FJsonObject>();
	Implementation->SetStringField(TEXT("owner_class"), TEXT("/Script/Engine.GameMode"));
	Implementation->SetStringField(TEXT("function_name"), TEXT("ReadyToStartMatch"));
	Target->SetObjectField(TEXT("implementation"), Implementation);
	const FString FingerprintBefore = FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash"));

	FCortexGraphPreparedPatch Preview;
	FCortexCommandResult Error;
	TestTrue(FString::Printf(TEXT("implementation preview succeeds: %s"), *Error.ErrorMessage),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Preview, Error));
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetStringField(TEXT("expected_validation_hash"), Preview.ValidationHash);
	FCortexGraphPreparedPatch Prepared;
	TestTrue(FString::Printf(TEXT("implementation apply preflight succeeds: %s"), *Error.ErrorMessage),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Prepared, Error));
	FCortexGraphPatchOps::SetApplyFaultPointForTesting(TEXT("implementation_graph"));
	TestFalse(TEXT("fault after implementation graph creation fails application"),
		FCortexGraphPatchOps::Apply(Blueprint, Prepared, Error));
	FCortexGraphPatchOps::ClearApplyFaultPointForTesting();
	TestEqual(TEXT("implementation graph recovery restores exact authoring fingerprint"),
		FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash")), FingerprintBefore);
	CortexGraphPatchApplyTest::Cleanup(Package, Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchApplyCompositeRecoveryTest,
	"Cortex.Graph.Authoring.Apply.CompositeRecovery",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchApplyCompositeRecoveryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CortexGraphPatchApplyTest::MakeBlueprint(Package, TEXT("BP_PatchCompositeRecovery_T07"));
	TestNotNull(TEXT("composite recovery fixture Blueprint created"), Blueprint);
	if (!Blueprint) return false;

	UEdGraph* RootGraph = Blueprint->UbergraphPages[0];
	const int32 RootNodesBefore = RootGraph->Nodes.Num();
	const int32 SubgraphsBefore = RootGraph->SubGraphs.Num();
	TSharedPtr<FJsonObject> Request = CortexGraphPatchApplyTest::MakeRequest(Blueprint, 2);
	const TArray<TSharedPtr<FJsonValue>>& Nodes = Request->GetArrayField(TEXT("nodes"));
	Nodes[0]->AsObject()->SetStringField(TEXT("node_class"), TEXT("Composite"));
	FCortexGraphPreparedPatch Prepared;
	FCortexCommandResult Error;
	TestTrue(FString::Printf(TEXT("composite recovery preflight succeeds: %s"), *Error.ErrorMessage),
		PrepareForApply(Blueprint, Request, Prepared, Error));

	FCortexGraphPatchOps::SetApplyFaultPointForTesting(TEXT("second_node"));
	TestFalse(TEXT("later injected failure rejects composite patch"), FCortexGraphPatchOps::Apply(Blueprint, Prepared, Error));
	FCortexGraphPatchOps::ClearApplyFaultPointForTesting();
	TestEqual(TEXT("recovery destroys the composite node"), RootGraph->Nodes.Num(), RootNodesBefore);
	TestEqual(TEXT("recovery removes the composite subgraph registration"), RootGraph->SubGraphs.Num(), SubgraphsBefore);
	for (UEdGraphNode* Node : RootGraph->Nodes)
	{
		const UK2Node_Composite* Composite = Cast<UK2Node_Composite>(Node);
		TestTrue(TEXT("remaining root nodes have no created composite bound graph"), !Composite || Composite->BoundGraph == nullptr);
	}
	CortexGraphPatchApplyTest::Cleanup(Package, Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchApplyParameterizedNodeTest,
	"Cortex.Graph.Authoring.Apply.ParameterizedNodes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchApplyParameterizedNodeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CortexGraphPatchApplyTest::MakeBlueprint(Package, TEXT("BP_PatchParameterized_T07"));
	TestNotNull(TEXT("parameterized patch fixture Blueprint created"), Blueprint);
	if (!Blueprint) return false;

	TSharedPtr<FJsonObject> Request = CortexGraphPatchApplyTest::MakeRequest(Blueprint, 2);
	const TArray<TSharedPtr<FJsonValue>>& Nodes = Request->GetArrayField(TEXT("nodes"));
	TSharedPtr<FJsonObject> Create = Nodes[0]->AsObject();
	Create->SetStringField(TEXT("node_class"), TEXT("GenericCreateObject"));
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("class"), TEXT("/Script/Engine.CurveFloat"));
	Create->SetObjectField(TEXT("params"), CreateParams);
	TSharedPtr<FJsonObject> DynamicCastJson = Nodes[1]->AsObject();
	DynamicCastJson->SetStringField(TEXT("node_class"), TEXT("DynamicCast"));
	TSharedPtr<FJsonObject> CastParams = MakeShared<FJsonObject>();
	CastParams->SetStringField(TEXT("class"), TEXT("/Script/Engine.SceneComponent"));
	DynamicCastJson->SetObjectField(TEXT("params"), CastParams);
	TSharedPtr<FJsonObject> Connection = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> From = MakeShared<FJsonObject>();
	From->SetStringField(TEXT("client_id"), TEXT("self0"));
	From->SetStringField(TEXT("pin"), TEXT("ReturnValue"));
	TSharedPtr<FJsonObject> To = MakeShared<FJsonObject>();
	To->SetStringField(TEXT("client_id"), TEXT("self1"));
	To->SetStringField(TEXT("pin"), TEXT("Object"));
	Connection->SetObjectField(TEXT("from"), From);
	Connection->SetObjectField(TEXT("to"), To);
	Request->SetArrayField(TEXT("connections"), { MakeShared<FJsonValueObject>(Connection) });

	FCortexGraphPreparedPatch Prepared;
	FCortexCommandResult Error;
	TestTrue(FString::Printf(TEXT("parameterized patch preflight succeeds: %s"), *Error.ErrorMessage),
		PrepareForApply(Blueprint, Request, Prepared, Error));
	TestTrue(FString::Printf(TEXT("parameterized patch applies: %s"), *Error.ErrorMessage),
		FCortexGraphPatchOps::Apply(Blueprint, Prepared, Error));
	UEdGraph* Graph = Blueprint->UbergraphPages[0];
	UK2Node_GenericCreateObject* CreateNode = Cast<UK2Node_GenericCreateObject>(Graph->Nodes.Last());
	UK2Node_DynamicCast* CastNode = nullptr;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		CreateNode = Cast<UK2Node_GenericCreateObject>(Node) ? Cast<UK2Node_GenericCreateObject>(Node) : CreateNode;
		CastNode = Cast<UK2Node_DynamicCast>(Node) ? Cast<UK2Node_DynamicCast>(Node) : CastNode;
	}
	TestNotNull(TEXT("one GenericCreateObject was added"), CreateNode);
	TestNotNull(TEXT("one DynamicCast was added"), CastNode);
	if (CreateNode && CastNode)
	{
		UEdGraphPin* ClassPin = CreateNode->GetClassPin();
		UEdGraphPin* ResultPin = CreateNode->GetResultPin();
		UEdGraphPin* ObjectPin = CastNode->FindPin(TEXT("Object"));
		TestEqual(TEXT("GenericCreateObject has exactly one class pin"), CountPinsNamed(CreateNode, TEXT("Class")), 1);
		TestEqual(TEXT("DynamicCast has exactly one Object pin"), CountPinsNamed(CastNode, TEXT("Object")), 1);
		TestEqual(TEXT("GenericCreateObject class default is unambiguous"), ClassPin ? ClassPin->DefaultObject.Get() : nullptr, (UObject*)UCurveFloat::StaticClass());
		TestEqual(TEXT("DynamicCast target is configured before pin allocation"), CastNode->TargetType.Get(), (UClass*)USceneComponent::StaticClass());
		TestTrue(TEXT("parameterized nodes retain exactly their requested connection"),
			ResultPin && ObjectPin && ResultPin->LinkedTo.Num() == 1 && ResultPin->LinkedTo[0] == ObjectPin);
	}
	CortexGraphPatchApplyTest::Cleanup(Package, Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchApplySubgraphRecoveryTest,
	"Cortex.Graph.Authoring.Apply.SubgraphRecovery",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchApplySubgraphRecoveryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CortexGraphPatchApplyTest::MakeBlueprint(Package, TEXT("BP_PatchSubgraphRecovery_T07"));
	TestNotNull(TEXT("subgraph recovery fixture Blueprint created"), Blueprint);
	if (!Blueprint) return false;

	UEdGraph* RootGraph = Blueprint->UbergraphPages[0];
	UK2Node_Composite* Composite = AddComposite(RootGraph);
	TestNotNull(TEXT("composite fixture created"), Composite);
	UEdGraph* Subgraph = Composite ? Composite->BoundGraph : nullptr;
	TestNotNull(TEXT("composite bound graph created"), Subgraph);
	if (!Subgraph)
	{
		CortexGraphPatchApplyTest::Cleanup(Package, Blueprint);
		return false;
	}
	const int32 RootNodesBefore = RootGraph->Nodes.Num();
	const int32 SubgraphNodesBefore = Subgraph->Nodes.Num();
	// The graph_ref names the TARGET graph: the bound composite child's own identity plus its
	// root-relative path, exactly the pair `graph.get_authoring_context` publishes for that child.
	TSharedPtr<FJsonObject> Request = CortexGraphPatchApplyTest::MakeRequest(Blueprint);
	TSharedPtr<FJsonObject> GraphRef = Request->GetObjectField(TEXT("target"))->GetObjectField(TEXT("graph_ref"));
	GraphRef->SetStringField(TEXT("graph_guid"), Subgraph->GraphGuid.ToString());
	GraphRef->SetStringField(TEXT("subgraph_path"), Subgraph->GetName());
	FCortexGraphPreparedPatch Prepared;
	FCortexCommandResult Error;
	TestTrue(FString::Printf(TEXT("subgraph patch preflight succeeds: %s"), *Error.ErrorMessage),
		PrepareForApply(Blueprint, Request, Prepared, Error));
	FCortexGraphPatchOps::SetApplyFaultPointForTesting(TEXT("layout"));
	TestFalse(TEXT("subgraph layout fault rejects patch"), FCortexGraphPatchOps::Apply(Blueprint, Prepared, Error));
	FCortexGraphPatchOps::ClearApplyFaultPointForTesting();
	TestEqual(TEXT("recovery leaves root graph untouched"), RootGraph->Nodes.Num(), RootNodesBefore);
	TestEqual(TEXT("recovery resolves and restores the selected subgraph"), Subgraph->Nodes.Num(), SubgraphNodesBefore);
	CortexGraphPatchApplyTest::Cleanup(Package, Blueprint);
	return true;
}

// ---------------------------------------------------------------------------
// An implementation target whose function graph has no FunctionEntry is refused
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchApplyMalformedFunctionGraphTest,
	"Cortex.Graph.Authoring.Apply.MalformedFunctionGraph",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchApplyMalformedFunctionGraphTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AGameMode::StaticClass(), Package = CreatePackage(TEXT("/Temp/BP_PatchMalformedFunction_T08")),
		FName("BP_PatchMalformedFunction_T08"), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	TestNotNull(TEXT("malformed function fixture Blueprint created"), Blueprint);
	if (!Blueprint) return false;

	// A function graph whose FunctionEntry is gone cannot be re-entered by a patch.
	UEdGraph* Malformed = FBlueprintEditorUtils::CreateNewGraph(
		Blueprint, FName(TEXT("ReadyToStartMatch")), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	TestNotNull(TEXT("malformed function graph created"), Malformed);
	if (!Malformed)
	{
		CortexGraphPatchApplyTest::Cleanup(Package, Blueprint);
		return false;
	}
	Blueprint->FunctionGraphs.Add(Malformed);

	TSharedPtr<FJsonObject> Request = CortexGraphPatchApplyTest::MakeRequest(Blueprint);
	TSharedPtr<FJsonObject> Target = Request->GetObjectField(TEXT("target"));
	Target->RemoveField(TEXT("graph_ref"));
	TSharedPtr<FJsonObject> Implementation = MakeShared<FJsonObject>();
	Implementation->SetStringField(TEXT("owner_class"), TEXT("/Script/Engine.GameMode"));
	Implementation->SetStringField(TEXT("function_name"), TEXT("ReadyToStartMatch"));
	Target->SetObjectField(TEXT("implementation"), Implementation);

	const FString FingerprintBefore = FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash"));
	const int32 NodesBefore = Malformed->Nodes.Num();
	FCortexGraphPreparedPatch Preview;
	FCortexCommandResult Error;
	TestFalse(TEXT("a function graph without a FunctionEntry is refused before mutation"),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Preview, Error));
	TestTrue(FString::Printf(TEXT("the refusal is an invalid operation naming the missing entry [%s|%s]"),
		*Error.ErrorCode, *Error.ErrorMessage),
		Error.ErrorCode == CortexErrorCodes::InvalidOperation && Error.ErrorMessage.Contains(TEXT("FunctionEntry")));
	TestEqual(TEXT("a refused malformed target leaves the graph untouched"),
		FCortexGraphPatchState::ComputeFingerprint(Blueprint)->GetStringField(TEXT("graph_authoring_hash")), FingerprintBefore);
	TestEqual(TEXT("a refused malformed target adds no node"), Malformed->Nodes.Num(), NodesBefore);
	CortexGraphPatchApplyTest::Cleanup(Package, Blueprint);
	return true;
}

// ---------------------------------------------------------------------------
// Issue 306 item 2: Event family override event in ubergraph (bare and qualified selector)
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchApplyOverrideEventTest,
	"Cortex.Graph.Authoring.Apply.OverrideEventInUbergraph",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchApplyOverrideEventTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CortexGraphIssue277Test::CreateBlueprint(
		ACortexGraphIssue277Actor::StaticClass(), TEXT("BP_PatchApplyOverrideEvent_306"), Package);
	TestNotNull(TEXT("override event fixture Blueprint created"), Blueprint);
	if (!Blueprint)
	{
		return false;
	}
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	UEdGraph* EventGraph = Blueprint->UbergraphPages.Num() > 0 ? Blueprint->UbergraphPages[0] : nullptr;
	if (!TestNotNull(TEXT("EventGraph exists"), EventGraph))
	{
		CortexGraphIssue277Test::Cleanup(Package, Blueprint);
		return false;
	}

	auto MakeEventPatchRequest = [&](const TCHAR* PatchId, const TCHAR* ClientId, const TCHAR* NodeClass, const TCHAR* FunctionName)
	{
		TSharedPtr<FJsonObject> Request = CortexGraphPatchApplyTest::MakeRequest(Blueprint, 0);
		Request->SetStringField(TEXT("patch_id"), PatchId);
		TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
		Node->SetStringField(TEXT("client_id"), ClientId);
		Node->SetStringField(TEXT("node_class"), NodeClass);
		TSharedPtr<FJsonObject> NodeParams = MakeShared<FJsonObject>();
		NodeParams->SetStringField(TEXT("function_name"), FunctionName);
		Node->SetObjectField(TEXT("params"), NodeParams);
		TArray<TSharedPtr<FJsonValue>> Nodes;
		Nodes.Add(MakeShared<FJsonValueObject>(Node));
		Request->SetArrayField(TEXT("nodes"), Nodes);
		Request->SetBoolField(TEXT("compile"), true);
		return Request;
	};

	// 1. Bare BlueprintImplementableEvent selector (no owner_class prefix) via Event family in EventGraph.
	{
		TSharedPtr<FJsonObject> Request = MakeEventPatchRequest(
			TEXT("00000000-0000-0000-0000-000000003061"),
			TEXT("impl_event"),
			TEXT("Event"),
			TEXT("ImplementableHook"));
		FCortexGraphPreparedPatch Prepared;
		FCortexCommandResult Error;
		const bool bPreviewOk = PrepareForApply(Blueprint, Request, Prepared, Error);
		TestTrue(FString::Printf(TEXT("bare override event preview succeeds: %s"), *Error.ErrorMessage), bPreviewOk);
		if (bPreviewOk)
		{
			FCortexCommandResult ApplyError;
			const bool bApplyOk = FCortexGraphPatchOps::Apply(Blueprint, Prepared, ApplyError);
			TestTrue(FString::Printf(TEXT("bare override event apply succeeds: %s"), *ApplyError.ErrorMessage), bApplyOk);
		}
		bool bFoundEvent = false;
		for (UEdGraphNode* Node : EventGraph->Nodes)
		{
			if (const UK2Node_Event* EventNode = Cast<UK2Node_Event>(Node))
			{
				if (EventNode->EventReference.GetMemberName() == TEXT("ImplementableHook"))
				{
					bFoundEvent = true;
					TestTrue(TEXT("override flag set"), EventNode->bOverrideFunction);
					TestTrue(TEXT("event parent is declaring native class"),
						EventNode->EventReference.GetMemberParentClass() == ACortexGraphIssue277Actor::StaticClass());
				}
			}
		}
		TestTrue(TEXT("ImplementableHook override node exists in EventGraph"), bFoundEvent);
		TestEqual(TEXT("Blueprint compiles clean"), static_cast<int32>(Blueprint->Status), static_cast<int32>(BS_UpToDate));

		// Replaying the exact same patch_id and client_id must reconcile as unchanged, not hit CanPasteHere.
		TSharedPtr<FJsonObject> ReplayRequest = MakeEventPatchRequest(
			TEXT("00000000-0000-0000-0000-000000003061"),
			TEXT("impl_event"),
			TEXT("Event"),
			TEXT("ImplementableHook"));
		ReplayRequest->SetBoolField(TEXT("allow_noop"), true);
		FCortexGraphPreparedPatch ReplayPreview;
		FCortexCommandResult ReplayPreviewError;
		const bool bReplayPreviewOk = PrepareForApply(Blueprint, ReplayRequest, ReplayPreview, ReplayPreviewError);
		TestTrue(FString::Printf(TEXT("replayed override event preview succeeds: %s"), *ReplayPreviewError.ErrorMessage), bReplayPreviewOk);
		if (bReplayPreviewOk)
		{
			FCortexGraphPatchOutcome ReplayOutcome;
			FCortexCommandResult ReplayExecuteError;
			const bool bReplayExecOk = FCortexGraphPatchOps::Execute(Blueprint, ReplayRequest, ReplayOutcome, ReplayExecuteError);
			TestTrue(FString::Printf(TEXT("replayed override event execute succeeds: %s"), *ReplayExecuteError.ErrorMessage), bReplayExecOk);
			TestEqual(TEXT("replayed override event reports unchanged"), ReplayOutcome.ApplyStatus, FString(TEXT("unchanged")));
		}
	}

	// 2. Qualified <NativeClass>.<EventName> selector via K2Node_Event in EventGraph.
	{
		TSharedPtr<FJsonObject> Request = MakeEventPatchRequest(
			TEXT("00000000-0000-0000-0000-000000003062"),
			TEXT("native_event"),
			TEXT("K2Node_Event"),
			TEXT("CortexGraphIssue277Actor.NativeHook"));
		FCortexGraphPreparedPatch Prepared;
		FCortexCommandResult Error;
		const bool bPreviewOk = PrepareForApply(Blueprint, Request, Prepared, Error);
		TestTrue(FString::Printf(TEXT("qualified override event preview succeeds: %s"), *Error.ErrorMessage), bPreviewOk);
		if (bPreviewOk)
		{
			FCortexCommandResult ApplyError;
			const bool bApplyOk = FCortexGraphPatchOps::Apply(Blueprint, Prepared, ApplyError);
			TestTrue(FString::Printf(TEXT("qualified override event apply succeeds: %s"), *ApplyError.ErrorMessage), bApplyOk);
		}
		TestEqual(TEXT("Blueprint compiles clean after second override"), static_cast<int32>(Blueprint->Status), static_cast<int32>(BS_UpToDate));
	}

	// 3. Duplicate override event with a different patch_id is refused with a specific event reason.
	{
		TSharedPtr<FJsonObject> Request = MakeEventPatchRequest(
			TEXT("00000000-0000-0000-0000-000000003063"),
			TEXT("dup_event"),
			TEXT("Event"),
			TEXT("ImplementableHook"));
		FCortexGraphPreparedPatch Prepared;
		FCortexCommandResult Error;
		TestFalse(TEXT("duplicate override event is refused"),
			FCortexGraphPatchOps::Preflight(Blueprint, Request, Prepared, Error));
		TestEqual(TEXT("duplicate override event error code"), Error.ErrorCode, CortexErrorCodes::InvalidOperation);
		TestTrue(TEXT("refusal names the event instead of blaming the Event family"),
			Error.ErrorMessage.Contains(TEXT("ImplementableHook")));
		TestFalse(TEXT("refusal does not claim node class is incompatible"),
			Error.ErrorMessage.Contains(TEXT("incompatible with the selected graph")));
	}

	CortexGraphIssue277Test::Cleanup(Package, Blueprint);

	// 4. Empty owner_class string behaves like omitted owner_class (uses declaring class, not skeleton).
	{
		UPackage* EmptyOwnerPkg = nullptr;
		UBlueprint* EmptyOwnerBP = CortexGraphIssue277Test::CreateBlueprint(
			ACortexGraphIssue277Actor::StaticClass(), TEXT("BP_PatchApplyEmptyOwnerEvent_306"), EmptyOwnerPkg);
		if (TestNotNull(TEXT("empty owner fixture Blueprint created"), EmptyOwnerBP))
		{
			FKismetEditorUtilities::CompileBlueprint(EmptyOwnerBP);
			TSharedPtr<FJsonObject> Request = CortexGraphPatchApplyTest::MakeRequest(EmptyOwnerBP, 0);
			Request->SetStringField(TEXT("patch_id"), TEXT("00000000-0000-0000-0000-000000003064"));
			TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
			Node->SetStringField(TEXT("client_id"), TEXT("empty_owner_ev"));
			Node->SetStringField(TEXT("node_class"), TEXT("Event"));
			TSharedPtr<FJsonObject> NodeParams = MakeShared<FJsonObject>();
			NodeParams->SetStringField(TEXT("function_name"), TEXT("ImplementableHook"));
			NodeParams->SetStringField(TEXT("owner_class"), TEXT(""));
			Node->SetObjectField(TEXT("params"), NodeParams);
			TArray<TSharedPtr<FJsonValue>> Nodes;
			Nodes.Add(MakeShared<FJsonValueObject>(Node));
			Request->SetArrayField(TEXT("nodes"), Nodes);
			FCortexGraphPreparedPatch Prepared;
			FCortexCommandResult Error;
			const bool bPreviewOk = PrepareForApply(EmptyOwnerBP, Request, Prepared, Error);
			TestTrue(FString::Printf(TEXT("empty owner_class override event preview succeeds: %s"), *Error.ErrorMessage), bPreviewOk);
			CortexGraphIssue277Test::Cleanup(EmptyOwnerPkg, EmptyOwnerBP);
		}
	}

	return true;
}
#endif
