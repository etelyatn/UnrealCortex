#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"
#include "CortexCommandRouter.h"
#include "Operations/CortexGraphConnectionOps.h"
#include "Operations/CortexGraphPatchOps.h"
#include "Operations/CortexGraphPatchState.h"
#include "CortexGraphTestContentRoot.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "K2Node_IfThenElse.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS
namespace CortexGraphIssue388Test
{
static UBlueprint* MakeBlueprint(UPackage*& OutPackage, const TCHAR* Name)
{
	EnsureCortexGraphTestTempContentRoot();
	OutPackage = CreatePackage(*FString::Printf(TEXT("/Temp/%s"), Name));
	return FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(), OutPackage, FName(Name), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
}

static UK2Node_IfThenElse* AddBranch(UEdGraph* Graph)
{
	UK2Node_IfThenElse* Branch = NewObject<UK2Node_IfThenElse>(Graph);
	Branch->CreateNewGuid();
	Branch->AllocateDefaultPins();
	Graph->AddNode(Branch, false, false);
	return Branch;
}

static TSharedPtr<FJsonObject> MakeRequest(UBlueprint* Blueprint, const TCHAR* PatchId)
{
	TSharedPtr<FJsonObject> Request = MakeShared<FJsonObject>();
	Request->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Request->SetStringField(TEXT("patch_id"), PatchId);
	TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> GraphRef = MakeShared<FJsonObject>();
	UEdGraph* Graph = Blueprint->UbergraphPages[0];
	GraphRef->SetStringField(TEXT("graph_guid"), Graph->GraphGuid.ToString());
	GraphRef->SetStringField(TEXT("graph_kind"), TEXT("ubergraph"));
	Target->SetObjectField(TEXT("graph_ref"), GraphRef);
	Request->SetObjectField(TEXT("target"), Target);
	Request->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(Blueprint));
	Request->SetArrayField(TEXT("nodes"), {});
	Request->SetArrayField(TEXT("connections"), {});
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
		GEditor->Trans->Reset(FText::FromString(TEXT("CortexGraphIssue388TestCleanup")));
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
#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue388ExecInputMultipleLinksTest,
	"Cortex.Graph.Issue388.ExecInputMultipleLinks",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue388ExecInputMultipleLinksTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CortexGraphIssue388Test::MakeBlueprint(Package, TEXT("BP_Issue388_ExecInput"));
	TestNotNull(TEXT("fixture Blueprint created"), Blueprint);
	if (!Blueprint || Blueprint->UbergraphPages.Num() == 0) return false;
	UEdGraph* Graph = Blueprint->UbergraphPages[0];

	UK2Node_IfThenElse* ExistingSource = CortexGraphIssue388Test::AddBranch(Graph);
	UK2Node_IfThenElse* ExistingTarget = CortexGraphIssue388Test::AddBranch(Graph);
	UEdGraphPin* ExistingLinkSource = ExistingSource->FindPin(TEXT("then"));
	UEdGraphPin* ExistingLinkTarget = ExistingTarget->FindPin(TEXT("execute"));
	TestNotNull(TEXT("existing source pin"), ExistingLinkSource);
	TestNotNull(TEXT("existing target pin"), ExistingLinkTarget);
	if (!ExistingLinkSource || !ExistingLinkTarget) return false;
	TestTrue(TEXT("native fixture link is created"), Graph->GetSchema()->TryCreateConnection(ExistingLinkSource, ExistingLinkTarget));
	TestEqual(TEXT("exec input starts with one native link"), ExistingLinkTarget->LinkedTo.Num(), 1);

