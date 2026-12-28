#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"
#include "CortexCommandRouter.h"
#include "CortexGraphCommandHandler.h"
#include "CortexTypes.h"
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
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "HAL/FileManager.h"
#include "UObject/Package.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphPatchDeterminesOutputTypeTest
{
struct FBlueprintFixture
{
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = nullptr;
	FString Filename;

	bool CreateActorBlueprint(const TCHAR* Name)
	{
		Package = CreatePackage(*FString::Printf(TEXT("/Game/Temp/%s"), Name));
		Blueprint = FKismetEditorUtilities::CreateBlueprint(
			AActor::StaticClass(), Package, FName(Name), BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		if (!Blueprint) return false;
		Filename = FPackageName::LongPackageNameToFilename(
			Package->GetName(), FPackageName::GetAssetPackageExtension());
		IFileManager::Get().Delete(*Filename, false, true, true);
		return true;
	}

	void AddIntVariableAndCompile(const FName VarName)
	{
		if (!Blueprint) return;
		FEdGraphPinType IntType;
		IntType.PinCategory = UEdGraphSchema_K2::PC_Int;
		FBlueprintEditorUtils::AddMemberVariable(Blueprint, VarName, IntType);
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
	}

	void Compile()
	{
		if (!Blueprint) return;
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
	}

	void Cleanup()
	{
		if (GEditor && GEditor->Trans)
		{
			GEditor->Trans->Reset(FText::FromString(TEXT("CortexGraphPatchDeterminesOutputTypeTestCleanup")));
		}
		if (!Filename.IsEmpty())
		{
			IFileManager::Get().Delete(*Filename, false, true, true);
		}
		if (Blueprint)
		{
			Blueprint->ClearFlags(RF_Standalone);
			CortexTest::Retire(Blueprint);
			Blueprint = nullptr;
		}
		if (Package)
		{
			Package->SetDirtyFlag(false);
			Package->ClearFlags(RF_Standalone);
			CortexTest::Retire(Package);
			Package = nullptr;
		}
	}
};

static FCortexCommandRouter MakeRouter()
{
	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.0"),
		MakeShared<FCortexGraphCommandHandler>());
	return Router;
}

static UEdGraph* MainGraph(UBlueprint* Blueprint)
{
	return Blueprint && Blueprint->UbergraphPages.Num() > 0 ? Blueprint->UbergraphPages[0].Get() : nullptr;
}

static UEdGraphNode* FindNodeByGuid(UBlueprint* Blueprint, const FGuid& Guid)
{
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

static UEdGraphNode* FindNodeByGuidString(UBlueprint* Blueprint, const FString& GuidText)
{
	FGuid Guid;
	return FGuid::Parse(GuidText, Guid) ? FindNodeByGuid(Blueprint, Guid) : nullptr;
}

static TSharedPtr<FJsonObject> ClassLiteral(const UClass* Class)
{
	TSharedPtr<FJsonObject> Literal = MakeShared<FJsonObject>();
	Literal->SetStringField(TEXT("kind"), TEXT("class"));
	Literal->SetStringField(TEXT("path"), Class ? Class->GetPathName() : FString(TEXT("None")));
	return Literal;
}

static TSharedPtr<FJsonObject> NullLiteral()
{
	TSharedPtr<FJsonObject> Literal = MakeShared<FJsonObject>();
	Literal->SetStringField(TEXT("kind"), TEXT("null"));
	return Literal;
}

static TSharedPtr<FJsonObject> MakeEndpoint(const TCHAR* Key, const FString& Value, const TCHAR* Pin)
{
	TSharedPtr<FJsonObject> Endpoint = MakeShared<FJsonObject>();
	Endpoint->SetStringField(Key, Value);
	Endpoint->SetStringField(TEXT("pin"), Pin);
	return Endpoint;
}

static TSharedPtr<FJsonObject> MakeConnection(const TSharedPtr<FJsonObject>& From, const TSharedPtr<FJsonObject>& To)
{
	TSharedPtr<FJsonObject> Conn = MakeShared<FJsonObject>();
	Conn->SetObjectField(TEXT("from"), From);
	Conn->SetObjectField(TEXT("to"), To);
	return Conn;
}

static TSharedPtr<FJsonObject> BasePatchRequest(UBlueprint* Blueprint, const TCHAR* PatchId, const bool bCompile)
{
	TSharedPtr<FJsonObject> Request = MakeShared<FJsonObject>();
	Request->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Request->SetStringField(TEXT("patch_id"), PatchId);

	TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> GraphRef = MakeShared<FJsonObject>();
	UEdGraph* Graph = MainGraph(Blueprint);
	GraphRef->SetStringField(TEXT("graph_guid"), Graph ? Graph->GraphGuid.ToString() : FString());
	GraphRef->SetStringField(TEXT("graph_kind"), TEXT("ubergraph"));
	Target->SetObjectField(TEXT("graph_ref"), GraphRef);
	Request->SetObjectField(TEXT("target"), Target);

	Request->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(Blueprint));
	Request->SetArrayField(TEXT("nodes"), TArray<TSharedPtr<FJsonValue>>());
	Request->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
	Request->SetArrayField(TEXT("pin_updates"), TArray<TSharedPtr<FJsonValue>>());
	Request->SetBoolField(TEXT("dry_run"), true);
	Request->SetBoolField(TEXT("compile"), bCompile);
	Request->SetBoolField(TEXT("save"), false);
	Request->SetBoolField(TEXT("allow_noop"), false);
	return Request;
}

static TSharedPtr<FJsonObject> MakeGetActorOfClassNode(const TCHAR* ClientId, const UClass* ActorClassDefault)
{
	TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
	Node->SetStringField(TEXT("client_id"), ClientId);
	Node->SetStringField(TEXT("node_class"), TEXT("CallFunction"));

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("function_name"), TEXT("UGameplayStatics.GetActorOfClass"));
	Node->SetObjectField(TEXT("params"), Params);

	if (ActorClassDefault)
	{
		TSharedPtr<FJsonObject> Defaults = MakeShared<FJsonObject>();
		Defaults->SetObjectField(TEXT("ActorClass"), ClassLiteral(ActorClassDefault));
		Node->SetObjectField(TEXT("defaults"), Defaults);
	}
	return Node;
}

