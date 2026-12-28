#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"

#include "CortexCommandRouter.h"
#include "CortexGraphCommandHandler.h"
#include "CortexGraphTestContentRoot.h"
#include "Operations/CortexGraphPatchState.h"
#include "Curves/CurveFloat.h"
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
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_GenericCreateObject.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexGraphIssue339Test
{
	struct FFixture
	{
		UPackage* Package = nullptr;
		UBlueprint* Blueprint = nullptr;
		UEdGraph* Graph = nullptr;
	};

	FFixture MakeFixture(const TCHAR* Name)
	{
		FFixture Fixture;
		FString OwnedPackageName;
		Fixture.Package = CreateCortexGraphTestPackage(Name, OwnedPackageName);
		Fixture.Blueprint = FKismetEditorUtilities::CreateBlueprint(
			AActor::StaticClass(), Fixture.Package, FName(Name), BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		Fixture.Graph = Fixture.Blueprint && Fixture.Blueprint->UbergraphPages.Num() > 0
			? Fixture.Blueprint->UbergraphPages[0] : nullptr;
		return Fixture;
	}

	void Cleanup(FFixture& Fixture)
	{
		if (Fixture.Blueprint)
		{
			Fixture.Blueprint->ClearFlags(RF_Standalone);
			CortexTest::Retire(Fixture.Blueprint);
		}
		if (Fixture.Package)
		{
			Fixture.Package->ClearFlags(RF_Standalone);
			CortexTest::Retire(Fixture.Package);
		}
		Fixture = FFixture();
	}

	TSharedPtr<FJsonObject> FindPinEntry(const TSharedPtr<FJsonObject>& Node, const TCHAR* PinName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Pins = nullptr;
		if (!Node.IsValid() || !Node->TryGetArrayField(TEXT("pins"), Pins) || Pins == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Pins)
		{
			const TSharedPtr<FJsonObject> Pin = Value->AsObject();
			if (Pin.IsValid() && Pin->GetStringField(TEXT("name")) == PinName)
			{
				return Pin;
			}
		}
		return nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue339ClassPinDefaultTest,
	"Cortex.Graph.Issue339.ClassPinDefaultValue",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue339ClassPinDefaultTest::RunTest(const FString& Parameters)
{
	using namespace CortexGraphIssue339Test;
	(void)Parameters;
	FFixture Fixture = MakeFixture(TEXT("BP_Issue339ClassPin"));
	if (!TestTrue(TEXT("Fixture Blueprint and graph"), Fixture.Blueprint != nullptr && Fixture.Graph != nullptr))
	{
		Cleanup(Fixture);
		return false;
	}

	UK2Node_GenericCreateObject* Node = NewObject<UK2Node_GenericCreateObject>(Fixture.Graph);
	Node->CreateNewGuid();
	Fixture.Graph->AddNode(Node, false, false);
	Node->AllocateDefaultPins();
	UEdGraphPin* ClassPin = Node->GetClassPin();
	TestNotNull(TEXT("Class pin"), ClassPin);
	if (ClassPin == nullptr)
	{
		Cleanup(Fixture);
		return false;
	}
	ClassPin->DefaultObject = UCurveFloat::StaticClass();
	ClassPin->DefaultValue = TEXT("None");

	FCortexGraphCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	Params->SetStringField(TEXT("node_id"), Node->GetName());
	const FCortexCommandResult Result = Handler.Execute(TEXT("get_subgraph"), Params);
	TestTrue(TEXT("get_subgraph succeeds"), Result.bSuccess);
	if (Result.bSuccess && Result.Data.IsValid())
	{
		const TSharedPtr<FJsonObject> Pin = FindPinEntry(Result.Data, TEXT("Class"));
		if (TestTrue(TEXT("Class pin serialized"), Pin.IsValid()))
		{
			TestEqual(TEXT("default_value reports the selected class"),
				Pin->GetStringField(TEXT("default_value")), UCurveFloat::StaticClass()->GetPathName());
			const TSharedPtr<FJsonObject>* Descriptor = nullptr;
			if (TestTrue(TEXT("default_descriptor present"), Pin->TryGetObjectField(TEXT("default_descriptor"), Descriptor)))
			{
				TestEqual(TEXT("default_descriptor keeps the same path"),
					(*Descriptor)->GetStringField(TEXT("path")), UCurveFloat::StaticClass()->GetPathName());
			}
		}
	}
	Cleanup(Fixture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue339PlacementAliasTest,
	"Cortex.Graph.Issue339.PlacementAliases",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue339PlacementAliasTest::RunTest(const FString& Parameters)
{
	using namespace CortexGraphIssue339Test;
	(void)Parameters;
	FFixture Fixture = MakeFixture(TEXT("BP_Issue339Placement"));
	if (!TestTrue(TEXT("Fixture Blueprint and graph"), Fixture.Blueprint != nullptr && Fixture.Graph != nullptr))
	{
		Cleanup(Fixture);
		return false;
	}

	UEdGraph* FunctionGraph = FBlueprintEditorUtils::CreateNewGraph(
		Fixture.Blueprint, TEXT("Issue339Function"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	FBlueprintEditorUtils::AddFunctionGraph<UClass>(Fixture.Blueprint, FunctionGraph, true, nullptr);
	UK2Node_FunctionResult* ResultNode = nullptr;
	for (UEdGraphNode* Node : FunctionGraph->Nodes)
	{
		if (UK2Node_FunctionEntry* Entry = Cast<UK2Node_FunctionEntry>(Node))
		{
			ResultNode = FBlueprintEditorUtils::FindOrCreateFunctionResultNode(Entry);
			break;
		}
	}
	if (!TestNotNull(TEXT("Function result node"), ResultNode))
	{
		Cleanup(Fixture);
		return false;
	}

	TSharedPtr<FJsonObject> Request = MakeShared<FJsonObject>();
	Request->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	Request->SetStringField(TEXT("patch_id"), TEXT("00000000-0000-0000-0000-000000003390"));
	Request->SetObjectField(TEXT("expected_fingerprint"), FCortexGraphPatchState::ComputeFingerprint(Fixture.Blueprint));
	TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> GraphRef = MakeShared<FJsonObject>();
	GraphRef->SetStringField(TEXT("graph_guid"), FunctionGraph->GraphGuid.ToString());
	Target->SetObjectField(TEXT("graph_ref"), GraphRef);
	Request->SetObjectField(TEXT("target"), Target);

	TSharedPtr<FJsonObject> NewNode = MakeShared<FJsonObject>();
	NewNode->SetStringField(TEXT("client_id"), TEXT("print"));
	NewNode->SetStringField(TEXT("node_class"), TEXT("CallFunction"));
	TSharedPtr<FJsonObject> NodeParams = MakeShared<FJsonObject>();
	NodeParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	NewNode->SetObjectField(TEXT("params"), NodeParams);
	TSharedPtr<FJsonObject> Placement = MakeShared<FJsonObject>();
	Placement->SetStringField(TEXT("relative_to"), TEXT("result"));
	Placement->SetStringField(TEXT("side"), TEXT("left"));
	Placement->SetNumberField(TEXT("gap"), 80);
	NewNode->SetObjectField(TEXT("placement"), Placement);
	TArray<TSharedPtr<FJsonValue>> Nodes;
	Nodes.Add(MakeShared<FJsonValueObject>(NewNode));
	Request->SetArrayField(TEXT("nodes"), Nodes);
	Request->SetArrayField(TEXT("connections"), TArray<TSharedPtr<FJsonValue>>());
	Request->SetBoolField(TEXT("dry_run"), true);
	Request->SetBoolField(TEXT("compile"), false);
	Request->SetBoolField(TEXT("save"), false);
	Request->SetBoolField(TEXT("allow_noop"), false);

	FCortexGraphCommandHandler Handler;
	const FCortexCommandResult Result = Handler.Execute(TEXT("apply_patch"), Request);
	TestTrue(TEXT("placement resolves the result alias"), Result.bSuccess);
	if (Result.bSuccess && Result.Data.IsValid())
	{
		const TSharedPtr<FJsonObject>* Positions = nullptr;
		if (TestTrue(TEXT("node_positions present"), Result.Data->TryGetObjectField(TEXT("node_positions"), Positions)))
		{
			const TSharedPtr<FJsonObject>* Position = nullptr;
			if (TestTrue(TEXT("print node placed"), (*Positions)->TryGetObjectField(TEXT("print"), Position)))
			{
				TestTrue(TEXT("Placed left of the result node"), (*Position)->GetNumberField(TEXT("x")) < ResultNode->NodePosX);
			}
		}
	}
	Cleanup(Fixture);
	return true;
}



IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphIssue339ClearFunctionBodyTest,
	"Cortex.Graph.Issue339.ClearFunctionBody",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexGraphIssue339ClearFunctionBodyTest::RunTest(const FString& Parameters)
{
	using namespace CortexGraphIssue339Test;
	(void)Parameters;
	FFixture Fixture = MakeFixture(TEXT("BP_Issue339ClearBody"));
	if (!TestTrue(TEXT("Fixture Blueprint and graph"), Fixture.Blueprint != nullptr && Fixture.Graph != nullptr))
	{
		Cleanup(Fixture);
		return false;
	}

	FEdGraphPinType ObjectType;
	ObjectType.PinCategory = UEdGraphSchema_K2::PC_Object;
	ObjectType.PinSubCategoryObject = UObject::StaticClass();
	FBlueprintEditorUtils::AddMemberVariable(Fixture.Blueprint, TEXT("Ref"), ObjectType);
	FBlueprintEditorUtils::AddMemberVariable(Fixture.Blueprint, TEXT("Ref2"), ObjectType);

	UEdGraph* FunctionGraph = FBlueprintEditorUtils::CreateNewGraph(
		Fixture.Blueprint, TEXT("Issue339ClearBody"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	FBlueprintEditorUtils::AddFunctionGraph<UClass>(Fixture.Blueprint, FunctionGraph, true, nullptr);
	UK2Node_FunctionEntry* Entry = nullptr;
	UK2Node_FunctionResult* ResultNode = nullptr;
	for (UEdGraphNode* Node : FunctionGraph->Nodes)
	{
		if (UK2Node_FunctionEntry* EntryCandidate = Cast<UK2Node_FunctionEntry>(Node))
		{
			Entry = EntryCandidate;
		}
		else if (UK2Node_FunctionResult* ResultCandidate = Cast<UK2Node_FunctionResult>(Node))
		{
			ResultNode = ResultCandidate;
		}
	}
	if (Entry != nullptr && ResultNode == nullptr)
	{
		ResultNode = FBlueprintEditorUtils::FindOrCreateFunctionResultNode(Entry);
	}
	if (!TestTrue(TEXT("Function terminators"), Entry != nullptr && ResultNode != nullptr))
	{
		Cleanup(Fixture);
		return false;
	}

	UBlueprint* StandardMacros = LoadObject<UBlueprint>(nullptr, TEXT("/Engine/EditorBlueprintResources/StandardMacros.StandardMacros"));
	UEdGraph* MacroGraph = nullptr;
	if (StandardMacros)
	{
		for (UEdGraph* Candidate : StandardMacros->MacroGraphs)
		{
			if (Candidate && Candidate->GetFName() == TEXT("IsValid"))
			{
				MacroGraph = Candidate;
				break;
			}
		}
	}
	if (!TestNotNull(TEXT("IsValid macro graph"), MacroGraph))
	{
		Cleanup(Fixture);
		return false;
	}

	UK2Node_MacroInstance* Macro = NewObject<UK2Node_MacroInstance>(FunctionGraph);
	Macro->SetMacroGraph(MacroGraph);
	Macro->CreateNewGuid();
	FunctionGraph->AddNode(Macro, false, false);
	Macro->AllocateDefaultPins();

	UK2Node_VariableGet* GetRef = NewObject<UK2Node_VariableGet>(FunctionGraph);
	GetRef->VariableReference.SetSelfMember(TEXT("Ref"));
	GetRef->CreateNewGuid();
	FunctionGraph->AddNode(GetRef, false, false);
	GetRef->AllocateDefaultPins();

	UK2Node_VariableSet* SetRef2 = NewObject<UK2Node_VariableSet>(FunctionGraph);
	SetRef2->VariableReference.SetSelfMember(TEXT("Ref2"));
	SetRef2->CreateNewGuid();
	FunctionGraph->AddNode(SetRef2, false, false);
	SetRef2->AllocateDefaultPins();

	UEdGraphPin* MacroExecIn = nullptr;
	UEdGraphPin* MacroObjectIn = nullptr;
	for (UEdGraphPin* Pin : Macro->Pins)
	{
		if (!Pin || Pin->Direction != EGPD_Input)
		{
			continue;
		}
		if (Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
		{
			MacroExecIn = Pin;
		}
		else if (Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Object)
		{
			MacroObjectIn = Pin;
		}
	}
	const UEdGraphSchema_K2* Schema = GetDefault<UEdGraphSchema_K2>();
	TestTrue(TEXT("Entry drives the macro"), Schema->TryCreateConnection(
		Entry->FindPin(UEdGraphSchema_K2::PN_Then, EGPD_Output), MacroExecIn));
	UEdGraphPin* RefOut = GetRef->FindPin(TEXT("Ref"), EGPD_Output);
	TestTrue(TEXT("Pure getter feeds the macro"), RefOut != nullptr && MacroObjectIn != nullptr
		&& Schema->TryCreateConnection(RefOut, MacroObjectIn));
	UEdGraphPin* SetIn = SetRef2->FindPin(TEXT("Ref2"), EGPD_Input);
	TestTrue(TEXT("The same pure getter feeds another node"), RefOut != nullptr && SetIn != nullptr
		&& Schema->TryCreateConnection(RefOut, SetIn));

	FCortexGraphCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), Fixture.Blueprint->GetPathName());
	Params->SetStringField(TEXT("graph_name"), FunctionGraph->GetName());
	TArray<TSharedPtr<FJsonValue>> Keep;
	Keep.Add(MakeShared<FJsonValueString>(Entry->GetName()));
	Keep.Add(MakeShared<FJsonValueString>(ResultNode->GetName()));
	Params->SetArrayField(TEXT("keep_node_ids"), Keep);
	Params->SetBoolField(TEXT("dry_run"), false);
	const FCortexCommandResult Result = Handler.Execute(TEXT("remove_nodes"), Params);
	TestTrue(TEXT("keep_node_ids clears the function body"), Result.bSuccess);
	TestFalse(TEXT("Macro instance removed"), FunctionGraph->Nodes.Contains(Macro));
	TestFalse(TEXT("Pure getter removed"), FunctionGraph->Nodes.Contains(GetRef));
	TestFalse(TEXT("Second shared consumer removed"), FunctionGraph->Nodes.Contains(SetRef2));
	TestTrue(TEXT("Entry kept"), FunctionGraph->Nodes.Contains(Entry));
	TestTrue(TEXT("Result kept"), FunctionGraph->Nodes.Contains(ResultNode));

	Cleanup(Fixture);
	return true;
}

#endif