	TSharedPtr<FJsonObject> Request = CortexGraphIssue388Test::MakeRequest(Blueprint, TEXT("00000000-0000-0000-0000-000000000388"));
	TSharedPtr<FJsonObject> AddedNode = MakeShared<FJsonObject>();
	AddedNode->SetStringField(TEXT("client_id"), TEXT("added"));
	AddedNode->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
	TSharedPtr<FJsonObject> NodeParams = MakeShared<FJsonObject>();
	NodeParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	AddedNode->SetObjectField(TEXT("params"), NodeParams);
	Request->SetArrayField(TEXT("nodes"), { MakeShared<FJsonValueObject>(AddedNode) });
	TSharedPtr<FJsonObject> Connection = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> From = MakeShared<FJsonObject>();
	From->SetStringField(TEXT("client_id"), TEXT("added"));
	From->SetStringField(TEXT("pin"), TEXT("then"));
	TSharedPtr<FJsonObject> To = MakeShared<FJsonObject>();
	To->SetStringField(TEXT("node_guid"), ExistingTarget->NodeGuid.ToString());
	To->SetStringField(TEXT("pin"), TEXT("execute"));
	Connection->SetObjectField(TEXT("from"), From);
	Connection->SetObjectField(TEXT("to"), To);
	Request->SetArrayField(TEXT("connections"), { MakeShared<FJsonValueObject>(Connection) });

	FCortexGraphPreparedPatch Preview;
	FCortexCommandResult Error;
	const bool bPreviewed = FCortexGraphPatchOps::Preflight(Blueprint, Request, Preview, Error);
	TestTrue(FString::Printf(TEXT("a second link into a linked exec input previews: %s"), *Error.ErrorMessage), bPreviewed);
	if (bPreviewed)
	{
		Request->SetBoolField(TEXT("dry_run"), false);
		Request->SetStringField(TEXT("expected_validation_hash"), Preview.ValidationHash);
		FCortexGraphPatchOutcome Outcome;
		const bool bExecuted = FCortexGraphPatchOps::Execute(Blueprint, Request, Outcome, Error);
		TestTrue(FString::Printf(TEXT("the exec-input patch applies through the command route: %s"), *Error.ErrorMessage), bExecuted);
		TestEqual(TEXT("the command route reports applied"), Outcome.ApplyStatus, FString(TEXT("applied")));
		TestEqual(TEXT("the command route readback matches the fan-in"), Outcome.ReadbackStatus, FString(TEXT("matched")));
		TestEqual(TEXT("apply keeps the existing link and adds the second"), ExistingLinkTarget->LinkedTo.Num(), 2);
	}