static TSharedPtr<FJsonObject> MakeVariableGetNode(const TCHAR* ClientId, const UClass* VariableClass, const TCHAR* VariableName)
{
	TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
	Node->SetStringField(TEXT("client_id"), ClientId);
	Node->SetStringField(TEXT("node_class"), TEXT("VariableGet"));

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("variable_class"), VariableClass->GetPathName());
	Params->SetStringField(TEXT("variable_name"), VariableName);
	Node->SetObjectField(TEXT("params"), Params);
	return Node;
}

static UK2Node_CallFunction* AddExistingGetActorOfClass(UEdGraph* Graph)
{
	UFunction* Function = UGameplayStatics::StaticClass()->FindFunctionByName(TEXT("GetActorOfClass"));
	if (!Graph || !Function) return nullptr;
	UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph);
	Node->SetFromFunction(Function);
	Node->CreateNewGuid();
	Node->AllocateDefaultPins();
	Graph->AddNode(Node, true, false);
	return Node;
}
}

// ---------------------------------------------------------------------------
// 1. node.defaults on a DeterminesOutputType pin retypes the output pin for
//    validation, apply (with and without compile), readback, and replay.
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchDeterminesOutputTypeDefaultsTest,
	"Cortex.Graph.Authoring.Patch.DeterminesOutputType.DefaultsAndConnect",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchDeterminesOutputTypeDefaultsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphPatchDeterminesOutputTypeTest;

	FCortexGraphPatchOps::SetReadbackFaultForTesting(NAME_None);

	FBlueprintFixture TargetActorBP;
	TestTrue(TEXT("target actor BP created"), TargetActorBP.CreateActorBlueprint(TEXT("BP_DeterminesTarget_319")));
	TargetActorBP.AddIntVariableAndCompile(FName(TEXT("CustomScore")));
	TestEqual(TEXT("target actor BP compiled"), static_cast<int32>(TargetActorBP.Blueprint->Status), static_cast<int32>(BS_UpToDate));

	FBlueprintFixture OtherActorBP;
	TestTrue(TEXT("other actor BP created"), OtherActorBP.CreateActorBlueprint(TEXT("BP_DeterminesDefaultsOther_319")));
	OtherActorBP.AddIntVariableAndCompile(FName(TEXT("OtherFlag")));

	// (a) compile=false path: ReturnValue must be retyped immediately without waiting for compile or reload,
	//     while incompatible defaults still fail preview with PIN_TYPE_MISMATCH and leave the asset untouched.
	{
		FBlueprintFixture CallerNoCompileBP;
		TestTrue(TEXT("caller no-compile BP created"), CallerNoCompileBP.CreateActorBlueprint(TEXT("BP_DeterminesCallerNoCompile_319")));
		CallerNoCompileBP.Compile();
		CallerNoCompileBP.Package->SetDirtyFlag(false);

		UClass* const GeneratedBefore = CallerNoCompileBP.Blueprint->GeneratedClass;
		UClass* const SkeletonBefore = CallerNoCompileBP.Blueprint->SkeletonGeneratedClass;
		const EBlueprintStatus StatusBefore = CallerNoCompileBP.Blueprint->Status;
		const FString HashBefore = FCortexGraphPatchState::ComputeFingerprint(CallerNoCompileBP.Blueprint)->GetStringField(TEXT("graph_authoring_hash"));

		FCortexCommandRouter Router = MakeRouter();

		// Negative via nodes[].defaults: OtherActorBP output cannot wire into TargetActorBP VariableGet
		{
			TSharedPtr<FJsonObject> BadRequest = BasePatchRequest(
				CallerNoCompileBP.Blueprint, TEXT("00000000-0000-0000-0000-000000003190"), /*bCompile=*/false);
			TArray<TSharedPtr<FJsonValue>> BadNodes;
			BadNodes.Add(MakeShared<FJsonValueObject>(MakeGetActorOfClassNode(TEXT("get_actor"), OtherActorBP.Blueprint->GeneratedClass)));
			BadNodes.Add(MakeShared<FJsonValueObject>(MakeVariableGetNode(TEXT("read_score"), TargetActorBP.Blueprint->GeneratedClass, TEXT("CustomScore"))));
			BadRequest->SetArrayField(TEXT("nodes"), BadNodes);
			TArray<TSharedPtr<FJsonValue>> BadConnections;
			BadConnections.Add(MakeShared<FJsonValueObject>(MakeConnection(
				MakeEndpoint(TEXT("client_id"), TEXT("get_actor"), TEXT("ReturnValue")),
				MakeEndpoint(TEXT("client_id"), TEXT("read_score"), TEXT("self")))));
			BadRequest->SetArrayField(TEXT("connections"), BadConnections);

			const FCortexCommandResult BadPreview = Router.Execute(TEXT("graph.apply_patch"), BadRequest);
			TestFalse(TEXT("incompatible defaults preview fails"), BadPreview.bSuccess);
			TestEqual(TEXT("incompatible defaults reports PIN_TYPE_MISMATCH"),
				BadPreview.ErrorCode, CortexErrorCodes::PinTypeMismatch);
			TestFalse(TEXT("failed defaults preview does not dirty package"), CallerNoCompileBP.Package->IsDirty());
			TestEqual(TEXT("failed defaults preview preserves GeneratedClass"), CallerNoCompileBP.Blueprint->GeneratedClass.Get(), GeneratedBefore);
			TestEqual(TEXT("failed defaults preview preserves SkeletonGeneratedClass"), CallerNoCompileBP.Blueprint->SkeletonGeneratedClass.Get(), SkeletonBefore);
			TestEqual(TEXT("failed defaults preview preserves Status"), static_cast<int32>(CallerNoCompileBP.Blueprint->Status), static_cast<int32>(StatusBefore));
			TestEqual(TEXT("failed defaults preview preserves fingerprint"),
				FCortexGraphPatchState::ComputeFingerprint(CallerNoCompileBP.Blueprint)->GetStringField(TEXT("graph_authoring_hash")), HashBefore);
		}

		const TCHAR* PatchId = TEXT("00000000-0000-0000-0000-000000003191");
		TSharedPtr<FJsonObject> Request = BasePatchRequest(CallerNoCompileBP.Blueprint, PatchId, /*bCompile=*/false);

		TArray<TSharedPtr<FJsonValue>> Nodes;
		Nodes.Add(MakeShared<FJsonValueObject>(MakeGetActorOfClassNode(TEXT("get_actor"), TargetActorBP.Blueprint->GeneratedClass)));
		Nodes.Add(MakeShared<FJsonValueObject>(MakeVariableGetNode(TEXT("read_score"), TargetActorBP.Blueprint->GeneratedClass, TEXT("CustomScore"))));
		Request->SetArrayField(TEXT("nodes"), Nodes);

		TArray<TSharedPtr<FJsonValue>> Connections;
		Connections.Add(MakeShared<FJsonValueObject>(MakeConnection(
			MakeEndpoint(TEXT("client_id"), TEXT("get_actor"), TEXT("ReturnValue")),
			MakeEndpoint(TEXT("client_id"), TEXT("read_score"), TEXT("self")))));
		Request->SetArrayField(TEXT("connections"), Connections);

		const FCortexCommandResult Preview = Router.Execute(TEXT("graph.apply_patch"), Request);
		TestTrue(FString::Printf(TEXT("no-compile preview succeeds: %s"), *Preview.ErrorMessage), Preview.bSuccess);
		TestFalse(TEXT("no-compile preview does not dirty package"), CallerNoCompileBP.Package->IsDirty());
		TestEqual(TEXT("no-compile preview preserves GeneratedClass"), CallerNoCompileBP.Blueprint->GeneratedClass.Get(), GeneratedBefore);
		TestEqual(TEXT("no-compile preview preserves SkeletonGeneratedClass"), CallerNoCompileBP.Blueprint->SkeletonGeneratedClass.Get(), SkeletonBefore);
		TestEqual(TEXT("no-compile preview preserves Status"), static_cast<int32>(CallerNoCompileBP.Blueprint->Status), static_cast<int32>(StatusBefore));
		TestEqual(TEXT("no-compile preview preserves fingerprint"),
			FCortexGraphPatchState::ComputeFingerprint(CallerNoCompileBP.Blueprint)->GetStringField(TEXT("graph_authoring_hash")), HashBefore);

		if (Preview.bSuccess && Preview.Data.IsValid())
		{
			Request->SetBoolField(TEXT("dry_run"), false);
			Request->SetStringField(TEXT("expected_validation_hash"), Preview.Data->GetStringField(TEXT("validation_hash")));
			const FCortexCommandResult Applied = Router.Execute(TEXT("graph.apply_patch"), Request);
			TestTrue(FString::Printf(TEXT("no-compile apply succeeds: %s"), *Applied.ErrorMessage), Applied.bSuccess);
			if (Applied.bSuccess && Applied.Data.IsValid())
			{
				TestEqual(TEXT("no-compile readback matched"), Applied.Data->GetStringField(TEXT("readback_status")), FString(TEXT("matched")));
				const TSharedPtr<FJsonObject> Mappings = Applied.Data->GetObjectField(TEXT("node_mappings"));
				UEdGraphNode* GetActorNode = Mappings.IsValid()
					? FindNodeByGuidString(CallerNoCompileBP.Blueprint, Mappings->GetStringField(TEXT("get_actor")))
					: nullptr;
				UEdGraphNode* ReadScoreNode = Mappings.IsValid()
					? FindNodeByGuidString(CallerNoCompileBP.Blueprint, Mappings->GetStringField(TEXT("read_score")))
					: nullptr;
				TestNotNull(TEXT("get_actor materialized"), GetActorNode);
				TestNotNull(TEXT("read_score materialized"), ReadScoreNode);
				if (GetActorNode && ReadScoreNode)
				{
					UEdGraphPin* ReturnPin = GetActorNode->FindPin(TEXT("ReturnValue"));
					UEdGraphPin* SelfPin = ReadScoreNode->FindPin(TEXT("self"));
					TestNotNull(TEXT("ReturnValue pin found"), ReturnPin);
					TestNotNull(TEXT("read_score self pin found"), SelfPin);
					if (ReturnPin && SelfPin)
					{
						TestEqual(TEXT("ReturnValue immediately retyped without compile"),
							ReturnPin->PinType.PinSubCategoryObject.Get(),
							static_cast<UObject*>(TargetActorBP.Blueprint->GeneratedClass));
						TestTrue(TEXT("ReturnValue connected to read_score.self"), ReturnPin->LinkedTo.Contains(SelfPin));
					}
				}
			}
		}

		CallerNoCompileBP.Cleanup();
	}

	// (b) compile=true path + idempotent replay
	{
		FBlueprintFixture CallerBP;
		TestTrue(TEXT("caller compile BP created"), CallerBP.CreateActorBlueprint(TEXT("BP_DeterminesCaller_319")));
		CallerBP.Compile();
		CallerBP.Package->SetDirtyFlag(false);

		UClass* const GeneratedBefore = CallerBP.Blueprint->GeneratedClass;
		UClass* const SkeletonBefore = CallerBP.Blueprint->SkeletonGeneratedClass;
		const EBlueprintStatus StatusBefore = CallerBP.Blueprint->Status;
		const FString HashBefore = FCortexGraphPatchState::ComputeFingerprint(CallerBP.Blueprint)->GetStringField(TEXT("graph_authoring_hash"));

		FCortexCommandRouter Router = MakeRouter();
		const TCHAR* PatchId = TEXT("00000000-0000-0000-0000-000000003192");

		auto BuildRequest = [&]()
		{
			TSharedPtr<FJsonObject> Request = BasePatchRequest(CallerBP.Blueprint, PatchId, /*bCompile=*/true);
			TArray<TSharedPtr<FJsonValue>> Nodes;
			Nodes.Add(MakeShared<FJsonValueObject>(MakeGetActorOfClassNode(TEXT("get_actor"), TargetActorBP.Blueprint->GeneratedClass)));
			Nodes.Add(MakeShared<FJsonValueObject>(MakeVariableGetNode(TEXT("read_score"), TargetActorBP.Blueprint->GeneratedClass, TEXT("CustomScore"))));
			Request->SetArrayField(TEXT("nodes"), Nodes);

			TArray<TSharedPtr<FJsonValue>> Connections;
			Connections.Add(MakeShared<FJsonValueObject>(MakeConnection(
				MakeEndpoint(TEXT("client_id"), TEXT("get_actor"), TEXT("ReturnValue")),
				MakeEndpoint(TEXT("client_id"), TEXT("read_score"), TEXT("self")))));
			Request->SetArrayField(TEXT("connections"), Connections);
			return Request;
		};

		TSharedPtr<FJsonObject> Request = BuildRequest();
		const FCortexCommandResult Preview = Router.Execute(TEXT("graph.apply_patch"), Request);
		TestTrue(FString::Printf(TEXT("compile preview succeeds: %s"), *Preview.ErrorMessage), Preview.bSuccess);
		TestFalse(TEXT("compile preview does not dirty package"), CallerBP.Package->IsDirty());
		TestEqual(TEXT("compile preview preserves GeneratedClass"), CallerBP.Blueprint->GeneratedClass.Get(), GeneratedBefore);
		TestEqual(TEXT("compile preview preserves SkeletonGeneratedClass"), CallerBP.Blueprint->SkeletonGeneratedClass.Get(), SkeletonBefore);
		TestEqual(TEXT("compile preview preserves Status"), static_cast<int32>(CallerBP.Blueprint->Status), static_cast<int32>(StatusBefore));
		TestEqual(TEXT("compile preview preserves fingerprint"),
			FCortexGraphPatchState::ComputeFingerprint(CallerBP.Blueprint)->GetStringField(TEXT("graph_authoring_hash")), HashBefore);
		if (Preview.bSuccess && Preview.Data.IsValid())
		{
			Request->SetBoolField(TEXT("dry_run"), false);
			Request->SetStringField(TEXT("expected_validation_hash"), Preview.Data->GetStringField(TEXT("validation_hash")));
			const FCortexCommandResult Applied = Router.Execute(TEXT("graph.apply_patch"), Request);
			TestTrue(FString::Printf(TEXT("compile apply succeeds: %s"), *Applied.ErrorMessage), Applied.bSuccess);
			if (Applied.bSuccess && Applied.Data.IsValid())
			{
				TestEqual(TEXT("apply_status is applied"), Applied.Data->GetStringField(TEXT("apply_status")), FString(TEXT("applied")));
				TestEqual(TEXT("compile_status is compiled"), Applied.Data->GetStringField(TEXT("compile_status")), FString(TEXT("compiled")));
				TestEqual(TEXT("readback_status is matched"), Applied.Data->GetStringField(TEXT("readback_status")), FString(TEXT("matched")));
				TestEqual(TEXT("blueprint compiles cleanly"), static_cast<int32>(CallerBP.Blueprint->Status), static_cast<int32>(BS_UpToDate));
			}

			// Replay of the identical request must succeed as unchanged
			TSharedPtr<FJsonObject> ReplayRequest = BuildRequest();
			const FCortexCommandResult ReplayPreview = Router.Execute(TEXT("graph.apply_patch"), ReplayRequest);
			TestTrue(FString::Printf(TEXT("replay preview succeeds: %s"), *ReplayPreview.ErrorMessage), ReplayPreview.bSuccess);
			if (ReplayPreview.bSuccess && ReplayPreview.Data.IsValid())
			{
				TestFalse(TEXT("replay preview reports changed=false"), ReplayPreview.Data->GetBoolField(TEXT("changed")));
				ReplayRequest->SetBoolField(TEXT("dry_run"), false);
				ReplayRequest->SetStringField(TEXT("expected_validation_hash"), ReplayPreview.Data->GetStringField(TEXT("validation_hash")));
				const FCortexCommandResult Replayed = Router.Execute(TEXT("graph.apply_patch"), ReplayRequest);
				TestTrue(FString::Printf(TEXT("replay apply succeeds: %s"), *Replayed.ErrorMessage), Replayed.bSuccess);
				if (Replayed.bSuccess && Replayed.Data.IsValid())
				{
					TestEqual(TEXT("replay reports unchanged"), Replayed.Data->GetStringField(TEXT("apply_status")), FString(TEXT("unchanged")));
					TestEqual(TEXT("replay reuses both nodes"), Replayed.Data->GetArrayField(TEXT("reused_client_ids")).Num(), 2);
				}
			}
		}

		CallerBP.Cleanup();
	}

	OtherActorBP.Cleanup();
	TargetActorBP.Cleanup();
	return true;
}

