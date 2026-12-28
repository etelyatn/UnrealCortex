#include "Misc/AutomationTest.h"
#include "CortexTestRetire.h"
#include "CortexCommandRouter.h"
#include "CortexGraphCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "GameFramework/Actor.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexGraphAddNodeTest,
	"Cortex.Graph.AddNode.Basic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexGraphAddNodeTest::RunTest(const FString& Parameters)
{
	// Setup: Create a transient Blueprint for testing
	UPackage* TestPackage = CreatePackage(TEXT("/Game/Temp/CortexGraphAddNodeTest"));
	TestPackage->SetPackageFlags(PKG_PlayInEditor);

	UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(),
		TestPackage,
		TEXT("BP_AddNodeTest"),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass()
	);
	TestNotNull(TEXT("Test Blueprint should be created"), TestBP);
	if (TestBP == nullptr) return false;

	FString AssetPath = TestBP->GetPathName();

	// Register handler
	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("graph"), TEXT("Cortex Graph"), TEXT("1.0.1"),
		MakeShared<FCortexGraphCommandHandler>());

	// Get initial node count via get_subgraph
	TSharedPtr<FJsonObject> ListParams = MakeShared<FJsonObject>();
	ListParams->SetStringField(TEXT("asset_path"), AssetPath);
	FCortexCommandResult ListResult = Router.Execute(TEXT("graph.get_subgraph"), ListParams);
	TestTrue(TEXT("get_subgraph should succeed"), ListResult.bSuccess);

	int32 InitialNodeCount = 0;
	if (ListResult.bSuccess && ListResult.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
		if (ListResult.Data->TryGetArrayField(TEXT("nodes"), Nodes))
		{
			InitialNodeCount = Nodes->Num();
		}
	}

	// Act: Add a PrintString node
	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), AssetPath);
	AddParams->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
	TSharedPtr<FJsonObject> NodeParams = MakeShared<FJsonObject>();
	NodeParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.PrintString"));
	AddParams->SetObjectField(TEXT("params"), NodeParams);

	FCortexCommandResult AddResult = Router.Execute(TEXT("graph.add_node"), AddParams);
	TestTrue(TEXT("add_node should succeed"), AddResult.bSuccess);

	if (AddResult.bSuccess && AddResult.Data.IsValid())
	{
		TestTrue(TEXT("Result should have node_id"), AddResult.Data->HasField(TEXT("node_id")));
		TestTrue(TEXT("Result should have class"), AddResult.Data->HasField(TEXT("class")));
	}

	// Verify: get_subgraph should show one more node
	FCortexCommandResult ListResult2 = Router.Execute(TEXT("graph.get_subgraph"), ListParams);
	TestTrue(TEXT("get_subgraph after add should succeed"), ListResult2.bSuccess);

	if (ListResult2.bSuccess && ListResult2.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
		if (ListResult2.Data->TryGetArrayField(TEXT("nodes"), Nodes))
		{
			TestEqual(TEXT("Node count should increase by 1"), Nodes->Num(), InitialNodeCount + 1);
		}
	}

	// Test: add an IfThenElse node
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_IfThenElse"));

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(TEXT("add_node IfThenElse should succeed"), Result.bSuccess);

		// Verify node count increased by 1 more
		FCortexCommandResult ListResult3 = Router.Execute(TEXT("graph.get_subgraph"), ListParams);
		TestTrue(TEXT("get_subgraph after IfThenElse should succeed"), ListResult3.bSuccess);
		if (ListResult3.bSuccess && ListResult3.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
			if (ListResult3.Data->TryGetArrayField(TEXT("nodes"), Nodes))
			{
				TestEqual(TEXT("Node count should increase by 1 more"), Nodes->Num(), InitialNodeCount + 2);
			}
		}
	}

	// Test: documented short alias "Event" should create a BeginPlay event node
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("Event"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("function_name"), TEXT("Actor.ReceiveBeginPlay"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(TEXT("add_node Event alias should succeed"), Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			FString NodeClass;
			TestTrue(TEXT("Event alias result should include class"), Result.Data->TryGetStringField(TEXT("class"), NodeClass));
			TestEqual(TEXT("Event alias should resolve to UK2Node_Event"), NodeClass, FString(TEXT("K2Node_Event")));
		}
	}

	// Test: invalid function owner class should return error
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("function_name"), TEXT("NonExistentClass.FakeFunction"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestFalse(TEXT("add_node with invalid class should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: pre-mutation validation — invalid add must not change the node count
	// and the error must embed the matching describe_node contract.
	{
		FCortexCommandResult Before = Router.Execute(TEXT("graph.get_subgraph"), ListParams);
		int32 CountBefore = -1;
		if (Before.bSuccess && Before.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
			if (Before.Data->TryGetArrayField(TEXT("nodes"), Nodes))
			{
				CountBefore = Nodes->Num();
			}
		}

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("function_name"), TEXT("Missing.Owner"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult BadResult = Router.Execute(TEXT("graph.add_node"), Params);
		TestFalse(TEXT("add_node with invalid function must fail"), BadResult.bSuccess);
		TestTrue(TEXT("invalid-field error embeds describe_node contract"),
			BadResult.ErrorDetails.IsValid() && BadResult.ErrorDetails->HasField(TEXT("describe_node")));

		FCortexCommandResult After = Router.Execute(TEXT("graph.get_subgraph"), ListParams);
		TestTrue(TEXT("get_subgraph after failed add succeeds"), After.bSuccess);
		if (After.bSuccess && After.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
			if (After.Data->TryGetArrayField(TEXT("nodes"), Nodes))
			{
				TestEqual(TEXT("node count unchanged after invalid add"), Nodes->Num(), CountBefore);
			}
		}
	}

	// Test: invalid function name on valid class should return error
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("function_name"), TEXT("KismetSystemLibrary.NonExistentFunction"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestFalse(TEXT("add_node with invalid function should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: display_name should be populated for valid CallFunction node
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_CallFunction"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("function_name"), TEXT("GameplayStatics.GetGameMode"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(TEXT("add_node GetGameMode should succeed"), Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			FString DisplayName;
			TestTrue(TEXT("Result should have display_name"), Result.Data->TryGetStringField(TEXT("display_name"), DisplayName));
			TestTrue(TEXT("Display name should contain 'Game Mode'"),
				DisplayName.Contains(TEXT("Game Mode")));
		}
	}

	// Test: missing asset_path
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_IfThenElse"));

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestFalse(TEXT("add_node without asset_path should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: missing node_class
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestFalse(TEXT("add_node without node_class should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: Add VariableSet node for external class property
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_VariableSet"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("variable_name"), TEXT("bCanBeDamaged"));
		NParams->SetStringField(TEXT("variable_class"), TEXT("Actor"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(TEXT("add_node VariableSet should succeed"), Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Pins = nullptr;
			TestTrue(TEXT("VariableSet should have pins"), Result.Data->TryGetArrayField(TEXT("pins"), Pins));
			if (Pins)
			{
				TestTrue(TEXT("VariableSet should have multiple pins"), Pins->Num() >= 3);
			}
		}
	}

	// Test: Add VariableGet node for external class property
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_VariableGet"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("variable_name"), TEXT("bHidden"));
		NParams->SetStringField(TEXT("variable_class"), TEXT("Actor"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(TEXT("add_node VariableGet should succeed"), Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Pins = nullptr;
			TestTrue(TEXT("VariableGet should have pins"), Result.Data->TryGetArrayField(TEXT("pins"), Pins));
			if (Pins)
			{
				TestTrue(TEXT("VariableGet should have output pin"), Pins->Num() >= 1);
			}
		}
	}

	// Test: Invalid variable name returns error
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_VariableSet"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("variable_name"), TEXT("NonExistentProperty"));
		NParams->SetStringField(TEXT("variable_class"), TEXT("Actor"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestFalse(TEXT("add_node with invalid variable_name should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: VariableGet with self-context property
	{
		// Add a bool variable to the test Blueprint
		FEdGraphPinType PinType;
		PinType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
		FBlueprintEditorUtils::AddMemberVariable(TestBP, TEXT("bTestFlag"), PinType);
		FKismetEditorUtilities::CompileBlueprint(TestBP);

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_VariableGet"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("variable_name"), TEXT("bTestFlag"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(TEXT("add_node VariableGet self-context should succeed"), Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Pins = nullptr;
			TestTrue(TEXT("Self-context VariableGet should have pins"), Result.Data->TryGetArrayField(TEXT("pins"), Pins));
			if (Pins)
			{
				TestTrue(TEXT("Self-context VariableGet should have output pin"), Pins->Num() >= 1);
			}
		}
	}

	// Test: Invalid self-context variable name returns error
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_VariableGet"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("variable_name"), TEXT("NonExistentSelfVar"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestFalse(TEXT("add_node with invalid self variable should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: Invalid variable class returns error
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_VariableSet"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("variable_name"), TEXT("bHidden"));
		NParams->SetStringField(TEXT("variable_class"), TEXT("NonExistentClass"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestFalse(TEXT("add_node with invalid variable_class should fail"), Result.bSuccess);
		TestEqual(TEXT("Error should be INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: DynamicCast with documented params.class binds the cast target
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_DynamicCast"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("class"), TEXT("Pawn"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(TEXT("add_node DynamicCast with params.class should succeed"), Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			FString DisplayName;
			Result.Data->TryGetStringField(TEXT("display_name"), DisplayName);
			TestFalse(TEXT("Display name should not be 'Bad cast node' when class is set"),
				DisplayName.Equals(TEXT("Bad cast node"), ESearchCase::IgnoreCase));

			const TArray<TSharedPtr<FJsonValue>>* Pins = nullptr;
			TestTrue(TEXT("DynamicCast with params.class should have pins"), Result.Data->TryGetArrayField(TEXT("pins"), Pins));
			if (Pins)
			{
				bool bFoundTypedOutput = false;
				for (const TSharedPtr<FJsonValue>& PinValue : *Pins)
				{
					const TSharedPtr<FJsonObject>* PinObj = nullptr;
					if (PinValue.IsValid() && PinValue->TryGetObject(PinObj) && PinObj && (*PinObj).IsValid())
					{
						FString PinName;
						(*PinObj)->TryGetStringField(TEXT("name"), PinName);
						if (PinName.StartsWith(TEXT("As")))
						{
							bFoundTypedOutput = true;
							break;
						}
					}
				}
				TestTrue(TEXT("DynamicCast with params.class should have typed As<Class> output pin"), bFoundTypedOutput);
			}
		}
	}

	// Test: DynamicCast with params.target_class alias also binds the cast target
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_DynamicCast"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("target_class"), TEXT("Pawn"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(TEXT("add_node DynamicCast with params.target_class should succeed"), Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			FString DisplayName;
			Result.Data->TryGetStringField(TEXT("display_name"), DisplayName);
			TestFalse(TEXT("Display name should not be 'Bad cast node' when target_class is set"),
				DisplayName.Equals(TEXT("Bad cast node"), ESearchCase::IgnoreCase));
		}
	}

	// Test: DynamicCast with Blueprint asset path binds the cast target
	{
		FKismetEditorUtilities::CompileBlueprint(TestBP);

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_DynamicCast"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("class"), AssetPath);
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(TEXT("add_node DynamicCast with Blueprint asset path should succeed"), Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			FString DisplayName;
			Result.Data->TryGetStringField(TEXT("display_name"), DisplayName);
			TestFalse(TEXT("Display name should not be 'Bad cast node' when Blueprint asset path is set"),
				DisplayName.Equals(TEXT("Bad cast node"), ESearchCase::IgnoreCase));
		}
	}

	// Test: DynamicCast with generated class object path binds the cast target
	{
		FKismetEditorUtilities::CompileBlueprint(TestBP);
		const FString GeneratedClassPath = TestBP->GeneratedClass ? TestBP->GeneratedClass->GetPathName() : FString();
		TestFalse(TEXT("Generated class path should be available"), GeneratedClassPath.IsEmpty());

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_DynamicCast"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("class"), GeneratedClassPath);
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(TEXT("add_node DynamicCast with generated class path should succeed"), Result.bSuccess);
		if (Result.bSuccess && Result.Data.IsValid())
		{
			FString DisplayName;
			Result.Data->TryGetStringField(TEXT("display_name"), DisplayName);
			TestFalse(TEXT("Display name should not be 'Bad cast node' when generated class path is set"),
				DisplayName.Equals(TEXT("Bad cast node"), ESearchCase::IgnoreCase));
		}
	}

	// Test: DynamicCast without class still succeeds for backward compatibility
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_DynamicCast"));

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestTrue(TEXT("add_node DynamicCast without class should still succeed"), Result.bSuccess);
	}

	// Test: DynamicCast with invalid class returns INVALID_FIELD
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_DynamicCast"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("class"), TEXT("DoesNotExistClass"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestFalse(TEXT("add_node DynamicCast with invalid class should fail"), Result.bSuccess);
		TestEqual(TEXT("DynamicCast invalid class should return INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	// Test: DynamicCast with invalid mounted path returns INVALID_FIELD without warnings
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_class"), TEXT("UK2Node_DynamicCast"));
		TSharedPtr<FJsonObject> NParams = MakeShared<FJsonObject>();
		NParams->SetStringField(TEXT("class"), TEXT("/Game/Missing/BP_DoesNotExist.BP_DoesNotExist_C"));
		Params->SetObjectField(TEXT("params"), NParams);

		FCortexCommandResult Result = Router.Execute(TEXT("graph.add_node"), Params);
		TestFalse(TEXT("add_node DynamicCast with invalid mounted path should fail"), Result.bSuccess);
		TestEqual(TEXT("DynamicCast invalid mounted path should return INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	CortexTest::Retire(TestBP);

	return true;
}