	CortexGraphIssue388Test::Cleanup(Package, Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue388DuplicateEdgeRefusedTest,
	"Cortex.Graph.Issue388.DuplicateEdgeRefused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue388DuplicateEdgeRefusedTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CortexGraphIssue388Test::MakeBlueprint(Package, TEXT("BP_Issue388_DuplicateEdge"));
	TestNotNull(TEXT("fixture Blueprint created"), Blueprint);
	if (!Blueprint || Blueprint->UbergraphPages.Num() == 0) return false;
	UEdGraph* Graph = Blueprint->UbergraphPages[0];

	UK2Node_IfThenElse* Target = CortexGraphIssue388Test::AddBranch(Graph);
	UEdGraphPin* TargetPin = Target->FindPin(TEXT("execute"));
	TestNotNull(TEXT("target exec pin"), TargetPin);
	if (!TargetPin) return false;

	TSharedPtr<FJsonObject> Request = CortexGraphIssue388Test::MakeRequest(Blueprint, TEXT("00000000-0000-0000-0000-000000000389"));
	TSharedPtr<FJsonObject> AddedNode = MakeShared<FJsonObject>();
	AddedNode->SetStringField(TEXT("client_id"), TEXT("added"));
	AddedNode->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
	TSharedPtr<FJsonObject> NodeParams = MakeShared<FJsonObject>();
	NodeParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	AddedNode->SetObjectField(TEXT("params"), NodeParams);
	Request->SetArrayField(TEXT("nodes"), { MakeShared<FJsonValueObject>(AddedNode) });
	TSharedPtr<FJsonObject> Connection = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> From = MakeShared<FJsonObject>();
	From->SetStringField(TEXT("client_id"), TEXT("added"));
	From->SetStringField(TEXT("pin"), TEXT("then"));
	TSharedPtr<FJsonObject> To = MakeShared<FJsonObject>();
	To->SetStringField(TEXT("node_guid"), Target->NodeGuid.ToString());
	To->SetStringField(TEXT("pin"), TEXT("execute"));
	Connection->SetObjectField(TEXT("from"), From);
	Connection->SetObjectField(TEXT("to"), To);
	Request->SetArrayField(TEXT("connections"), { MakeShared<FJsonValueObject>(Connection), MakeShared<FJsonValueObject>(Connection) });

	FCortexGraphPreparedPatch Prepared;
	FCortexCommandResult Error;
	TestFalse(TEXT("a repeated identical exec edge is refused"), FCortexGraphPatchOps::Preflight(Blueprint, Request, Prepared, Error));
	TestEqual(TEXT("the duplicate edge refusal is INVALID_OPERATION"), Error.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
	TestTrue(FString::Printf(TEXT("the duplicate edge refusal is the schema refusal: %s"), *Error.ErrorMessage),
		Error.ErrorMessage.Contains(TEXT("Schema rejected connection")));
	TestEqual(TEXT("the refused duplicate edge connects nothing in the live graph"), TargetPin->LinkedTo.Num(), 0);

	CortexGraphIssue388Test::Cleanup(Package, Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue388ConnectByNodeGuidTest,
	"Cortex.Graph.Issue388.ConnectByNodeGuid",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue388ConnectByNodeGuidTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CortexGraphIssue388Test::MakeBlueprint(Package, TEXT("BP_Issue388_ConnectGuid"));
	TestNotNull(TEXT("fixture Blueprint created"), Blueprint);
	if (!Blueprint || Blueprint->UbergraphPages.Num() == 0) return false;
	UEdGraph* Graph = Blueprint->UbergraphPages[0];

	UK2Node_IfThenElse* Source = CortexGraphIssue388Test::AddBranch(Graph);
	UK2Node_IfThenElse* Target = CortexGraphIssue388Test::AddBranch(Graph);
	UEdGraphPin* SourcePin = Source->FindPin(TEXT("then"));
	UEdGraphPin* TargetPin = Target->FindPin(TEXT("execute"));
	TestNotNull(TEXT("source pin"), SourcePin);
	TestNotNull(TEXT("target pin"), TargetPin);
	if (!SourcePin || !TargetPin) return false;

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Params->SetStringField(TEXT("source_node"), Source->NodeGuid.ToString());
	Params->SetStringField(TEXT("source_pin"), TEXT("then"));
	Params->SetStringField(TEXT("target_node"), Target->NodeGuid.ToString());
	Params->SetStringField(TEXT("target_pin"), TEXT("execute"));
	const FCortexCommandResult Connected = FCortexGraphConnectionOps::Connect(Params);
	TestTrue(FString::Printf(TEXT("graph.connect resolves node GUIDs: %s"), *Connected.ErrorMessage), Connected.bSuccess);
	TestTrue(TEXT("the GUID-addressed link exists"), SourcePin->LinkedTo.Contains(TargetPin));

	TSharedPtr<FJsonObject> UnknownParams = MakeShared<FJsonObject>();
	UnknownParams->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	UnknownParams->SetStringField(TEXT("source_node"), FGuid::NewGuid().ToString());
	UnknownParams->SetStringField(TEXT("source_pin"), TEXT("then"));
	UnknownParams->SetStringField(TEXT("target_node"), Target->NodeGuid.ToString());
	UnknownParams->SetStringField(TEXT("target_pin"), TEXT("execute"));
	const FCortexCommandResult Unknown = FCortexGraphConnectionOps::Connect(UnknownParams);
	TestFalse(TEXT("an unknown node GUID is refused"), Unknown.bSuccess);
	TestEqual(TEXT("an unknown node GUID reports NODE_NOT_FOUND"), Unknown.ErrorCode, FString(CortexErrorCodes::NodeNotFound));

	CortexGraphIssue388Test::Cleanup(Package, Blueprint);
	return true;
}