// ---------------------------------------------------------------------------
// 2. pin_updates on an existing DeterminesOutputType pin retypes the output
//    pin for same-patch connections, preserves mismatch refusal, and resets on null.
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchDeterminesOutputTypePinUpdatesTest,
	"Cortex.Graph.Authoring.Patch.DeterminesOutputType.PinUpdatesAndConnect",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchDeterminesOutputTypePinUpdatesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphPatchDeterminesOutputTypeTest;

	FCortexGraphPatchOps::SetReadbackFaultForTesting(NAME_None);

	FBlueprintFixture TargetActorBP;
	TestTrue(TEXT("target actor BP created"), TargetActorBP.CreateActorBlueprint(TEXT("BP_DeterminesPinUpdTarget_319")));
	TargetActorBP.AddIntVariableAndCompile(FName(TEXT("CustomScore")));

	FBlueprintFixture OtherActorBP;
	TestTrue(TEXT("other actor BP created"), OtherActorBP.CreateActorBlueprint(TEXT("BP_DeterminesPinUpdOther_319")));
	OtherActorBP.AddIntVariableAndCompile(FName(TEXT("OtherFlag")));

	FBlueprintFixture CallerBP;
	TestTrue(TEXT("caller BP created"), CallerBP.CreateActorBlueprint(TEXT("BP_DeterminesPinUpdCaller_319")));
	UEdGraph* Graph = MainGraph(CallerBP.Blueprint);
	UK2Node_CallFunction* ExistingGetActor = AddExistingGetActorOfClass(Graph);
	TestNotNull(TEXT("existing GetActorOfClass created"), ExistingGetActor);
	CallerBP.Compile();
	CallerBP.Package->SetDirtyFlag(false);
	if (!ExistingGetActor)
	{
		CallerBP.Cleanup();
		OtherActorBP.Cleanup();
		TargetActorBP.Cleanup();
		return false;
	}

	FCortexCommandRouter Router = MakeRouter();

	auto BuildPinUpdateAndConnect = [&](const TCHAR* PatchId, const TSharedPtr<FJsonObject>& Literal)
	{
		TSharedPtr<FJsonObject> Request = BasePatchRequest(CallerBP.Blueprint, PatchId, /*bCompile=*/true);

		TArray<TSharedPtr<FJsonValue>> Nodes;
		Nodes.Add(MakeShared<FJsonValueObject>(MakeVariableGetNode(TEXT("read_score"), TargetActorBP.Blueprint->GeneratedClass, TEXT("CustomScore"))));
		Request->SetArrayField(TEXT("nodes"), Nodes);

		TSharedPtr<FJsonObject> Update = MakeShared<FJsonObject>();
		Update->SetStringField(TEXT("node_guid"), ExistingGetActor->NodeGuid.ToString());
		Update->SetStringField(TEXT("pin"), TEXT("ActorClass"));
		Update->SetObjectField(TEXT("default"), Literal);
		TArray<TSharedPtr<FJsonValue>> Updates;
		Updates.Add(MakeShared<FJsonValueObject>(Update));
		Request->SetArrayField(TEXT("pin_updates"), Updates);

		TArray<TSharedPtr<FJsonValue>> Connections;
		Connections.Add(MakeShared<FJsonValueObject>(MakeConnection(
			MakeEndpoint(TEXT("node_guid"), ExistingGetActor->NodeGuid.ToString(), TEXT("ReturnValue")),
			MakeEndpoint(TEXT("client_id"), TEXT("read_score"), TEXT("self")))));
		Request->SetArrayField(TEXT("connections"), Connections);
		return Request;
	};

	// (a) Negative: incompatible ActorClass (OtherActorBP) still fails with PIN_TYPE_MISMATCH
	{
		TSharedPtr<FJsonObject> BadRequest = BuildPinUpdateAndConnect(
			TEXT("00000000-0000-0000-0000-000000003193"),
			ClassLiteral(OtherActorBP.Blueprint->GeneratedClass));
		const FCortexCommandResult BadPreview = Router.Execute(TEXT("graph.apply_patch"), BadRequest);
		TestFalse(TEXT("incompatible DeterminesOutputType pin update fails preview"), BadPreview.bSuccess);
		TestEqual(TEXT("incompatible connection reports PIN_TYPE_MISMATCH"),
			BadPreview.ErrorCode, CortexErrorCodes::PinTypeMismatch);
		TestFalse(TEXT("failed preview does not dirty package"), CallerBP.Package->IsDirty());
	}

	// (b) Positive: compatible ActorClass (TargetActorBP) succeeds in preview and apply
	{
		UClass* const GeneratedBefore = CallerBP.Blueprint->GeneratedClass;
		UClass* const SkeletonBefore = CallerBP.Blueprint->SkeletonGeneratedClass;
		const EBlueprintStatus StatusBefore = CallerBP.Blueprint->Status;
		TSharedPtr<FJsonObject> GoodRequest = BuildPinUpdateAndConnect(
			TEXT("00000000-0000-0000-0000-000000003194"),
			ClassLiteral(TargetActorBP.Blueprint->GeneratedClass));
		const FCortexCommandResult GoodPreview = Router.Execute(TEXT("graph.apply_patch"), GoodRequest);
		TestTrue(FString::Printf(TEXT("compatible pin_updates preview succeeds: %s"), *GoodPreview.ErrorMessage), GoodPreview.bSuccess);
		TestFalse(TEXT("compatible preview does not dirty package"), CallerBP.Package->IsDirty());
		TestEqual(TEXT("compatible preview preserves GeneratedClass"), CallerBP.Blueprint->GeneratedClass.Get(), GeneratedBefore);
		TestEqual(TEXT("compatible preview preserves SkeletonGeneratedClass"), CallerBP.Blueprint->SkeletonGeneratedClass.Get(), SkeletonBefore);
		TestEqual(TEXT("compatible preview preserves Status"), static_cast<int32>(CallerBP.Blueprint->Status), static_cast<int32>(StatusBefore));

		if (GoodPreview.bSuccess && GoodPreview.Data.IsValid())
		{
			GoodRequest->SetBoolField(TEXT("dry_run"), false);
			GoodRequest->SetStringField(TEXT("expected_validation_hash"), GoodPreview.Data->GetStringField(TEXT("validation_hash")));
			const FCortexCommandResult Applied = Router.Execute(TEXT("graph.apply_patch"), GoodRequest);
			TestTrue(FString::Printf(TEXT("compatible pin_updates apply succeeds: %s"), *Applied.ErrorMessage), Applied.bSuccess);
			if (Applied.bSuccess && Applied.Data.IsValid())
			{
				TestEqual(TEXT("pin_updates readback matched"), Applied.Data->GetStringField(TEXT("readback_status")), FString(TEXT("matched")));
				TestEqual(TEXT("blueprint compiles cleanly"), static_cast<int32>(CallerBP.Blueprint->Status), static_cast<int32>(BS_UpToDate));
				UEdGraphPin* ReturnPin = ExistingGetActor->FindPin(TEXT("ReturnValue"));
				TestNotNull(TEXT("ReturnValue pin found"), ReturnPin);
				if (ReturnPin)
				{
					TestEqual(TEXT("ReturnValue retyped to TargetActorBP"),
						ReturnPin->PinType.PinSubCategoryObject.Get(),
						static_cast<UObject*>(TargetActorBP.Blueprint->GeneratedClass));
					TestEqual(TEXT("ReturnValue has one link"), ReturnPin->LinkedTo.Num(), 1);
				}
			}
		}
	}

	// (c) Resetting ActorClass to null via pin_updates (disconnecting first) reverts ReturnValue to AActor
	{
		UEdGraphPin* ReturnPin = ExistingGetActor->FindPin(TEXT("ReturnValue"));
		TestNotNull(TEXT("ReturnValue pin exists before reset"), ReturnPin);
		TestEqual(TEXT("ReturnValue has one link before reset"), ReturnPin ? ReturnPin->LinkedTo.Num() : 0, 1);
		UEdGraphPin* LinkedSelf = (ReturnPin && ReturnPin->LinkedTo.Num() == 1) ? ReturnPin->LinkedTo[0] : nullptr;
		UEdGraphNode* LinkedNode = LinkedSelf ? LinkedSelf->GetOwningNode() : nullptr;
		TestNotNull(TEXT("linked consumer node exists before reset"), LinkedNode);
		if (LinkedNode)
		{
			TSharedPtr<FJsonObject> ResetRequest = BasePatchRequest(CallerBP.Blueprint, TEXT("00000000-0000-0000-0000-000000003195"), /*bCompile=*/false);
			TSharedPtr<FJsonObject> Update = MakeShared<FJsonObject>();
			Update->SetStringField(TEXT("node_guid"), ExistingGetActor->NodeGuid.ToString());
			Update->SetStringField(TEXT("pin"), TEXT("ActorClass"));
			Update->SetObjectField(TEXT("default"), NullLiteral());
			TArray<TSharedPtr<FJsonValue>> Updates;
			Updates.Add(MakeShared<FJsonValueObject>(Update));
			ResetRequest->SetArrayField(TEXT("pin_updates"), Updates);

			TArray<TSharedPtr<FJsonValue>> Disconnects;
			Disconnects.Add(MakeShared<FJsonValueObject>(MakeConnection(
				MakeEndpoint(TEXT("node_guid"), ExistingGetActor->NodeGuid.ToString(), TEXT("ReturnValue")),
				MakeEndpoint(TEXT("node_guid"), LinkedNode->NodeGuid.ToString(), TEXT("self")))));
			ResetRequest->SetArrayField(TEXT("disconnect"), Disconnects);

			const FCortexCommandResult ResetPreview = Router.Execute(TEXT("graph.apply_patch"), ResetRequest);
			TestTrue(FString::Printf(TEXT("reset to null preview succeeds: %s"), *ResetPreview.ErrorMessage), ResetPreview.bSuccess);
			if (ResetPreview.bSuccess && ResetPreview.Data.IsValid())
			{
				ResetRequest->SetBoolField(TEXT("dry_run"), false);
				ResetRequest->SetStringField(TEXT("expected_validation_hash"), ResetPreview.Data->GetStringField(TEXT("validation_hash")));
				const FCortexCommandResult ResetApplied = Router.Execute(TEXT("graph.apply_patch"), ResetRequest);
				TestTrue(FString::Printf(TEXT("reset to null apply succeeds: %s"), *ResetApplied.ErrorMessage), ResetApplied.bSuccess);
				TestTrue(TEXT("reset to null returned data"), ResetApplied.Data.IsValid());
				if (ResetApplied.bSuccess && ResetApplied.Data.IsValid())
				{
					TestEqual(TEXT("reset to null readback matched"),
						ResetApplied.Data->GetStringField(TEXT("readback_status")), FString(TEXT("matched")));
					UEdGraphPin* RevertedPin = ExistingGetActor->FindPin(TEXT("ReturnValue"));
					TestNotNull(TEXT("ReturnValue exists after null reset"), RevertedPin);
					if (RevertedPin)
					{
						TestEqual(TEXT("ReturnValue reverts to AActor when ActorClass reset to null"),
							RevertedPin->PinType.PinSubCategoryObject.Get(),
							static_cast<UObject*>(AActor::StaticClass()));
					}
				}
			}
		}
	}

	CallerBP.Cleanup();
	OtherActorBP.Cleanup();
	TargetActorBP.Cleanup();
	return true;
}

