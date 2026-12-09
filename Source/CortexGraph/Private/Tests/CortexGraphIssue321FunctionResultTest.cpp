#include "Misc/AutomationTest.h"

#include "CortexCommandRouter.h"
#include "CortexGraphCommandHandler.h"
#include "CortexGraphMigrationTestTypes.h"
#include "CortexGraphTestContentRoot.h"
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
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Operations/CortexGraphMigrationOps.h"
#include "Operations/CortexGraphPatchState.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphIssue321Test
{
UBlueprint* CreateBlueprint(UClass* ParentClass, const TCHAR* Name, UPackage*& OutPackage)
{
	FString OwnedPackageName;
	OutPackage = CreateCortexGraphTestPackage(Name, OwnedPackageName);
	return FKismetEditorUtilities::CreateBlueprint(
		ParentClass, OutPackage, FName(Name), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
}

void Cleanup(UPackage* Package, UBlueprint* Blueprint)
{
	if (GEditor && GEditor->Trans)
	{
		GEditor->Trans->Reset(FText::FromString(TEXT("CortexGraphIssue321TestCleanup")));
	}
	if (Blueprint)
	{
		Blueprint->ClearFlags(RF_Standalone);
		Blueprint->MarkAsGarbage();
	}
	if (Package)
	{
		Package->ClearFlags(RF_Standalone);
		Package->MarkAsGarbage();
	}
}

void RegisterGraphDomain(FCortexCommandRouter& Router)
{
	Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.1"), MakeShared<FCortexGraphCommandHandler>());
}

UEdGraph* AddUserFunctionWithOutputs(UBlueprint* Blueprint, const TCHAR* FuncName, UK2Node_FunctionEntry*& OutEntry, UK2Node_FunctionResult*& OutResult)
{
	UEdGraph* FunctionGraph = FBlueprintEditorUtils::CreateNewGraph(
		Blueprint, FName(FuncName), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	FBlueprintEditorUtils::AddFunctionGraph<UClass>(Blueprint, FunctionGraph, true, nullptr);

	OutEntry = nullptr;
	for (UEdGraphNode* Node : FunctionGraph->Nodes)
	{
		if (UK2Node_FunctionEntry* Entry = Cast<UK2Node_FunctionEntry>(Node))
		{
			OutEntry = Entry;
			break;
		}
	}
	OutResult = OutEntry ? FBlueprintEditorUtils::FindOrCreateFunctionResultNode(OutEntry) : nullptr;
	if (OutResult)
	{
		FEdGraphPinType IntType;
		IntType.PinCategory = UEdGraphSchema_K2::PC_Int;
		OutResult->CreateUserDefinedPin(TEXT("ReturnValue"), IntType, EGPD_Input);

		FEdGraphPinType BoolType;
		BoolType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
		OutResult->CreateUserDefinedPin(TEXT("OutFlag"), BoolType, EGPD_Input);
	}
	return FunctionGraph;
}

UEdGraph* AddOverrideFunctionGraph(UBlueprint* Blueprint, UClass* DeclaringClass, const TCHAR* FuncName)
{
	UEdGraph* FunctionGraph = FBlueprintEditorUtils::CreateNewGraph(
		Blueprint, FName(FuncName), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	FBlueprintEditorUtils::AddFunctionGraph(Blueprint, FunctionGraph, false, DeclaringClass);
	return FunctionGraph;
}

TArray<UK2Node_FunctionResult*> GetResultNodes(UEdGraph* Graph)
{
	TArray<UK2Node_FunctionResult*> Result;
	if (Graph)
	{
		Graph->GetNodesOfClass(Result);
	}
	return Result;
}

bool JsonPinsContain(const TArray<TSharedPtr<FJsonValue>>* Pins, const FString& Name)
{
	if (!Pins)
	{
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Pins)
	{
		const TSharedPtr<FJsonObject> Obj = Value.IsValid() ? Value->AsObject() : nullptr;
		if (Obj.IsValid() && Obj->GetStringField(TEXT("name")) == Name)
		{
			return true;
		}
	}
	return false;
}

TArray<TSharedPtr<FJsonValue>> StringArray(const TArray<FString>& Values)
{
	TArray<TSharedPtr<FJsonValue>> Array;
	for (const FString& Value : Values)
	{
		Array.Add(MakeShared<FJsonValueString>(Value));
	}
	return Array;
}

bool ArrayContainsString(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, const FString& Expected)
{
	const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
	if (!Object.IsValid() || !Object->TryGetArrayField(Field, Array) || Array == nullptr)
	{
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Array)
	{
		FString Text;
		if (Value.IsValid() && Value->TryGetString(Text) && Text == Expected)
		{
			return true;
		}
	}
	return false;
}

bool KeptContainsNode(const TSharedPtr<FJsonObject>& Object, const FString& NodeId)
{
	const TArray<TSharedPtr<FJsonValue>>* Kept = nullptr;
	if (!Object.IsValid() || !Object->TryGetArrayField(TEXT("kept"), Kept) || Kept == nullptr)
	{
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Kept)
	{
		const TSharedPtr<FJsonObject> Item = Value.IsValid() ? Value->AsObject() : nullptr;
		if (Item.IsValid() && Item->GetStringField(TEXT("node_id")) == NodeId && !Item->GetStringField(TEXT("reason")).IsEmpty())
		{
			return true;
		}
	}
	return false;
}

UEdGraphNode* FindNodeByName(UEdGraph* Graph, const FString& NodeId)
{
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (Node && Node->GetName() == NodeId)
		{
			return Node;
		}
	}
	return nullptr;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue321AddNodeFunctionResultTest,
	"Cortex.Graph.Issue321.FunctionResult.AddNodeReceivesSignaturePins",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue321AddNodeFunctionResultTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue321Test;

	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CreateBlueprint(ACortexGraphMigrationFixtureActor::StaticClass(), TEXT("BP_Issue321AddNode"), Package);
	if (!TestNotNull(TEXT("fixture Blueprint created"), Blueprint)) { return false; }

	UK2Node_FunctionEntry* UserEntry = nullptr;
	UK2Node_FunctionResult* UserPrimary = nullptr;
	UEdGraph* UserGraph = AddUserFunctionWithOutputs(Blueprint, TEXT("UserFn"), UserEntry, UserPrimary);
	UEdGraph* OverrideGraph = AddOverrideFunctionGraph(Blueprint, ACortexGraphMigrationFixtureActor::StaticClass(), TEXT("ComputeScore"));
	if (!TestTrue(TEXT("function graphs created"), UserGraph != nullptr && UserPrimary != nullptr && OverrideGraph != nullptr))
	{
		Cleanup(Package, Blueprint);
		return false;
	}

	FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::SkipSave);

	FCortexCommandRouter Router;
	CortexGraphIssue321Test::RegisterGraphDomain(Router);
	const FString AssetPath = Blueprint->GetPathName();

	// 1. User-created Blueprint function: adding a second result node copies the signature pins.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("graph_name"), UserGraph->GetName());
		Params->SetStringField(TEXT("node_class"), TEXT("K2Node_FunctionResult"));
		const FCortexCommandResult AddResult = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(FString::Printf(TEXT("add_node K2Node_FunctionResult on UserFn succeeds: %s"), *AddResult.ErrorMessage), AddResult.bSuccess);

		if (AddResult.bSuccess && AddResult.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Pins = nullptr;
			TestTrue(TEXT("add_node response includes pins"), AddResult.Data->TryGetArrayField(TEXT("pins"), Pins) && Pins != nullptr);
			TestTrue(TEXT("response pins include execute"), JsonPinsContain(Pins, TEXT("execute")));
			TestTrue(TEXT("response pins include ReturnValue"), JsonPinsContain(Pins, TEXT("ReturnValue")));
			TestTrue(TEXT("response pins include OutFlag"), JsonPinsContain(Pins, TEXT("OutFlag")));

			const FString AddedId = AddResult.Data->GetStringField(TEXT("node_id"));
			UEdGraphNode* AddedNode = FindNodeByName(UserGraph, AddedId);
			if (TestNotNull(TEXT("added result node exists in graph"), AddedNode))
			{
				UEdGraphPin* RetPin = AddedNode->FindPin(TEXT("ReturnValue"), EGPD_Input);
				UEdGraphPin* FlagPin = AddedNode->FindPin(TEXT("OutFlag"), EGPD_Input);
				TestNotNull(TEXT("live ReturnValue input pin exists"), RetPin);
				TestNotNull(TEXT("live OutFlag input pin exists"), FlagPin);
				if (RetPin) { TestEqual(TEXT("ReturnValue category is int"), RetPin->PinType.PinCategory, UEdGraphSchema_K2::PC_Int); }
				if (FlagPin) { TestEqual(TEXT("OutFlag category is bool"), FlagPin->PinType.PinCategory, UEdGraphSchema_K2::PC_Boolean); }
			}
		}
	}

	// 2. Non-editable override function: adding a second result node gets inherited FunctionReference pins.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("graph_name"), OverrideGraph->GetName());
		Params->SetStringField(TEXT("node_class"), TEXT("K2Node_FunctionResult"));
		const FCortexCommandResult AddResult = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(FString::Printf(TEXT("add_node K2Node_FunctionResult on ComputeScore succeeds: %s"), *AddResult.ErrorMessage), AddResult.bSuccess);

		if (AddResult.bSuccess && AddResult.Data.IsValid())
		{
			const FString AddedId = AddResult.Data->GetStringField(TEXT("node_id"));
			UEdGraphNode* AddedNode = FindNodeByName(OverrideGraph, AddedId);
			if (TestNotNull(TEXT("added override result node exists"), AddedNode))
			{
				TestNotNull(TEXT("override ReturnValue pin exists"), AddedNode->FindPin(TEXT("ReturnValue"), EGPD_Input));
				TestNotNull(TEXT("override OutIds pin exists"), AddedNode->FindPin(TEXT("OutIds"), EGPD_Input));
			}
		}
	}

	// 3. Adding a function result node to an EventGraph is refused and mutates nothing.
	{
		UEdGraph* EventGraph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
		const int32 EventNodesBefore = EventGraph ? EventGraph->Nodes.Num() : 0;
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("K2Node_FunctionResult"));
		const FCortexCommandResult Refused = Router.Execute(TEXT("graph.add_node"), Params);
		TestFalse(TEXT("add_node K2Node_FunctionResult on EventGraph is refused"), Refused.bSuccess);
		TestEqual(TEXT("refusal is INVALID_OPERATION"), Refused.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
		if (EventGraph)
		{
			TestEqual(TEXT("EventGraph node count unchanged"), EventGraph->Nodes.Num(), EventNodesBefore);
		}
	}

	// 4. Blueprint compiles without errors when a second synced result node is present.
	FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::SkipSave);
	TestNotEqual(TEXT("Blueprint compiles without BS_Error"), Blueprint->Status.GetValue(), EBlueprintStatus::BS_Error);

	Cleanup(Package, Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue321ApplyPatchFunctionResultTest,
	"Cortex.Graph.Issue321.FunctionResult.ApplyPatchReceivesSignaturePins",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue321ApplyPatchFunctionResultTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue321Test;

	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CreateBlueprint(AActor::StaticClass(), TEXT("BP_Issue321Patch"), Package);
	if (!TestNotNull(TEXT("fixture Blueprint created"), Blueprint)) { return false; }

	UK2Node_FunctionEntry* Entry = nullptr;
	UK2Node_FunctionResult* Primary = nullptr;
	UEdGraph* UserGraph = AddUserFunctionWithOutputs(Blueprint, TEXT("UserFn"), Entry, Primary);
	if (!TestTrue(TEXT("UserFn graph created"), UserGraph != nullptr && Primary != nullptr))
	{
		Cleanup(Package, Blueprint);
		return false;
	}
	FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::SkipSave);

	FCortexCommandRouter Router;
	CortexGraphIssue321Test::RegisterGraphDomain(Router);

	auto BuildPatch = [&](UEdGraph* Graph, const TCHAR* GraphKind, const TCHAR* PatchId, bool bWithDefaults)
	{
		EnsureCortexGraphTestTempContentRoot();
		TSharedPtr<FJsonObject> GraphRef = MakeShared<FJsonObject>();
		GraphRef->SetStringField(TEXT("graph_guid"), Graph->GraphGuid.ToString());
		GraphRef->SetStringField(TEXT("graph_kind"), GraphKind);
		TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
		Target->SetObjectField(TEXT("graph_ref"), GraphRef);

		TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
		Node->SetStringField(TEXT("client_id"), TEXT("res2"));
		Node->SetStringField(TEXT("node_class"), TEXT("K2Node_FunctionResult"));
		if (bWithDefaults)
		{
			TSharedPtr<FJsonObject> RetVal = MakeShared<FJsonObject>();
			RetVal->SetStringField(TEXT("kind"), TEXT("int"));
			RetVal->SetNumberField(TEXT("value"), 42);
			TSharedPtr<FJsonObject> FlagVal = MakeShared<FJsonObject>();
			FlagVal->SetStringField(TEXT("kind"), TEXT("bool"));
			FlagVal->SetBoolField(TEXT("value"), true);
			TSharedPtr<FJsonObject> Defaults = MakeShared<FJsonObject>();
			Defaults->SetObjectField(TEXT("ReturnValue"), RetVal);
			Defaults->SetObjectField(TEXT("OutFlag"), FlagVal);
			Node->SetObjectField(TEXT("defaults"), Defaults);
		}

		TSharedPtr<FJsonObject> Request = MakeShared<FJsonObject>();
		Request->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Request->SetStringField(TEXT("patch_id"), PatchId);
		Request->SetObjectField(TEXT("target"), Target);
		Request->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(Blueprint));
		Request->SetArrayField(TEXT("nodes"), { MakeShared<FJsonValueObject>(Node) });
		const TArray<TSharedPtr<FJsonValue>> Empty;
		Request->SetArrayField(TEXT("connections"), Empty);
		Request->SetBoolField(TEXT("dry_run"), true);
		Request->SetBoolField(TEXT("compile"), true);
		Request->SetBoolField(TEXT("save"), false);
		Request->SetBoolField(TEXT("allow_noop"), false);
		return Request;
	};

	// 1. Preview & Apply on function graph with defaults on ReturnValue & OutFlag (and no node_guid references).
	{
		TSharedPtr<FJsonObject> Request = BuildPatch(UserGraph, TEXT("function"), TEXT("00000000-0000-0000-0000-000000321001"), true);
		const FCortexCommandResult Preview = Router.Execute(TEXT("graph.apply_patch"), Request);
		TestTrue(FString::Printf(TEXT("apply_patch preview succeeds: %s"), *Preview.ErrorMessage), Preview.bSuccess);
		if (Preview.bSuccess && Preview.Data.IsValid())
		{
			Request->SetBoolField(TEXT("dry_run"), false);
			Request->SetStringField(TEXT("expected_validation_hash"), Preview.Data->GetStringField(TEXT("validation_hash")));
			const FCortexCommandResult Applied = Router.Execute(TEXT("graph.apply_patch"), Request);
			TestTrue(FString::Printf(TEXT("apply_patch apply succeeds: %s"), *Applied.ErrorMessage), Applied.bSuccess);
			if (Applied.Data.IsValid())
			{
				TestEqual(TEXT("readback_status matched"), Applied.Data->GetStringField(TEXT("readback_status")), FString(TEXT("matched")));
				TestNotEqual(TEXT("Blueprint compiled cleanly"), Blueprint->Status.GetValue(), EBlueprintStatus::BS_Error);
			}
		}

		TArray<UK2Node_FunctionResult*> ResultNodes = GetResultNodes(UserGraph);
		TestEqual(TEXT("function graph now has two result nodes"), ResultNodes.Num(), 2);
		UK2Node_FunctionResult* Second = nullptr;
		for (UK2Node_FunctionResult* Candidate : ResultNodes)
		{
			if (Candidate != Primary)
			{
				Second = Candidate;
			}
		}
		if (TestNotNull(TEXT("second result node exists"), Second))
		{
			UEdGraphPin* RetPin = Second->FindPin(TEXT("ReturnValue"), EGPD_Input);
			UEdGraphPin* FlagPin = Second->FindPin(TEXT("OutFlag"), EGPD_Input);
			TestNotNull(TEXT("patch result node has ReturnValue pin"), RetPin);
			TestNotNull(TEXT("patch result node has OutFlag pin"), FlagPin);
			if (RetPin) { TestEqual(TEXT("ReturnValue default applied"), RetPin->DefaultValue, FString(TEXT("42"))); }
			if (FlagPin) { TestEqual(TEXT("OutFlag default applied"), FlagPin->DefaultValue, FString(TEXT("true"))); }
		}

		// Idempotent replay with the same patch_id reuses the synced result node cleanly.
		Request->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(Blueprint));
		Request->SetBoolField(TEXT("dry_run"), true);
		Request->RemoveField(TEXT("expected_validation_hash"));
		const FCortexCommandResult ReplayPreview = Router.Execute(TEXT("graph.apply_patch"), Request);
		TestTrue(FString::Printf(TEXT("replay preview succeeds: %s"), *ReplayPreview.ErrorMessage), ReplayPreview.bSuccess);
		if (ReplayPreview.bSuccess && ReplayPreview.Data.IsValid())
		{
			Request->SetBoolField(TEXT("dry_run"), false);
			Request->SetStringField(TEXT("expected_validation_hash"), ReplayPreview.Data->GetStringField(TEXT("validation_hash")));
			const FCortexCommandResult ReplayApplied = Router.Execute(TEXT("graph.apply_patch"), Request);
			TestTrue(FString::Printf(TEXT("replay apply succeeds: %s"), *ReplayApplied.ErrorMessage), ReplayApplied.bSuccess);
			if (ReplayApplied.Data.IsValid())
			{
				TestEqual(TEXT("replay reports unchanged"), ReplayApplied.Data->GetStringField(TEXT("apply_status")), FString(TEXT("unchanged")));
			}
			TestEqual(TEXT("replay keeps two result nodes"), GetResultNodes(UserGraph).Num(), 2);
		}
	}

	// 2. Preview on EventGraph is refused as incompatible.
	{
		UEdGraph* EventGraph = FBlueprintEditorUtils::FindEventGraph(Blueprint);
		if (EventGraph)
		{
			TSharedPtr<FJsonObject> BadRequest = BuildPatch(EventGraph, TEXT("ubergraph"), TEXT("00000000-0000-0000-0000-000000321002"), false);
			const FCortexCommandResult Refused = Router.Execute(TEXT("graph.apply_patch"), BadRequest);
			TestFalse(TEXT("apply_patch K2Node_FunctionResult on EventGraph is refused"), Refused.bSuccess);
			TestEqual(TEXT("refusal is INVALID_OPERATION"), Refused.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
		}
	}

	Cleanup(Package, Blueprint);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue321RemoveNodesFunctionResultTest,
	"Cortex.Graph.Issue321.FunctionResult.RemoveNodesKeepsAtLeastOne",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue321RemoveNodesFunctionResultTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexGraphIssue321Test;

	UPackage* Package = nullptr;
	UBlueprint* Blueprint = CreateBlueprint(ACortexGraphMigrationFixtureActor::StaticClass(), TEXT("BP_Issue321Remove"), Package);
	if (!TestNotNull(TEXT("fixture Blueprint created"), Blueprint)) { return false; }

	UK2Node_FunctionEntry* Entry = nullptr;
	UK2Node_FunctionResult* Primary = nullptr;
	UEdGraph* UserGraph = AddUserFunctionWithOutputs(Blueprint, TEXT("UserFn"), Entry, Primary);
	UEdGraph* OverrideGraph = AddOverrideFunctionGraph(Blueprint, ACortexGraphMigrationFixtureActor::StaticClass(), TEXT("ComputeScore"));
	if (!TestTrue(TEXT("graphs created"), UserGraph != nullptr && Entry != nullptr && Primary != nullptr && OverrideGraph != nullptr))
	{
		Cleanup(Package, Blueprint);
		return false;
	}

	FCortexCommandRouter Router;
	CortexGraphIssue321Test::RegisterGraphDomain(Router);
	const FString AssetPath = Blueprint->GetPathName();

	auto AddSecondResult = [&](UEdGraph* Graph) -> FString
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("graph_name"), Graph->GetName());
		Params->SetStringField(TEXT("node_class"), TEXT("K2Node_FunctionResult"));
		const FCortexCommandResult Res = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(FString::Printf(TEXT("add_node second result succeeds: %s"), *Res.ErrorMessage), Res.bSuccess);
		return (Res.bSuccess && Res.Data.IsValid()) ? Res.Data->GetStringField(TEXT("node_id")) : FString();
	};

	auto RemoveNodes = [&](UEdGraph* Graph, const TCHAR* IdField, const TArray<FString>& Ids, bool bDryRun)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("graph_name"), Graph->GetName());
		Params->SetArrayField(IdField, StringArray(Ids));
		Params->SetBoolField(TEXT("dry_run"), bDryRun);
		return Router.Execute(TEXT("graph.remove_nodes"), Params);
	};

	const FString PrimaryId = Primary->GetName();
	const FString ExtraId = AddSecondResult(UserGraph);
	if (ExtraId.IsEmpty())
	{
		Cleanup(Package, Blueprint);
		return false;
	}

	// 1. Dry-run removing the extra result node previews its removal without keeping it.
	{
		const FCortexCommandResult Preview = RemoveNodes(UserGraph, TEXT("node_ids"), { ExtraId }, true);
		TestTrue(FString::Printf(TEXT("dry_run remove extra result succeeds: %s"), *Preview.ErrorMessage), Preview.bSuccess);
		if (Preview.Data.IsValid())
		{
			TestEqual(TEXT("dry_run removed_count is 1"), static_cast<int32>(Preview.Data->GetNumberField(TEXT("removed_count"))), 1);
			TestTrue(TEXT("ExtraId listed in removed_node_ids"), ArrayContainsString(Preview.Data, TEXT("removed_node_ids"), ExtraId));
			TestFalse(TEXT("ExtraId not in kept"), KeptContainsNode(Preview.Data, ExtraId));
		}
		TestEqual(TEXT("dry_run leaves 2 result nodes"), GetResultNodes(UserGraph).Num(), 2);
	}

	// 2. Apply removing the extra result node removes it, and undo restores it.
	{
		const FCortexCommandResult Applied = RemoveNodes(UserGraph, TEXT("node_ids"), { ExtraId }, false);
		TestTrue(FString::Printf(TEXT("remove extra result succeeds: %s"), *Applied.ErrorMessage), Applied.bSuccess);
		if (Applied.Data.IsValid())
		{
			TestEqual(TEXT("removed_count is 1"), static_cast<int32>(Applied.Data->GetNumberField(TEXT("removed_count"))), 1);
		}
		TestNull(TEXT("extra result node is gone"), FindNodeByName(UserGraph, ExtraId));
		TestNotNull(TEXT("primary result node remains"), FindNodeByName(UserGraph, PrimaryId));
		TestTrue(TEXT("undo restores extra result node"), GEditor && GEditor->UndoTransaction());
		TestEqual(TEXT("undo leaves 2 result nodes"), GetResultNodes(UserGraph).Num(), 2);
	}

	// 3. Targeting both result nodes keeps one (Primary) and removes the extra one.
	{
		const FCortexCommandResult Applied = RemoveNodes(UserGraph, TEXT("node_ids"), { PrimaryId, ExtraId }, false);
		TestTrue(FString::Printf(TEXT("remove both results keeps one: %s"), *Applied.ErrorMessage), Applied.bSuccess);
		if (Applied.Data.IsValid())
		{
			TestEqual(TEXT("removed_count is 1"), static_cast<int32>(Applied.Data->GetNumberField(TEXT("removed_count"))), 1);
			TestTrue(TEXT("extra result removed"), ArrayContainsString(Applied.Data, TEXT("removed_node_ids"), ExtraId));
			TestTrue(TEXT("primary result reported in kept"), KeptContainsNode(Applied.Data, PrimaryId));
		}
		TestEqual(TEXT("exactly one result node remains"), GetResultNodes(UserGraph).Num(), 1);
		TestNotNull(TEXT("primary result stays in graph"), FindNodeByName(UserGraph, PrimaryId));
		TestTrue(TEXT("undo restores extra result node"), GEditor && GEditor->UndoTransaction());
		TestEqual(TEXT("undo restores 2 result nodes"), GetResultNodes(UserGraph).Num(), 2);
	}

	// 4. keep_node_ids=[Entry] keeps Entry and one result node, removing the extra result node.
	{
		const FCortexCommandResult Applied = RemoveNodes(UserGraph, TEXT("keep_node_ids"), { Entry->GetName() }, false);
		TestTrue(FString::Printf(TEXT("keep_node_ids removes extra result: %s"), *Applied.ErrorMessage), Applied.bSuccess);
		if (Applied.Data.IsValid())
		{
			TestEqual(TEXT("removed_count is 1"), static_cast<int32>(Applied.Data->GetNumberField(TEXT("removed_count"))), 1);
			TestTrue(TEXT("extra result removed"), ArrayContainsString(Applied.Data, TEXT("removed_node_ids"), ExtraId));
			TestTrue(TEXT("primary result reported in kept"), KeptContainsNode(Applied.Data, PrimaryId));
		}
		TestEqual(TEXT("exactly one result node remains"), GetResultNodes(UserGraph).Num(), 1);
	}

	// 5. Removing the last remaining result node keeps it in kept and removes nothing.
	{
		const FCortexCommandResult LastKept = RemoveNodes(UserGraph, TEXT("node_ids"), { PrimaryId }, false);
		TestTrue(FString::Printf(TEXT("attempting to remove last result returns success with kept: %s"), *LastKept.ErrorMessage), LastKept.bSuccess);
		if (LastKept.Data.IsValid())
		{
			TestEqual(TEXT("removed_count is 0"), static_cast<int32>(LastKept.Data->GetNumberField(TEXT("removed_count"))), 0);
			TestTrue(TEXT("last result reported in kept"), KeptContainsNode(LastKept.Data, PrimaryId));
		}
		TestEqual(TEXT("last result node remains"), GetResultNodes(UserGraph).Num(), 1);
	}

	// 6. Non-editable override function: extra result node can be removed while keeping at least one.
	{
		const FString OverrideExtraId = AddSecondResult(OverrideGraph);
		if (!OverrideExtraId.IsEmpty())
		{
			const FCortexCommandResult Removed = RemoveNodes(OverrideGraph, TEXT("node_ids"), { OverrideExtraId }, false);
			TestTrue(FString::Printf(TEXT("remove extra override result succeeds: %s"), *Removed.ErrorMessage), Removed.bSuccess);
			if (Removed.Data.IsValid())
			{
				TestEqual(TEXT("override extra removed_count is 1"), static_cast<int32>(Removed.Data->GetNumberField(TEXT("removed_count"))), 1);
			}
			TestEqual(TEXT("override graph keeps one result node"), GetResultNodes(OverrideGraph).Num(), 1);
		}
	}

	Cleanup(Package, Blueprint);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
