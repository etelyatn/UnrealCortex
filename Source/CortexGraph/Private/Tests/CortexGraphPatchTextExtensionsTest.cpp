#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"
#include "CortexCommandRouter.h"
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
#include "K2Node_CreateDelegate.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_Knot.h"
#include "K2Node_VariableGet.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphPatchTextExtensionsTest
{
static void Cleanup(UPackage* Package, UBlueprint* Blueprint)
{
	FCortexGraphPatchOps::SetApplyFaultPointForTesting(NAME_None);
	FCortexGraphPatchOps::SetReadbackFaultForTesting(NAME_None);
	FCortexGraphPatchOps::ClearPreReadbackMutatorForTesting();
	if (GEditor && GEditor->Trans)
	{
		GEditor->Trans->Reset(FText::FromString(TEXT("CortexGraphPatchTextExtensionsCleanup")));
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

static UBlueprint* MakeBlueprint(UPackage*& OutPackage, const TCHAR* Name)
{
	OutPackage = CreatePackage(*FString::Printf(TEXT("/Game/Temp/%s"), Name));
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(), OutPackage, FName(Name), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (Blueprint)
	{
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
	}
	return Blueprint;
}

static UK2Node_CallFunction* AddPrint(UBlueprint* Blueprint, const TCHAR* DefaultString = nullptr)
{
	UEdGraph* Graph = Blueprint->UbergraphPages[0];
	UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph);
	Node->FunctionReference.SetExternalMember(TEXT("PrintString"), UKismetSystemLibrary::StaticClass());
	Node->AllocateDefaultPins();
	if (DefaultString)
	{
		if (UEdGraphPin* Pin = Node->FindPin(TEXT("InString")))
		{
			Pin->DefaultValue = DefaultString;
		}
	}
	Node->NodeGuid = FGuid::NewGuid();
	Graph->AddNode(Node, false, false);
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
	return Node;
}

static UK2Node_Knot* AddKnot(UBlueprint* Blueprint)
{
	UEdGraph* Graph = Blueprint->UbergraphPages[0];
	UK2Node_Knot* Node = NewObject<UK2Node_Knot>(Graph);
	Node->AllocateDefaultPins();
	Node->NodeGuid = FGuid::NewGuid();
	Graph->AddNode(Node, false, false);
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
	return Node;
}

static UK2Node_VariableGet* AddStringVarGet(UBlueprint* Blueprint, const TCHAR* VarName)
{
	FEdGraphPinType PinType;
	PinType.PinCategory = UEdGraphSchema_K2::PC_String;
	FBlueprintEditorUtils::AddMemberVariable(Blueprint, FName(VarName), PinType);
	UEdGraph* Graph = Blueprint->UbergraphPages[0];
	UK2Node_VariableGet* Node = NewObject<UK2Node_VariableGet>(Graph);
	Node->VariableReference.SetSelfMember(FName(VarName));
	Node->AllocateDefaultPins();
	Node->NodeGuid = FGuid::NewGuid();
	Graph->AddNode(Node, false, false);
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
	return Node;
}

static TSharedPtr<FJsonObject> BaseRequest(UBlueprint* Blueprint, const TCHAR* PatchId)
{
	TSharedPtr<FJsonObject> Request = MakeShared<FJsonObject>();
	Request->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Request->SetStringField(TEXT("patch_id"), PatchId);
	TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> GraphRef = MakeShared<FJsonObject>();
	GraphRef->SetStringField(TEXT("graph_guid"), Blueprint->UbergraphPages[0]->GraphGuid.ToString());
	Target->SetObjectField(TEXT("graph_ref"), GraphRef);
	Request->SetObjectField(TEXT("target"), Target);
	Request->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(Blueprint));
	TArray<TSharedPtr<FJsonValue>> Empty;
	Request->SetArrayField(TEXT("nodes"), Empty);
	Request->SetArrayField(TEXT("connections"), Empty);
	Request->SetArrayField(TEXT("pin_updates"), Empty);
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetBoolField(TEXT("compile"), false);
	Request->SetBoolField(TEXT("save"), false);
	Request->SetBoolField(TEXT("allow_noop"), true);
	return Request;
}

static TSharedPtr<FJsonObject> StringLiteral(const TCHAR* Value)
{
	TSharedPtr<FJsonObject> Literal = MakeShared<FJsonObject>();
	Literal->SetStringField(TEXT("kind"), TEXT("string"));
	Literal->SetStringField(TEXT("value"), Value);
	return Literal;
}

static UEdGraphNode* FindNode(UBlueprint* Blueprint, const FGuid& Guid)
{
	for (UEdGraph* Graph : Blueprint->UbergraphPages)
	{
		if (!Graph) continue;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node && Node->NodeGuid == Guid) return Node;
		}
	}
	return nullptr;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchTextExplicitGuidTest,
	"Cortex.Graph.Patch.TextExtensions.ExplicitGuid",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchTextExplicitGuidTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphPatchTextExtensionsTest;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = MakeBlueprint(Package, TEXT("BP_PatchTextExplicitGuid_T51"));
	if (!Blueprint) return false;
	const FGuid NodeGuid(0xABCDEF01, 0x23456789, 0xABCDEF01, 0x23456789);
	const FString GuidText = NodeGuid.ToString();
	TSharedPtr<FJsonObject> Request = BaseRequest(Blueprint, TEXT("11111111-2222-3333-4444-555555555555"));
	TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
	Node->SetStringField(TEXT("client_id"), GuidText);
	Node->SetStringField(TEXT("node_class"), TEXT("CallFunction"));
	Node->SetStringField(TEXT("node_guid"), GuidText);
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("function_name"), TEXT("PrintString"));
	Params->SetStringField(TEXT("owner_class"), TEXT("/Script/Engine.KismetSystemLibrary"));
	Node->SetObjectField(TEXT("params"), Params);
	TArray<TSharedPtr<FJsonValue>> Nodes;
	Nodes.Add(MakeShared<FJsonValueObject>(Node));
	Request->SetArrayField(TEXT("nodes"), Nodes);

	// Public apply_patch still refuses the internal-only field.
	FCortexGraphPreparedPatch PublicPrepared;
	FCortexCommandResult PublicError;
	TestFalse(TEXT("public preflight refuses node_guid"),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, PublicPrepared, PublicError));

	FCortexGraphPatchInternalOptions Options;
	Options.bAllowExplicitNodeGuids = true;
	Options.bAllowNodeRemoval = true;
	Options.TransactionLabel = TEXT("Cortex: Test Text Extensions");
	FCortexGraphPreparedPatch Prepared;
	FCortexCommandResult Error;
	TestTrue(FString::Printf(TEXT("internal preflight accepts explicit GUID: %s"), *Error.ErrorMessage),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Options, Prepared, Error));
	FCortexGraphPatchOutcome Outcome;
	TestTrue(FString::Printf(TEXT("internal apply creates explicit GUID: %s"), *Error.ErrorMessage),
		FCortexGraphPatchOps::Execute(Blueprint, Request, Options, Outcome, Error));
	TestEqual(TEXT("apply status"), Outcome.ApplyStatus, FString(TEXT("applied")));
	TestEqual(TEXT("readback status"), Outcome.ReadbackStatus, FString(TEXT("matched")));
	TestNotNull(TEXT("node exists with the exact explicit GUID"), FindNode(Blueprint, NodeGuid));

	// A second explicit request with the same identity is refused rather than replayed.
	Request->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(Blueprint));
	FCortexGraphPreparedPatch DuplicatePrepared;
	FCortexCommandResult DuplicateError;
	TestFalse(TEXT("existing explicit GUID is refused"),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Options, DuplicatePrepared, DuplicateError));

	Cleanup(Package, Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchTextRemovalTest,
	"Cortex.Graph.Patch.TextExtensions.RemovalAndRollback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchTextRemovalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphPatchTextExtensionsTest;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = MakeBlueprint(Package, TEXT("BP_PatchTextRemoval_T52"));
	if (!Blueprint) return false;
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	FCortexGraphPatchInternalOptions Options;
	Options.bAllowNodeRemoval = true;
	Options.bAllowExplicitNodeGuids = true;

	// An event terminator is refused by the removal predicate.
	{
		UEdGraph* Graph = Blueprint->UbergraphPages[0];
		UK2Node_CustomEvent* Event = NewObject<UK2Node_CustomEvent>(Graph);
		Event->CustomFunctionName = TEXT("CortexTextRemovalBlockedEvent");
		Event->AllocateDefaultPins();
		Event->NodeGuid = FGuid::NewGuid();
		Graph->AddNode(Event, false, false);
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
		TSharedPtr<FJsonObject> Request = BaseRequest(Blueprint, TEXT("21111111-2222-3333-4444-555555555551"));
		TArray<TSharedPtr<FJsonValue>> Remove;
		Remove.Add(MakeShared<FJsonValueString>(Event->NodeGuid.ToString()));
		Request->SetArrayField(TEXT("remove_nodes"), Remove);
		FCortexGraphPreparedPatch Prepared;
		FCortexCommandResult Error;
		TestFalse(TEXT("event removal is refused"),
			FCortexGraphPatchOps::Preflight(Blueprint, Request, Options, Prepared, Error));
		TestTrue(TEXT("removal refusal carries reason"),
			Error.ErrorDetails.IsValid() && Error.ErrorDetails->GetStringField(TEXT("reason")) == TEXT("removal_blocked"));
	}

	// An admitted Knot is removed and rolled back under the apply fault seam.
	for (int32 Case = 0; Case < 2; ++Case)
	{
		UK2Node_Knot* Knot = AddKnot(Blueprint);
		const FGuid KnotGuid = Knot->NodeGuid;
		TSharedPtr<FJsonObject> Request = BaseRequest(Blueprint, Case == 0
			? TEXT("21111111-2222-3333-4444-555555555552")
			: TEXT("21111111-2222-3333-4444-555555555553"));
		TArray<TSharedPtr<FJsonValue>> Remove;
		Remove.Add(MakeShared<FJsonValueString>(KnotGuid.ToString()));
		Request->SetArrayField(TEXT("remove_nodes"), Remove);
		FCortexGraphPatchOutcome Outcome;
		FCortexCommandResult Error;
		if (Case == 0)
		{
			FCortexGraphPatchOps::SetApplyFaultPointForTesting(TEXT("text_removal"));
			TestFalse(TEXT("removal fault fails apply"),
				FCortexGraphPatchOps::Execute(Blueprint, Request, Options, Outcome, Error));
			FCortexGraphPatchOps::SetApplyFaultPointForTesting(NAME_None);
			TestEqual(TEXT("removal fault rollback restored"), Outcome.RollbackStatus, FString(TEXT("restored")));
			TestNotNull(TEXT("faulted removal restored the node"), FindNode(Blueprint, KnotGuid));
		}
		else
		{
			FCortexGraphPatchOps::SetReadbackFaultForTesting(TEXT("readback_removal"));
			TestFalse(TEXT("removal readback fault fails apply"),
				FCortexGraphPatchOps::Execute(Blueprint, Request, Options, Outcome, Error));
			FCortexGraphPatchOps::SetReadbackFaultForTesting(NAME_None);
			TestEqual(TEXT("removal readback mismatch reported"), Outcome.ReadbackStatus, FString(TEXT("mismatched")));
			TestEqual(TEXT("removal readback fault rollback restored"), Outcome.RollbackStatus, FString(TEXT("restored")));
			TestNotNull(TEXT("removal readback fault restored the node"), FindNode(Blueprint, KnotGuid));
		}
	}

	// A successful removal deletes the admitted node.
	{
		UK2Node_Knot* Knot = AddKnot(Blueprint);
		const FGuid KnotGuid = Knot->NodeGuid;
		TSharedPtr<FJsonObject> Request = BaseRequest(Blueprint, TEXT("21111111-2222-3333-4444-555555555554"));
		TArray<TSharedPtr<FJsonValue>> Remove;
		Remove.Add(MakeShared<FJsonValueString>(KnotGuid.ToString()));
		Request->SetArrayField(TEXT("remove_nodes"), Remove);
		FCortexGraphPatchOutcome Outcome;
		FCortexCommandResult Error;
		TestTrue(FString::Printf(TEXT("admitted removal succeeds: %s"), *Error.ErrorMessage),
			FCortexGraphPatchOps::Execute(Blueprint, Request, Options, Outcome, Error));
		TestNull(TEXT("removed node is gone"), FindNode(Blueprint, KnotGuid));
	}

	// AdditionalReadback failure triggers rollback and leaves no added node.
	{
		const int32 NodesBefore = Blueprint->UbergraphPages[0]->Nodes.Num();
		TSharedPtr<FJsonObject> Request = BaseRequest(Blueprint, TEXT("21111111-2222-3333-4444-555555555555"));
		TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
		Node->SetStringField(TEXT("client_id"), TEXT("roundtrip_node"));
		Node->SetStringField(TEXT("node_class"), TEXT("CallFunction"));
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("function_name"), TEXT("PrintString"));
		Params->SetStringField(TEXT("owner_class"), TEXT("/Script/Engine.KismetSystemLibrary"));
		Node->SetObjectField(TEXT("params"), Params);
		TArray<TSharedPtr<FJsonValue>> Nodes;
		Nodes.Add(MakeShared<FJsonValueObject>(Node));
		Request->SetArrayField(TEXT("nodes"), Nodes);
		FCortexGraphPatchInternalOptions ReadbackOptions = Options;
		ReadbackOptions.AdditionalReadback = [](UBlueprint*, const FCortexGraphPatchLocators&, FString& OutFailure)
		{
			OutFailure = TEXT("injected round-trip mismatch");
			return false;
		};
		FCortexGraphPatchOutcome Outcome;
		FCortexCommandResult Error;
		TestFalse(TEXT("AdditionalReadback failure fails apply"),
			FCortexGraphPatchOps::Execute(Blueprint, Request, ReadbackOptions, Outcome, Error));
		TestEqual(TEXT("AdditionalReadback failure rolls back"), Outcome.RollbackStatus, FString(TEXT("restored")));
		TestEqual(TEXT("AdditionalReadback failure leaves node count unchanged"),
			Blueprint->UbergraphPages[0]->Nodes.Num(), NodesBefore);
		TestTrue(TEXT("AdditionalReadback failure reports VerificationFailed"),
			Error.ErrorCode == CortexErrorCodes::VerificationFailed);
	}

	Cleanup(Package, Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphPatchDisconnectPinUpdateTest,
	"Cortex.Graph.Patch.TextExtensions.DisconnectBeforePinUpdate",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphPatchDisconnectPinUpdateTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphPatchTextExtensionsTest;
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = MakeBlueprint(Package, TEXT("BP_PatchTextDisconnect_T53"));
	if (!Blueprint) return false;
	UK2Node_CallFunction* Print = AddPrint(Blueprint, nullptr);
	UK2Node_VariableGet* Get = AddStringVarGet(Blueprint, TEXT("CortexPatchTextVar"));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	UEdGraphPin* GetOut = Get->FindPin(TEXT("CortexPatchTextVar"), EGPD_Output);
	UEdGraphPin* PrintIn = Print->FindPin(TEXT("InString"), EGPD_Input);
	if (!GetOut || !PrintIn)
	{
		Cleanup(Package, Blueprint);
		return false;
	}
	GetOut->MakeLinkTo(PrintIn);
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);

	TSharedPtr<FJsonObject> Request = BaseRequest(Blueprint, TEXT("31111111-2222-3333-4444-555555555555"));
	TSharedPtr<FJsonObject> Disconnect = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> From = MakeShared<FJsonObject>();
	From->SetStringField(TEXT("node_guid"), Get->NodeGuid.ToString());
	From->SetStringField(TEXT("pin"), TEXT("CortexPatchTextVar"));
	TSharedPtr<FJsonObject> To = MakeShared<FJsonObject>();
	To->SetStringField(TEXT("node_guid"), Print->NodeGuid.ToString());
	To->SetStringField(TEXT("pin"), TEXT("InString"));
	Disconnect->SetObjectField(TEXT("from"), From);
	Disconnect->SetObjectField(TEXT("to"), To);
	TArray<TSharedPtr<FJsonValue>> Disconnects;
	Disconnects.Add(MakeShared<FJsonValueObject>(Disconnect));
	Request->SetArrayField(TEXT("disconnect"), Disconnects);

	TSharedPtr<FJsonObject> Update = MakeShared<FJsonObject>();
	Update->SetStringField(TEXT("node_guid"), Print->NodeGuid.ToString());
	Update->SetStringField(TEXT("pin"), TEXT("InString"));
	Update->SetObjectField(TEXT("default"), StringLiteral(TEXT("patched")));
	TArray<TSharedPtr<FJsonValue>> Updates;
	Updates.Add(MakeShared<FJsonValueObject>(Update));
	Request->SetArrayField(TEXT("pin_updates"), Updates);

	Request->SetBoolField(TEXT("dry_run"), true);
	FCortexGraphPreparedPatch Prepared;
	FCortexCommandResult Error;
	TestTrue(FString::Printf(TEXT("preflight accepts disconnect plus pin_update: %s"), *Error.ErrorMessage),
		FCortexGraphPatchOps::Preflight(Blueprint, Request, Prepared, Error));
	Request->SetBoolField(TEXT("dry_run"), false);
	Request->SetStringField(TEXT("expected_validation_hash"), Prepared.ValidationHash);
	FCortexGraphPatchOutcome Outcome;
	TestTrue(FString::Printf(TEXT("apply disconnect plus pin_update succeeds: %s"), *Error.ErrorMessage),
		FCortexGraphPatchOps::Execute(Blueprint, Request, Outcome, Error));
	TestEqual(TEXT("disconnected link is gone"), PrintIn->LinkedTo.Num(), 0);
	TestEqual(TEXT("disconnected input carries the new default"), PrintIn->DefaultValue, FString(TEXT("patched")));

	Cleanup(Package, Blueprint);
	return true;
}

#endif