// ---------------------------------------------------------------------------
// 3. Rollback after pin_updates on a DeterminesOutputType pin restores both
//    the input default and the output pin's original PinType.
// ---------------------------------------------------------------------------
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchDeterminesOutputTypeRollbackTest,
	"Cortex.Graph.Authoring.Patch.DeterminesOutputType.PinUpdatesRollback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchDeterminesOutputTypeRollbackTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphPatchDeterminesOutputTypeTest;

	FCortexGraphPatchOps::SetReadbackFaultForTesting(NAME_None);

	FBlueprintFixture TargetActorBP;
	TestTrue(TEXT("target actor BP created"), TargetActorBP.CreateActorBlueprint(TEXT("BP_DeterminesRollbackTarget_319")));
	TargetActorBP.AddIntVariableAndCompile(FName(TEXT("CustomScore")));

	FBlueprintFixture CallerBP;
	TestTrue(TEXT("caller BP created"), CallerBP.CreateActorBlueprint(TEXT("BP_DeterminesRollbackCaller_319")));
	UEdGraph* Graph = MainGraph(CallerBP.Blueprint);
	UK2Node_CallFunction* ExistingGetActor = AddExistingGetActorOfClass(Graph);
	TestNotNull(TEXT("existing GetActorOfClass created"), ExistingGetActor);
	CallerBP.Compile();
	CallerBP.Package->SetDirtyFlag(false);
	if (!ExistingGetActor)
	{
		CallerBP.Cleanup();
		TargetActorBP.Cleanup();
		return false;
	}

	const EBlueprintStatus StatusBefore = CallerBP.Blueprint->Status;
	const FString FingerprintBefore = FCortexGraphPatchState::ComputeFingerprint(CallerBP.Blueprint)->GetStringField(TEXT("graph_authoring_hash"));
	const FString GeneratedBefore = FCortexGraphPatchState::ComputeGeneratedStateDigest(CallerBP.Blueprint);

	TSharedPtr<FJsonObject> Request = BasePatchRequest(
		CallerBP.Blueprint, TEXT("00000000-0000-0000-0000-000000003196"), /*bCompile=*/true);
	TSharedPtr<FJsonObject> Update = MakeShared<FJsonObject>();
	Update->SetStringField(TEXT("node_guid"), ExistingGetActor->NodeGuid.ToString());
	Update->SetStringField(TEXT("pin"), TEXT("ActorClass"));
	Update->SetObjectField(TEXT("default"), ClassLiteral(TargetActorBP.Blueprint->GeneratedClass));
	TArray<TSharedPtr<FJsonValue>> Updates;
	Updates.Add(MakeShared<FJsonValueObject>(Update));
	Request->SetArrayField(TEXT("pin_updates"), Updates);

	FCortexCommandResult Error;
	FCortexGraphPreparedPatch Preview;
	TestTrue(TEXT("rollback test preview succeeds"), FCortexGraphPatchOps::Preflight(CallerBP.Blueprint, Request, Preview, Error));
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetStringField(TEXT("expected_validation_hash"), Preview.ValidationHash);

	FCortexGraphPatchOps::SetReadbackFaultForTesting(TEXT("readback_default"));
	FCortexGraphPatchOutcome Outcome;
	TestFalse(TEXT("induced readback failure rejects patch"),
		FCortexGraphPatchOps::Execute(CallerBP.Blueprint, Request, Outcome, Error));
	FCortexGraphPatchOps::SetReadbackFaultForTesting(NAME_None);

	TestEqual(TEXT("rollback status is restored"), Outcome.RollbackStatus, FString(TEXT("restored")));
	TestFalse(TEXT("rollback does not block asset"), Outcome.bBlocked);
	TestEqual(TEXT("fingerprint restored"),
		FCortexGraphPatchState::ComputeFingerprint(CallerBP.Blueprint)->GetStringField(TEXT("graph_authoring_hash")),
		FingerprintBefore);
	TestEqual(TEXT("generated digest restored"),
		FCortexGraphPatchState::ComputeGeneratedStateDigest(CallerBP.Blueprint),
		GeneratedBefore);
	TestEqual(TEXT("compile status restored"), static_cast<int32>(CallerBP.Blueprint->Status), static_cast<int32>(StatusBefore));

	UEdGraphNode* Restored = FindNodeByGuid(CallerBP.Blueprint, ExistingGetActor->NodeGuid);
	TestNotNull(TEXT("node still resolves after rollback"), Restored);
	if (Restored)
	{
		UEdGraphPin* ActorClassPin = Restored->FindPin(TEXT("ActorClass"));
		UEdGraphPin* ReturnPin = Restored->FindPin(TEXT("ReturnValue"));
		TestNotNull(TEXT("ActorClass pin exists"), ActorClassPin);
		TestNotNull(TEXT("ReturnValue pin exists"), ReturnPin);
		if (ActorClassPin)
		{
			TestNull(TEXT("ActorClass default restored to null"), ActorClassPin->DefaultObject.Get());
		}
		if (ReturnPin)
		{
			TestEqual(TEXT("ReturnValue type restored to AActor"),
				ReturnPin->PinType.PinSubCategoryObject.Get(),
				static_cast<UObject*>(AActor::StaticClass()));
		}
	}

	CallerBP.Cleanup();
	TargetActorBP.Cleanup();
	return true;
}

#endif
