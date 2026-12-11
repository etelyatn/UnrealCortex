#include "Misc/AutomationTest.h"
#include "CortexMaterialCommandHandler.h"
#include "CortexTypes.h"
#include "Misc/Guid.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionSceneTexture.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "UObject/UnrealType.h"
#include "CortexBatchScope.h"
#include "CortexCommandRouter.h"
#include "Operations/CortexMaterialGraphOps.h"
#include "Operations/CortexMaterialGraphTarget.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialAddNodeTest,
	"Cortex.Material.Graph.AddNode",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialAddNodeTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestGraph_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_Graph_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	FCortexCommandResult CreateResult = Handler.Execute(TEXT("create_material"), CreateParams);
	TestTrue(TEXT("Material creation should succeed"), CreateResult.bSuccess);

	// Add a scalar parameter node
	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);

	TestTrue(TEXT("add_node should succeed"), AddResult.bSuccess);

	if (AddResult.Data.IsValid())
	{
		FString NodeId;
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
		TestFalse(TEXT("node_id should be populated"), NodeId.IsEmpty());

		FString ExprClass;
		AddResult.Data->TryGetStringField(TEXT("expression_class"), ExprClass);
		TestEqual(TEXT("expression_class should match"), ExprClass, TEXT("MaterialExpressionScalarParameter"));
	}

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialListNodesTest,
	"Cortex.Material.Graph.ListNodes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialListNodesTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestList_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_List_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	// Add a node
	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
	Handler.Execute(TEXT("add_node"), AddParams);

	// List nodes
	TSharedPtr<FJsonObject> ListParams = MakeShared<FJsonObject>();
	ListParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult Result = Handler.Execute(TEXT("list_nodes"), ListParams);

	TestTrue(TEXT("list_nodes should succeed"), Result.bSuccess);

	if (Result.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* NodesArray = nullptr;
		TestTrue(TEXT("Should have nodes array"),
			Result.Data->TryGetArrayField(TEXT("nodes"), NodesArray));

		if (NodesArray)
		{
			TestTrue(TEXT("Should have at least 1 node"), NodesArray->Num() >= 1);
		}
	}

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialGetNodeTest,
	"Cortex.Material.Graph.GetNode.Basic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialGetNodeTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestGetNode_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_GetNode_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material and add node
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);

	FString NodeId;
	if (AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}

	// Get node
	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), MatPath);
	GetParams->SetStringField(TEXT("node_id"), NodeId);
	FCortexCommandResult Result = Handler.Execute(TEXT("get_node"), GetParams);

	TestTrue(TEXT("get_node should succeed"), Result.bSuccess);

	if (Result.Data.IsValid())
	{
		FString ResultNodeId;
		Result.Data->TryGetStringField(TEXT("node_id"), ResultNodeId);
		TestEqual(TEXT("node_id should match"), ResultNodeId, NodeId);

		FString ExprClass;
		Result.Data->TryGetStringField(TEXT("expression_class"), ExprClass);
		TestFalse(TEXT("expression_class should be populated"), ExprClass.IsEmpty());
	}

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialGetNodeCollectionParamTest,
	"Cortex.Material.Graph.GetNode.CollectionParameter",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialGetNodeCollectionParamTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestGetNodeCP_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_GetNodeCP_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	const FString MpcName = FString::Printf(TEXT("MPC_Test_%s"), *Suffix);
	const FString MpcDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_MPC_%s"), *Suffix);

	FCortexMaterialCommandHandler Handler;

	TSharedPtr<FJsonObject> CreateMpcParams = MakeShared<FJsonObject>();
	CreateMpcParams->SetStringField(TEXT("asset_path"), MpcDir);
	CreateMpcParams->SetStringField(TEXT("name"), MpcName);
	FCortexCommandResult MpcResult = Handler.Execute(TEXT("create_collection"), CreateMpcParams);
	TestTrue(TEXT("create_collection should succeed"), MpcResult.bSuccess);

	FString MpcPath;
	if (MpcResult.Data.IsValid())
	{
		MpcResult.Data->TryGetStringField(TEXT("asset_path"), MpcPath);
	}

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionCollectionParameter"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
	TestTrue(TEXT("add_node should succeed"), AddResult.bSuccess);

	FString NodeId;
	if (AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}

	{
		TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
		GetParams->SetStringField(TEXT("asset_path"), MatPath);
		GetParams->SetStringField(TEXT("node_id"), NodeId);
		FCortexCommandResult NoColResult = Handler.Execute(TEXT("get_node"), GetParams);
		TestTrue(TEXT("get_node should succeed (no collection)"), NoColResult.bSuccess);
		if (NoColResult.Data.IsValid())
		{
			TestFalse(TEXT("collection_path should NOT exist when no collection assigned"),
				NoColResult.Data->HasField(TEXT("collection_path")));
		}
	}

	TSharedPtr<FJsonObject> SetPropParams = MakeShared<FJsonObject>();
	SetPropParams->SetStringField(TEXT("asset_path"), MatPath);
	SetPropParams->SetStringField(TEXT("node_id"), NodeId);
	SetPropParams->SetStringField(TEXT("property_name"), TEXT("Collection"));
	SetPropParams->SetStringField(TEXT("value"), MpcPath);
	FCortexCommandResult SetResult = Handler.Execute(TEXT("set_node_property"), SetPropParams);
	TestTrue(TEXT("set_node_property Collection should succeed"), SetResult.bSuccess);

	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), MatPath);
	GetParams->SetStringField(TEXT("node_id"), NodeId);
	FCortexCommandResult Result = Handler.Execute(TEXT("get_node"), GetParams);

	TestTrue(TEXT("get_node should succeed"), Result.bSuccess);

	if (Result.Data.IsValid())
	{
		FString CollectionPath;
		Result.Data->TryGetStringField(TEXT("collection_path"), CollectionPath);
		TestFalse(TEXT("collection_path should be populated"), CollectionPath.IsEmpty());
		TestTrue(TEXT("collection_path should contain MPC path"), CollectionPath.Contains(MpcName));
		TestTrue(TEXT("parameter_name field should exist"), Result.Data->HasField(TEXT("parameter_name")));
	}

	UObject* LoadedMat = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedMat) LoadedMat->MarkAsGarbage();

	UObject* LoadedMpc = LoadObject<UObject>(nullptr, *MpcPath);
	if (LoadedMpc) LoadedMpc->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialRemoveNodeTest,
	"Cortex.Material.Graph.RemoveNode",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialRemoveNodeTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestRemove_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_Remove_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material and add node
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);

	FString NodeId;
	if (AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}

	// List nodes before removal
	TSharedPtr<FJsonObject> ListParams1 = MakeShared<FJsonObject>();
	ListParams1->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult ListResult1 = Handler.Execute(TEXT("list_nodes"), ListParams1);

	int32 CountBefore = 0;
	if (ListResult1.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* NodesArray = nullptr;
		if (ListResult1.Data->TryGetArrayField(TEXT("nodes"), NodesArray))
		{
			CountBefore = NodesArray->Num();
		}
	}

	// Remove node
	TSharedPtr<FJsonObject> RemoveParams = MakeShared<FJsonObject>();
	RemoveParams->SetStringField(TEXT("asset_path"), MatPath);
	RemoveParams->SetStringField(TEXT("node_id"), NodeId);
	FCortexCommandResult RemoveResult = Handler.Execute(TEXT("remove_node"), RemoveParams);

	TestTrue(TEXT("remove_node should succeed"), RemoveResult.bSuccess);

	// List nodes after removal
	TSharedPtr<FJsonObject> ListParams2 = MakeShared<FJsonObject>();
	ListParams2->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult ListResult2 = Handler.Execute(TEXT("list_nodes"), ListParams2);

	int32 CountAfter = 0;
	if (ListResult2.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* NodesArray = nullptr;
		if (ListResult2.Data->TryGetArrayField(TEXT("nodes"), NodesArray))
		{
			CountAfter = NodesArray->Num();
		}
	}

	TestTrue(TEXT("Node count should decrease"), CountAfter < CountBefore);

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialGetNodeNotFoundTest,
	"Cortex.Material.Graph.GetNode.NotFound",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialGetNodeNotFoundTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestNotFound_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_NotFound_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	// Try to get non-existent node
	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), MatPath);
	GetParams->SetStringField(TEXT("node_id"), TEXT("NonExistentNode_12345"));
	FCortexCommandResult Result = Handler.Execute(TEXT("get_node"), GetParams);

	TestFalse(TEXT("Should fail for non-existent node"), Result.bSuccess);
	TestEqual(TEXT("Error code should be NODE_NOT_FOUND"),
		Result.ErrorCode, CortexErrorCodes::NodeNotFound);

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialConnectTest,
	"Cortex.Material.Graph.Connect.Basic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialConnectTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestConnect_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_Connect_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	// Add a scalar parameter node
	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);

	FString NodeId;
	if (AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}

	// Connect to MaterialResult Roughness input
	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), MatPath);
	ConnectParams->SetStringField(TEXT("source_node"), NodeId);
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("Roughness"));
	FCortexCommandResult Result = Handler.Execute(TEXT("connect"), ConnectParams);

	TestTrue(TEXT("connect should succeed"), Result.bSuccess);

	if (Result.Data.IsValid())
	{
		bool bConnected = false;
		Result.Data->TryGetBoolField(TEXT("connected"), bConnected);
		TestTrue(TEXT("connected should be true"), bConnected);
	}

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialListConnectionsTest,
	"Cortex.Material.Graph.ListConnections.Basic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialListConnectionsTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestListConn_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_ListConn_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material and add node
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);

	FString NodeId;
	if (AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}

	// Connect to MaterialResult
	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), MatPath);
	ConnectParams->SetStringField(TEXT("source_node"), NodeId);
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("Roughness"));
	Handler.Execute(TEXT("connect"), ConnectParams);

	// List connections
	TSharedPtr<FJsonObject> ListParams = MakeShared<FJsonObject>();
	ListParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult Result = Handler.Execute(TEXT("list_connections"), ListParams);

	TestTrue(TEXT("list_connections should succeed"), Result.bSuccess);

	if (Result.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* ConnectionsArray = nullptr;
		TestTrue(TEXT("Should have connections array"),
			Result.Data->TryGetArrayField(TEXT("connections"), ConnectionsArray));

		if (ConnectionsArray)
		{
			TestTrue(TEXT("Should have at least 1 connection"), ConnectionsArray->Num() >= 1);
		}
	}

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialListMultipleResultConnectionsTest,
	"Cortex.Material.Graph.ListConnections.MultipleMaterialResultInputs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialListMultipleResultConnectionsTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestListMultiConn_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_ListMultiConn_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	FCortexCommandResult CreateResult = Handler.Execute(TEXT("create_material"), CreateParams);
	TestTrue(TEXT("Material creation should succeed"), CreateResult.bSuccess);

	auto AddNode = [&](const FString& ExpressionClass) -> FString
	{
		TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
		AddParams->SetStringField(TEXT("asset_path"), MatPath);
		AddParams->SetStringField(TEXT("expression_class"), ExpressionClass);
		FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
		TestTrue(FString::Printf(TEXT("add_node %s should succeed"), *ExpressionClass), AddResult.bSuccess);

		FString NodeId;
		if (AddResult.Data.IsValid())
		{
			AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
		}
		return NodeId;
	};

	const FString ColorNodeId = AddNode(TEXT("MaterialExpressionVectorParameter"));
	const FString RoughnessNodeId = AddNode(TEXT("MaterialExpressionScalarParameter"));

	auto ConnectResultInput = [&](const FString& SourceNode, const FString& SourceOutput, const FString& TargetInput)
	{
		TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
		ConnectParams->SetStringField(TEXT("asset_path"), MatPath);
		ConnectParams->SetStringField(TEXT("source_node"), SourceNode);
		ConnectParams->SetStringField(TEXT("source_output"), SourceOutput);
		ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
		ConnectParams->SetStringField(TEXT("target_input"), TargetInput);
		FCortexCommandResult ConnectResult = Handler.Execute(TEXT("connect"), ConnectParams);
		TestTrue(FString::Printf(TEXT("connect %s should succeed"), *TargetInput), ConnectResult.bSuccess);
	};

	ConnectResultInput(ColorNodeId, TEXT("0"), TEXT("BaseColor"));
	ConnectResultInput(RoughnessNodeId, TEXT("0"), TEXT("Roughness"));

	TSharedPtr<FJsonObject> ListParams = MakeShared<FJsonObject>();
	ListParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult ListResult = Handler.Execute(TEXT("list_connections"), ListParams);
	TestTrue(TEXT("list_connections should succeed"), ListResult.bSuccess);

	bool bFoundBaseColor = false;
	bool bFoundRoughness = false;
	if (ListResult.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* ConnectionsArray = nullptr;
		TestTrue(TEXT("Should have connections array"),
			ListResult.Data->TryGetArrayField(TEXT("connections"), ConnectionsArray));

		if (ConnectionsArray)
		{
			for (const TSharedPtr<FJsonValue>& Value : *ConnectionsArray)
			{
				const TSharedPtr<FJsonObject> Connection = Value.IsValid() ? Value->AsObject() : nullptr;
				if (!Connection.IsValid())
				{
					continue;
				}

				FString TargetNode;
				FString TargetInput;
				Connection->TryGetStringField(TEXT("target_node"), TargetNode);
				Connection->TryGetStringField(TEXT("target_input"), TargetInput);
				if (TargetNode == TEXT("MaterialResult") && TargetInput == TEXT("BaseColor"))
				{
					bFoundBaseColor = true;
				}
				if (TargetNode == TEXT("MaterialResult") && TargetInput == TEXT("Roughness"))
				{
					bFoundRoughness = true;
				}
			}
		}
	}

	TestTrue(TEXT("BaseColor connection should be listed"), bFoundBaseColor);
	TestTrue(TEXT("Roughness connection should be listed"), bFoundRoughness);

	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset)
	{
		LoadedAsset->MarkAsGarbage();
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialDisconnectTest,
	"Cortex.Material.Graph.Disconnect",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialDisconnectTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestDisconnect_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_Disconnect_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material, add node, and connect
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);

	FString NodeId;
	if (AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}

	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), MatPath);
	ConnectParams->SetStringField(TEXT("source_node"), NodeId);
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("Roughness"));
	Handler.Execute(TEXT("connect"), ConnectParams);

	// Disconnect
	TSharedPtr<FJsonObject> DisconnectParams = MakeShared<FJsonObject>();
	DisconnectParams->SetStringField(TEXT("asset_path"), MatPath);
	DisconnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	DisconnectParams->SetStringField(TEXT("target_input"), TEXT("Roughness"));
	FCortexCommandResult Result = Handler.Execute(TEXT("disconnect"), DisconnectParams);

	TestTrue(TEXT("disconnect should succeed"), Result.bSuccess);

	if (Result.Data.IsValid())
	{
		bool bDisconnected = false;
		Result.Data->TryGetBoolField(TEXT("disconnected"), bDisconnected);
		TestTrue(TEXT("disconnected should be true"), bDisconnected);
	}

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialBatchDeferredTest,
	"Cortex.Material.Graph.BatchDeferred",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialBatchDeferredTest::RunTest(const FString& Parameters)
{
	// Execute add_node + connect via batch command, verify both succeed
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestBatch_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_Batch_%s"), *Suffix);

	FCortexMaterialCommandHandler Handler;

	// Create material first (outside batch)
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	FCortexCommandResult CreateResult = Handler.Execute(TEXT("create_material"), CreateParams);
	TestTrue(TEXT("Material creation should succeed"), CreateResult.bSuccess);

	FString MatPath;
	if (CreateResult.Data.IsValid())
	{
		CreateResult.Data->TryGetStringField(TEXT("asset_path"), MatPath);
	}

	// Now execute add_node + connect as a batch
	FCortexCommandRouter Router;

	// Register material domain so batch can route commands
	Router.RegisterDomain(TEXT("material"), TEXT("Cortex Material"), TEXT("1.0.1"),
		MakeShared<FCortexMaterialCommandHandler>());

	TSharedPtr<FJsonObject> AddNodeParams = MakeShared<FJsonObject>();
	AddNodeParams->SetStringField(TEXT("asset_path"), MatPath);
	AddNodeParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));

	TSharedPtr<FJsonObject> Cmd0 = MakeShared<FJsonObject>();
	Cmd0->SetStringField(TEXT("command"), TEXT("material.add_node"));
	Cmd0->SetObjectField(TEXT("params"), AddNodeParams);

	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), MatPath);
	ConnectParams->SetStringField(TEXT("source_node"), TEXT("$steps[0].data.node_id"));
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("Roughness"));

	TSharedPtr<FJsonObject> Cmd1 = MakeShared<FJsonObject>();
	Cmd1->SetStringField(TEXT("command"), TEXT("material.connect"));
	Cmd1->SetObjectField(TEXT("params"), ConnectParams);

	TArray<TSharedPtr<FJsonValue>> Commands;
	Commands.Add(MakeShared<FJsonValueObject>(Cmd0));
	Commands.Add(MakeShared<FJsonValueObject>(Cmd1));

	TSharedPtr<FJsonObject> BatchParams = MakeShared<FJsonObject>();
	BatchParams->SetArrayField(TEXT("commands"), Commands);
	BatchParams->SetBoolField(TEXT("stop_on_error"), true);

	FCortexCommandResult Result = Router.Execute(TEXT("batch"), BatchParams);
	TestTrue(TEXT("Batch should succeed"), Result.bSuccess);

	const TArray<TSharedPtr<FJsonValue>>* ResultsArray = nullptr;
	if (Result.Data.IsValid() && Result.Data->TryGetArrayField(TEXT("results"), ResultsArray))
	{
		TestEqual(TEXT("Should have 2 results"), ResultsArray->Num(), 2);

		for (int32 i = 0; i < ResultsArray->Num(); ++i)
		{
			const TSharedPtr<FJsonObject>* EntryObj = nullptr;
			if ((*ResultsArray)[i]->TryGetObject(EntryObj))
			{
				bool bStepSuccess = false;
				(*EntryObj)->TryGetBoolField(TEXT("success"), bStepSuccess);
				TestTrue(FString::Printf(TEXT("Step %d should succeed"), i), bStepSuccess);
			}
		}
	}

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialConnectExprToExprTest,
	"Cortex.Material.Graph.Connect.ExprToExpr",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialConnectExprToExprTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestE2E_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_E2E_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	// Add TextureCoordinate node
	TSharedPtr<FJsonObject> AddUV = MakeShared<FJsonObject>();
	AddUV->SetStringField(TEXT("asset_path"), MatPath);
	AddUV->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionTextureCoordinate"));
	FCortexCommandResult UVResult = Handler.Execute(TEXT("add_node"), AddUV);
	FString UVNodeId;
	if (UVResult.Data.IsValid()) UVResult.Data->TryGetStringField(TEXT("node_id"), UVNodeId);

	// Add TextureSample node
	TSharedPtr<FJsonObject> AddTex = MakeShared<FJsonObject>();
	AddTex->SetStringField(TEXT("asset_path"), MatPath);
	AddTex->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionTextureSample"));
	FCortexCommandResult TexResult = Handler.Execute(TEXT("add_node"), AddTex);
	FString TexNodeId;
	if (TexResult.Data.IsValid()) TexResult.Data->TryGetStringField(TEXT("node_id"), TexNodeId);

	// Connect UV output 0 → TextureSample input "Coordinates" (expression-to-expression)
	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), MatPath);
	ConnectParams->SetStringField(TEXT("source_node"), UVNodeId);
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TexNodeId);
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("Coordinates"));
	FCortexCommandResult Result = Handler.Execute(TEXT("connect"), ConnectParams);

	if (!Result.bSuccess)
	{
		AddError(FString::Printf(TEXT("Connect failed: %s"), *Result.ErrorMessage));
	}

	TestTrue(TEXT("Expression-to-expression connect should succeed"), Result.bSuccess);

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

// ── connect and disconnect: target_input must be type "string" not "object" ──

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialConnectSchemaTest,
	"Cortex.Material.Graph.ConnectTargetInputIsString",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialConnectSchemaTest::RunTest(const FString& Parameters)
{
	FCortexMaterialCommandHandler Handler;
	TArray<FCortexCommandInfo> Commands = Handler.GetSupportedCommands();

	const FCortexCommandInfo* ConnectCmd = nullptr;
	const FCortexCommandInfo* DisconnectCmd = nullptr;
	for (const FCortexCommandInfo& Cmd : Commands)
	{
		if (Cmd.Name == TEXT("connect")) ConnectCmd = &Cmd;
		if (Cmd.Name == TEXT("disconnect")) DisconnectCmd = &Cmd;
	}

	TestNotNull(TEXT("connect command should exist"), ConnectCmd);
	TestNotNull(TEXT("disconnect command should exist"), DisconnectCmd);

	if (ConnectCmd)
	{
		const FCortexParamInfo* TargetInput = nullptr;
		for (const FCortexParamInfo& P : ConnectCmd->Params)
		{
			if (P.Name == TEXT("target_input")) { TargetInput = &P; break; }
		}
		TestNotNull(TEXT("connect.target_input param should exist"), TargetInput);
		if (TargetInput)
		{
			TestEqual(TEXT("connect.target_input should be string type"),
				TargetInput->Type, FString(TEXT("string")));
		}
	}

	if (DisconnectCmd)
	{
		const FCortexParamInfo* TargetInput = nullptr;
		for (const FCortexParamInfo& P : DisconnectCmd->Params)
		{
			if (P.Name == TEXT("target_input")) { TargetInput = &P; break; }
		}
		TestNotNull(TEXT("disconnect.target_input param should exist"), TargetInput);
		if (TargetInput)
		{
			TestEqual(TEXT("disconnect.target_input should be string type"),
				TargetInput->Type, FString(TEXT("string")));
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialConnectStringOutputTest,
	"Cortex.Material.Graph.Connect.StringSourceOutput",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialConnectStringOutputTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestStrOut_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_StrOut_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
	FString NodeId;
	if (AddResult.Data.IsValid()) AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);

	// Connect using STRING source_output instead of number
	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), MatPath);
	ConnectParams->SetStringField(TEXT("source_node"), NodeId);
	ConnectParams->SetStringField(TEXT("source_output"), TEXT("0"));  // String "0"
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("Roughness"));
	FCortexCommandResult Result = Handler.Execute(TEXT("connect"), ConnectParams);

	TestTrue(TEXT("Connect with string source_output should succeed"), Result.bSuccess);

	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialAutoLayoutTest,
	"Cortex.Material.Graph.AutoLayout.Basic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialAutoLayoutTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestLayout_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_Layout_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material with 2 nodes + 1 connection
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
	FString NodeId;
	if (AddResult.Data.IsValid()) AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);

	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), MatPath);
	ConnectParams->SetStringField(TEXT("source_node"), NodeId);
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("Roughness"));
	Handler.Execute(TEXT("connect"), ConnectParams);

	// Run auto_layout
	TSharedPtr<FJsonObject> LayoutParams = MakeShared<FJsonObject>();
	LayoutParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult Result = Handler.Execute(TEXT("auto_layout"), LayoutParams);

	TestTrue(TEXT("auto_layout should succeed"), Result.bSuccess);

	if (Result.Data.IsValid())
	{
		FString ResultPath;
		Result.Data->TryGetStringField(TEXT("asset_path"), ResultPath);
		TestEqual(TEXT("asset_path should match"), ResultPath, MatPath);

		double NodeCount = 0;
		Result.Data->TryGetNumberField(TEXT("node_count"), NodeCount);
		TestEqual(TEXT("node_count should be 1"), static_cast<int32>(NodeCount), 1);
	}

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialAutoLayoutEmptyTest,
	"Cortex.Material.Graph.AutoLayout.Empty",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialAutoLayoutEmptyTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestLayoutEmpty_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_LayoutEmpty_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> LayoutParams = MakeShared<FJsonObject>();
	LayoutParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult Result = Handler.Execute(TEXT("auto_layout"), LayoutParams);

	TestTrue(TEXT("auto_layout on empty material should succeed"), Result.bSuccess);

	if (Result.Data.IsValid())
	{
		double NodeCount = 0;
		Result.Data->TryGetNumberField(TEXT("node_count"), NodeCount);
		TestEqual(TEXT("node_count should be 0"), static_cast<int32>(NodeCount), 0);
	}

	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialSetNodePropertyTest,
	"Cortex.Material.Graph.SetNodeProperty.Basic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialSetNodePropertyTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestSetProp_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_SetProp_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	// Add scalar parameter node
	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
	FString NodeId;
	if (AddResult.Data.IsValid()) AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);

	// Test 1: FNameProperty (ParameterName)
	TSharedPtr<FJsonObject> SetNameParams = MakeShared<FJsonObject>();
	SetNameParams->SetStringField(TEXT("asset_path"), MatPath);
	SetNameParams->SetStringField(TEXT("node_id"), NodeId);
	SetNameParams->SetStringField(TEXT("property_name"), TEXT("ParameterName"));
	SetNameParams->SetStringField(TEXT("value"), TEXT("MyRoughness"));
	FCortexCommandResult NameResult = Handler.Execute(TEXT("set_node_property"), SetNameParams);
	TestTrue(TEXT("Should set FNameProperty (ParameterName)"), NameResult.bSuccess);

	// Test 2: FFloatProperty (DefaultValue)
	TSharedPtr<FJsonObject> SetFloatParams = MakeShared<FJsonObject>();
	SetFloatParams->SetStringField(TEXT("asset_path"), MatPath);
	SetFloatParams->SetStringField(TEXT("node_id"), NodeId);
	SetFloatParams->SetStringField(TEXT("property_name"), TEXT("DefaultValue"));
	SetFloatParams->SetNumberField(TEXT("value"), 0.5);
	FCortexCommandResult FloatResult = Handler.Execute(TEXT("set_node_property"), SetFloatParams);
	TestTrue(TEXT("Should set FFloatProperty (DefaultValue)"), FloatResult.bSuccess);

	// Test 3: FIntProperty (SortPriority) - MaterialExpressions have this property
	TSharedPtr<FJsonObject> SetIntParams = MakeShared<FJsonObject>();
	SetIntParams->SetStringField(TEXT("asset_path"), MatPath);
	SetIntParams->SetStringField(TEXT("node_id"), NodeId);
	SetIntParams->SetStringField(TEXT("property_name"), TEXT("SortPriority"));
	SetIntParams->SetNumberField(TEXT("value"), 10);
	FCortexCommandResult IntResult = Handler.Execute(TEXT("set_node_property"), SetIntParams);
	TestTrue(TEXT("Should set FIntProperty (SortPriority)"), IntResult.bSuccess);

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialSetNodePropertyStructTextTest,
	"Cortex.Material.Graph.SetNodeProperty.StructText",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialSetNodePropertyStructTextTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestStructText_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_StructText_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	TestTrue(TEXT("Material creation should succeed"), Handler.Execute(TEXT("create_material"), CreateParams).bSuccess);

	FCortexMaterialGraphTarget Target;
	FCortexCommandResult LoadError;
	TestTrue(TEXT("Material should load"), FCortexMaterialGraphTarget::Load(MatPath, Target, LoadError));

	// Constant3Vector.Constant accepts Unreal text form.
	TSharedPtr<FJsonObject> AddConstantParams = MakeShared<FJsonObject>();
	AddConstantParams->SetStringField(TEXT("asset_path"), MatPath);
	AddConstantParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionConstant3Vector"));
	const FCortexCommandResult AddConstantResult = Handler.Execute(TEXT("add_node"), AddConstantParams);
	TestTrue(TEXT("add Constant3Vector should succeed"), AddConstantResult.bSuccess);

	FString ConstantNodeId;
	if (AddConstantResult.Data.IsValid())
	{
		AddConstantResult.Data->TryGetStringField(TEXT("node_id"), ConstantNodeId);
	}

	TSharedPtr<FJsonObject> SetConstantParams = MakeShared<FJsonObject>();
	SetConstantParams->SetStringField(TEXT("asset_path"), MatPath);
	SetConstantParams->SetStringField(TEXT("node_id"), ConstantNodeId);
	SetConstantParams->SetStringField(TEXT("property_name"), TEXT("Constant"));
	SetConstantParams->SetStringField(TEXT("value"), TEXT("(R=0.8,G=0.2,B=0.1,A=1)"));
	const FCortexCommandResult SetConstantResult = Handler.Execute(TEXT("set_node_property"), SetConstantParams);
	TestTrue(TEXT("Constant3Vector.Constant accepts text form"), SetConstantResult.bSuccess);

	UMaterialExpressionConstant3Vector* ConstExpr =
		Cast<UMaterialExpressionConstant3Vector>(Target.FindExpression(ConstantNodeId));
	TestNotNull(TEXT("Constant3Vector expression is reachable"), ConstExpr);
	if (ConstExpr)
	{
		TestTrue(TEXT("Constant.R ~= 0.8"), FMath::IsNearlyEqual(ConstExpr->Constant.R, 0.8f, 0.0001f));
		TestTrue(TEXT("Constant.G ~= 0.2"), FMath::IsNearlyEqual(ConstExpr->Constant.G, 0.2f, 0.0001f));
		TestTrue(TEXT("Constant.B ~= 0.1"), FMath::IsNearlyEqual(ConstExpr->Constant.B, 0.1f, 0.0001f));
		TestTrue(TEXT("Constant.A ~= 1.0"), FMath::IsNearlyEqual(ConstExpr->Constant.A, 1.0f, 0.0001f));
	}

	// VectorParameter.DefaultValue accepts the same text form.
	TSharedPtr<FJsonObject> AddVectorParams = MakeShared<FJsonObject>();
	AddVectorParams->SetStringField(TEXT("asset_path"), MatPath);
	AddVectorParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionVectorParameter"));
	const FCortexCommandResult AddVectorResult = Handler.Execute(TEXT("add_node"), AddVectorParams);
	TestTrue(TEXT("add VectorParameter should succeed"), AddVectorResult.bSuccess);

	FString VectorNodeId;
	if (AddVectorResult.Data.IsValid())
	{
		AddVectorResult.Data->TryGetStringField(TEXT("node_id"), VectorNodeId);
	}

	TSharedPtr<FJsonObject> SetVectorParams = MakeShared<FJsonObject>();
	SetVectorParams->SetStringField(TEXT("asset_path"), MatPath);
	SetVectorParams->SetStringField(TEXT("node_id"), VectorNodeId);
	SetVectorParams->SetStringField(TEXT("property_name"), TEXT("DefaultValue"));
	SetVectorParams->SetStringField(TEXT("value"), TEXT("(R=1,G=0.5,B=0.25,A=1)"));
	const FCortexCommandResult SetVectorResult = Handler.Execute(TEXT("set_node_property"), SetVectorParams);
	TestTrue(TEXT("VectorParameter.DefaultValue accepts text form"), SetVectorResult.bSuccess);

	UMaterialExpressionVectorParameter* VectorExpr =
		Cast<UMaterialExpressionVectorParameter>(Target.FindExpression(VectorNodeId));
	TestNotNull(TEXT("VectorParameter expression is reachable"), VectorExpr);
	if (VectorExpr)
	{
		TestTrue(TEXT("DefaultValue.R ~= 1.0"), FMath::IsNearlyEqual(VectorExpr->DefaultValue.R, 1.0f, 0.0001f));
		TestTrue(TEXT("DefaultValue.G ~= 0.5"), FMath::IsNearlyEqual(VectorExpr->DefaultValue.G, 0.5f, 0.0001f));
		TestTrue(TEXT("DefaultValue.B ~= 0.25"), FMath::IsNearlyEqual(VectorExpr->DefaultValue.B, 0.25f, 0.0001f));
		TestTrue(TEXT("DefaultValue.A ~= 1.0"), FMath::IsNearlyEqual(VectorExpr->DefaultValue.A, 1.0f, 0.0001f));
	}

	// Invalid text is refused and leaves the previous value untouched.
	TSharedPtr<FJsonObject> SetInvalidParams = MakeShared<FJsonObject>();
	SetInvalidParams->SetStringField(TEXT("asset_path"), MatPath);
	SetInvalidParams->SetStringField(TEXT("node_id"), ConstantNodeId);
	SetInvalidParams->SetStringField(TEXT("property_name"), TEXT("Constant"));
	SetInvalidParams->SetStringField(TEXT("value"), TEXT("(R=bad,G=0.2,B=0.1,A=1)"));
	const FCortexCommandResult SetInvalidResult = Handler.Execute(TEXT("set_node_property"), SetInvalidParams);
	TestFalse(TEXT("Invalid text is refused"), SetInvalidResult.bSuccess);
	TestTrue(TEXT("Refusal names the object form"), SetInvalidResult.ErrorMessage.Contains(TEXT("object")));
	TestTrue(TEXT("Refusal names the text form"), SetInvalidResult.ErrorMessage.Contains(TEXT("text")));
	if (ConstExpr)
	{
		TestTrue(TEXT("Refused value leaves Constant.R unchanged"),
			FMath::IsNearlyEqual(ConstExpr->Constant.R, 0.8f, 0.0001f));
	}

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialAutoLayoutDisconnectedTest,
	"Cortex.Material.Graph.AutoLayout.Disconnected",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialAutoLayoutDisconnectedTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestLayoutDisc_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_LayoutDisc_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	// Add 3 disconnected ScalarParameter nodes
	for (int32 i = 0; i < 3; ++i)
	{
		TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
		AddParams->SetStringField(TEXT("asset_path"), MatPath);
		AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
		Handler.Execute(TEXT("add_node"), AddParams);
	}

	// Run auto_layout
	TSharedPtr<FJsonObject> LayoutParams = MakeShared<FJsonObject>();
	LayoutParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult Result = Handler.Execute(TEXT("auto_layout"), LayoutParams);

	TestTrue(TEXT("auto_layout should succeed on disconnected nodes"), Result.bSuccess);

	// Shared layout engine positions all nodes including disconnected ones
	// (as separate subgraphs), so node_count should be 3
	if (Result.Data.IsValid())
	{
		double NodeCount = 0;
		Result.Data->TryGetNumberField(TEXT("node_count"), NodeCount);
		TestEqual(TEXT("node_count should be 3 (all nodes laid out by shared engine)"),
			static_cast<int32>(NodeCount), 3);
	}

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialAutoLayoutCenteringTest,
	"Cortex.Material.Graph.AutoLayout.VerticalCentering",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialAutoLayoutCenteringTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestLayoutCenter_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_LayoutCenter_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	// Add 1 ScalarParameter and connect to MaterialResult
	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
	FString NodeId;
	if (AddResult.Data.IsValid()) AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);

	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), MatPath);
	ConnectParams->SetStringField(TEXT("source_node"), NodeId);
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("Roughness"));
	Handler.Execute(TEXT("connect"), ConnectParams);

	// Run auto_layout
	TSharedPtr<FJsonObject> LayoutParams = MakeShared<FJsonObject>();
	LayoutParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult Result = Handler.Execute(TEXT("auto_layout"), LayoutParams);

	TestTrue(TEXT("auto_layout should succeed"), Result.bSuccess);

	// Load material to verify node position
	UMaterial* Material = LoadObject<UMaterial>(nullptr, *MatPath);
	TestNotNull(TEXT("Should load material"), Material);

	if (Material && Material->GetExpressions().Num() > 0)
	{
		// Find our scalar parameter node
		UMaterialExpression* ParamNode = nullptr;
		for (UMaterialExpression* Expr : Material->GetExpressions())
		{
			if (Expr->GetName() == NodeId)
			{
				ParamNode = Expr;
				break;
			}
		}

		TestNotNull(TEXT("Should find parameter node"), ParamNode);
		if (ParamNode)
		{
			// Shared layout engine centers by total height including node dimensions:
			// For a single node, StartY = -NodeHeight/2. With UE API sizing:
			// GetHeight() = Max(18 + 1*21, 130) = 130, preview visible (+116), title (+30)
			// Total height = 30 + 130 + 116 = 276, StartY = -138.
			// After grid snapping (GridSnapSize=16): RoundToInt(-138/16) * 16 = -144.
			TestEqual(TEXT("Single node in column should be centered accounting for node height"),
				ParamNode->MaterialExpressionEditorY, -144);
		}
	}

	// Cleanup
	if (Material) Material->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialAutoLayoutCycleTest,
	"Cortex.Material.Graph.AutoLayout.CycleDetection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialAutoLayoutCycleTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestLayoutCycle_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_LayoutCycle_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	// Add multiple connected nodes to create a complex graph
	// TextureCoordinate -> Multiply -> Add -> MaterialResult
	TSharedPtr<FJsonObject> AddUVParams = MakeShared<FJsonObject>();
	AddUVParams->SetStringField(TEXT("asset_path"), MatPath);
	AddUVParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionTextureCoordinate"));
	FCortexCommandResult UVResult = Handler.Execute(TEXT("add_node"), AddUVParams);
	FString UVNodeId;
	if (UVResult.Data.IsValid()) UVResult.Data->TryGetStringField(TEXT("node_id"), UVNodeId);

	TSharedPtr<FJsonObject> AddMulParams = MakeShared<FJsonObject>();
	AddMulParams->SetStringField(TEXT("asset_path"), MatPath);
	AddMulParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionMultiply"));
	FCortexCommandResult MulResult = Handler.Execute(TEXT("add_node"), AddMulParams);
	FString MulNodeId;
	if (MulResult.Data.IsValid()) MulResult.Data->TryGetStringField(TEXT("node_id"), MulNodeId);

	TSharedPtr<FJsonObject> AddAddParams = MakeShared<FJsonObject>();
	AddAddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddAddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionAdd"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddAddParams);
	FString AddNodeId;
	if (AddResult.Data.IsValid()) AddResult.Data->TryGetStringField(TEXT("node_id"), AddNodeId);

	// Connect UV -> Multiply
	TSharedPtr<FJsonObject> Connect1 = MakeShared<FJsonObject>();
	Connect1->SetStringField(TEXT("asset_path"), MatPath);
	Connect1->SetStringField(TEXT("source_node"), UVNodeId);
	Connect1->SetNumberField(TEXT("source_output"), 0);
	Connect1->SetStringField(TEXT("target_node"), MulNodeId);
	Connect1->SetStringField(TEXT("target_input"), TEXT("A"));
	Handler.Execute(TEXT("connect"), Connect1);

	// Connect Multiply -> Add
	TSharedPtr<FJsonObject> Connect2 = MakeShared<FJsonObject>();
	Connect2->SetStringField(TEXT("asset_path"), MatPath);
	Connect2->SetStringField(TEXT("source_node"), MulNodeId);
	Connect2->SetNumberField(TEXT("source_output"), 0);
	Connect2->SetStringField(TEXT("target_node"), AddNodeId);
	Connect2->SetStringField(TEXT("target_input"), TEXT("A"));
	Handler.Execute(TEXT("connect"), Connect2);

	// Connect Add -> MaterialResult
	TSharedPtr<FJsonObject> Connect3 = MakeShared<FJsonObject>();
	Connect3->SetStringField(TEXT("asset_path"), MatPath);
	Connect3->SetStringField(TEXT("source_node"), AddNodeId);
	Connect3->SetNumberField(TEXT("source_output"), 0);
	Connect3->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	Connect3->SetStringField(TEXT("target_input"), TEXT("BaseColor"));
	Handler.Execute(TEXT("connect"), Connect3);

	// Run auto_layout - should handle complex graphs without hanging
	TSharedPtr<FJsonObject> LayoutParams = MakeShared<FJsonObject>();
	LayoutParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult Result = Handler.Execute(TEXT("auto_layout"), LayoutParams);

	TestTrue(TEXT("auto_layout should succeed on complex graph"), Result.bSuccess);

	if (Result.Data.IsValid())
	{
		double NodeCount = 0;
		Result.Data->TryGetNumberField(TEXT("node_count"), NodeCount);
		TestEqual(TEXT("node_count should be 3"), static_cast<int32>(NodeCount), 3);
	}

	// Cleanup
	UObject* LoadedAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedAsset) LoadedAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialSetNodePropertyEnumTest,
	"Cortex.Material.Graph.SetNodeProperty.ByteEnum",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialSetNodePropertyEnumTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestEnumProp_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_EnumProp_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionSceneTexture"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
	TestTrue(TEXT("add_node SceneTexture should succeed"), AddResult.bSuccess);

	FString NodeId;
	if (AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}

	TSharedPtr<FJsonObject> SetParams = MakeShared<FJsonObject>();
	SetParams->SetStringField(TEXT("asset_path"), MatPath);
	SetParams->SetStringField(TEXT("node_id"), NodeId);
	SetParams->SetStringField(TEXT("property_name"), TEXT("SceneTextureId"));
	SetParams->SetStringField(TEXT("value"), TEXT("PPI_PostProcessInput0"));
	FCortexCommandResult SetResult = Handler.Execute(TEXT("set_node_property"), SetParams);

	TestTrue(TEXT("Should set FByteProperty enum (SceneTextureId)"), SetResult.bSuccess);

	if (SetResult.Data.IsValid())
	{
		bool bUpdated = false;
		SetResult.Data->TryGetBoolField(TEXT("updated"), bUpdated);
		TestTrue(TEXT("updated should be true"), bUpdated);
	}

	UMaterial* Material = LoadObject<UMaterial>(nullptr, *MatPath);
	if (Material)
	{
		for (UMaterialExpression* Expr : Material->GetExpressions())
		{
			if (Expr->GetName() == NodeId)
			{
				UMaterialExpressionSceneTexture* SceneTex =
					Cast<UMaterialExpressionSceneTexture>(Expr);
				TestNotNull(TEXT("Should cast to SceneTexture"), SceneTex);
				if (SceneTex)
				{
					TestEqual(TEXT("SceneTextureId should be PPI_PostProcessInput0"),
						static_cast<int32>(SceneTex->SceneTextureId),
						static_cast<int32>(PPI_PostProcessInput0));
				}
				break;
			}
		}
		Material->MarkAsGarbage();
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialAutoLayoutNodeSeparationTest,
	"Cortex.Material.Graph.AutoLayout.NodeSeparation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialAutoLayoutNodeSeparationTest::RunTest(const FString& Parameters)
{
	// Regression test: nodes feeding MaterialResult must be placed at NEGATIVE X
	// (to the left of MaterialResult at x=0) and nodes at different depths must
	// be at different X positions.
	//
	// Graph: TextureCoordinate -> Multiply.A -> MaterialResult.BaseColor (2-hop chain)
	//
	// Expected after auto_layout:
	//   TextureCoordinate.X < Multiply.X   (deeper node further left)
	//   Multiply.X < 0                     (all expressions left of MaterialResult)
	//
	// Bug before fix: TextureCoordinate.X=0, Multiply.X=224 (both positive, overlap with MaterialResult)

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestLayoutSep_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_Sep_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	// Add TextureCoordinate (source)
	TSharedPtr<FJsonObject> AddUVParams = MakeShared<FJsonObject>();
	AddUVParams->SetStringField(TEXT("asset_path"), MatPath);
	AddUVParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionTextureCoordinate"));
	FCortexCommandResult UVResult = Handler.Execute(TEXT("add_node"), AddUVParams);
	FString UVNodeId;
	if (UVResult.Data.IsValid()) UVResult.Data->TryGetStringField(TEXT("node_id"), UVNodeId);

	// Add Multiply (intermediate)
	TSharedPtr<FJsonObject> AddMulParams = MakeShared<FJsonObject>();
	AddMulParams->SetStringField(TEXT("asset_path"), MatPath);
	AddMulParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionMultiply"));
	FCortexCommandResult MulResult = Handler.Execute(TEXT("add_node"), AddMulParams);
	FString MulNodeId;
	if (MulResult.Data.IsValid()) MulResult.Data->TryGetStringField(TEXT("node_id"), MulNodeId);

	// TextureCoordinate -> Multiply.A
	TSharedPtr<FJsonObject> Connect1 = MakeShared<FJsonObject>();
	Connect1->SetStringField(TEXT("asset_path"), MatPath);
	Connect1->SetStringField(TEXT("source_node"), UVNodeId);
	Connect1->SetNumberField(TEXT("source_output"), 0);
	Connect1->SetStringField(TEXT("target_node"), MulNodeId);
	Connect1->SetStringField(TEXT("target_input"), TEXT("A"));
	Handler.Execute(TEXT("connect"), Connect1);

	// Multiply -> MaterialResult.BaseColor
	TSharedPtr<FJsonObject> Connect2 = MakeShared<FJsonObject>();
	Connect2->SetStringField(TEXT("asset_path"), MatPath);
	Connect2->SetStringField(TEXT("source_node"), MulNodeId);
	Connect2->SetNumberField(TEXT("source_output"), 0);
	Connect2->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	Connect2->SetStringField(TEXT("target_input"), TEXT("BaseColor"));
	Handler.Execute(TEXT("connect"), Connect2);

	// Run auto_layout
	TSharedPtr<FJsonObject> LayoutParams = MakeShared<FJsonObject>();
	LayoutParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult Result = Handler.Execute(TEXT("auto_layout"), LayoutParams);
	TestTrue(TEXT("auto_layout should succeed"), Result.bSuccess);

	// Read back positions
	UMaterial* Material = LoadObject<UMaterial>(nullptr, *MatPath);
	TestNotNull(TEXT("Should load material"), Material);

	if (Material && Material->GetEditorOnlyData())
	{
		UMaterialExpression* UVNode = nullptr;
		UMaterialExpression* MulNode = nullptr;

		for (UMaterialExpression* Expr : Material->GetEditorOnlyData()->ExpressionCollection.Expressions)
		{
			if (!Expr) continue;
			if (Expr->GetName() == UVNodeId) UVNode = Expr;
			if (Expr->GetName() == MulNodeId) MulNode = Expr;
		}

		TestNotNull(TEXT("Should find UV node"), UVNode);
		TestNotNull(TEXT("Should find Multiply node"), MulNode);

		if (UVNode && MulNode)
		{
			// Source (TextureCoordinate) must be further left than intermediate (Multiply)
			TestTrue(TEXT("TextureCoordinate.X should be less than Multiply.X"),
				UVNode->MaterialExpressionEditorX < MulNode->MaterialExpressionEditorX);

			// All expression nodes should be to the LEFT of MaterialResult (negative X)
			TestTrue(TEXT("Multiply.X should be negative (left of MaterialResult at x=0)"),
				MulNode->MaterialExpressionEditorX < 0);
		}
	}

	if (Material) Material->MarkAsGarbage();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialAutoLayoutNoOverlapTest,
	"Cortex.Material.Graph.AutoLayout.NoOverlap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialAutoLayoutNoOverlapTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestOverlap_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_Overlap_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	auto AddNode = [&](const FString& ExprClass) -> FString
	{
		TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
		P->SetStringField(TEXT("asset_path"), MatPath);
		P->SetStringField(TEXT("expression_class"), ExprClass);
		FCortexCommandResult R = Handler.Execute(TEXT("add_node"), P);
		FString Id;
		if (R.Data.IsValid())
		{
			R.Data->TryGetStringField(TEXT("node_id"), Id);
		}
		return Id;
	};

	const FString SceneTex1 = AddNode(TEXT("MaterialExpressionTextureCoordinate"));
	const FString SceneTex2 = AddNode(TEXT("MaterialExpressionTextureCoordinate"));
	const FString Constant = AddNode(TEXT("MaterialExpressionConstant"));

	auto Connect = [&](const FString& SourceNode, int32 SourceOutput, const FString& TargetInput)
	{
		TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
		P->SetStringField(TEXT("asset_path"), MatPath);
		P->SetStringField(TEXT("source_node"), SourceNode);
		P->SetNumberField(TEXT("source_output"), SourceOutput);
		P->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
		P->SetStringField(TEXT("target_input"), TargetInput);
		Handler.Execute(TEXT("connect"), P);
	};

	Connect(SceneTex1, 0, TEXT("BaseColor"));
	Connect(Constant, 0, TEXT("Roughness"));
	Connect(SceneTex2, 0, TEXT("EmissiveColor"));

	TSharedPtr<FJsonObject> LayoutParams = MakeShared<FJsonObject>();
	LayoutParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult Result = Handler.Execute(TEXT("auto_layout"), LayoutParams);
	TestTrue(TEXT("auto_layout should succeed"), Result.bSuccess);

	UMaterial* Material = LoadObject<UMaterial>(nullptr, *MatPath);
	TestNotNull(TEXT("Should load material"), Material);

	if (Material)
	{
		struct FNodeRect
		{
			FString Id;
			int32 X = 0;
			int32 Y = 0;
			int32 W = 0;
			int32 H = 0;
		};

		TArray<FNodeRect> Rects;
		for (UMaterialExpression* Expr : Material->GetExpressions())
		{
			if (!Expr)
			{
				continue;
			}

			FNodeRect R;
			R.Id = Expr->GetName();
			R.X = Expr->MaterialExpressionEditorX;
			R.Y = Expr->MaterialExpressionEditorY;
			R.W = FMath::Max(Expr->GetWidth(), CortexMaterialLayout::MinNodeWidth)
				+ CortexMaterialLayout::NodeChromePaddingX;
			R.H = CortexMaterialLayout::TitleBarHeight
				+ FMath::Max(Expr->GetHeight(), CortexMaterialLayout::MinNodeHeight)
				+ (!Expr->bHidePreviewWindow && !Expr->bCollapsed ? CortexMaterialLayout::PreviewHeight : 0);
			Rects.Add(R);
		}

		for (int32 i = 0; i < Rects.Num(); ++i)
		{
			for (int32 j = i + 1; j < Rects.Num(); ++j)
			{
				const bool bOverlap =
					Rects[i].X < Rects[j].X + Rects[j].W &&
					Rects[j].X < Rects[i].X + Rects[i].W &&
					Rects[i].Y < Rects[j].Y + Rects[j].H &&
					Rects[j].Y < Rects[i].Y + Rects[i].H;

				TestFalse(
					FString::Printf(TEXT("Nodes %s and %s should not overlap"),
						*Rects[i].Id, *Rects[j].Id),
					bOverlap);
			}
		}

		Material->MarkAsGarbage();
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialAutoLayoutAllInputsTest,
	"Cortex.Material.Graph.AutoLayout.AllMaterialInputs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialAutoLayoutAllInputsTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestAllInputs_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_AllInputs_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionConstant"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
	FString NodeId;
	if (AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}

	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), MatPath);
	ConnectParams->SetStringField(TEXT("source_node"), NodeId);
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("AmbientOcclusion"));
	FCortexCommandResult ConnectResult = Handler.Execute(TEXT("connect"), ConnectParams);
	TestTrue(TEXT("connect AmbientOcclusion should succeed"), ConnectResult.bSuccess);

	TSharedPtr<FJsonObject> ListParams = MakeShared<FJsonObject>();
	ListParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult ListResult = Handler.Execute(TEXT("list_connections"), ListParams);
	TestTrue(TEXT("list_connections should succeed"), ListResult.bSuccess);
	if (ListResult.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* ConnectionsArray = nullptr;
		if (ListResult.Data->TryGetArrayField(TEXT("connections"), ConnectionsArray) && ConnectionsArray)
		{
			bool bFoundAmbientOcclusion = false;
			for (const TSharedPtr<FJsonValue>& Value : *ConnectionsArray)
			{
				if (!Value.IsValid())
				{
					continue;
				}

				const TSharedPtr<FJsonObject> ConnectionObj = Value->AsObject();
				if (!ConnectionObj.IsValid())
				{
					continue;
				}

				FString ListedTargetInput;
				if (ConnectionObj->TryGetStringField(TEXT("target_input"), ListedTargetInput)
					&& ListedTargetInput == TEXT("AmbientOcclusion"))
				{
					bFoundAmbientOcclusion = true;
					break;
				}
			}

			TestTrue(TEXT("AmbientOcclusion should be listed in material result connections"),
				bFoundAmbientOcclusion);
		}
	}

	TSharedPtr<FJsonObject> LayoutParams = MakeShared<FJsonObject>();
	LayoutParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult Result = Handler.Execute(TEXT("auto_layout"), LayoutParams);
	TestTrue(TEXT("auto_layout should succeed"), Result.bSuccess);

	UMaterial* Material = LoadObject<UMaterial>(nullptr, *MatPath);
	TestNotNull(TEXT("Should load material"), Material);

	if (Material)
	{
		for (UMaterialExpression* Expr : Material->GetExpressions())
		{
			if (Expr && Expr->GetName() == NodeId)
			{
				TestTrue(
					TEXT("Node connected to AmbientOcclusion should be at negative X (left of MaterialResult)"),
					Expr->MaterialExpressionEditorX < 0);
				break;
			}
		}
		Material->MarkAsGarbage();
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialAutoLayoutResultGapTest,
	"Cortex.Material.Graph.AutoLayout.MaterialResultGap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialAutoLayoutResultGapTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestResultGap_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_ResultGap_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionConstant"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
	FString NodeId;
	if (AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}

	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), MatPath);
	ConnectParams->SetStringField(TEXT("source_node"), NodeId);
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("Roughness"));
	Handler.Execute(TEXT("connect"), ConnectParams);

	TSharedPtr<FJsonObject> LayoutParams = MakeShared<FJsonObject>();
	LayoutParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult Result = Handler.Execute(TEXT("auto_layout"), LayoutParams);
	TestTrue(TEXT("auto_layout should succeed"), Result.bSuccess);

	UMaterial* Material = LoadObject<UMaterial>(nullptr, *MatPath);
	TestNotNull(TEXT("Should load material"), Material);

	if (Material)
	{
		for (UMaterialExpression* Expr : Material->GetExpressions())
		{
			if (Expr && Expr->GetName() == NodeId)
			{
				const int32 RightEdge = Expr->MaterialExpressionEditorX
					+ FMath::Max(Expr->GetWidth(), CortexMaterialLayout::MinNodeWidth)
					+ CortexMaterialLayout::NodeChromePaddingX;
				TestTrue(
					FString::Printf(TEXT("Expression right edge (%d) should be left of x=0"), RightEdge),
					RightEdge < 0);
				break;
			}
		}
		Material->MarkAsGarbage();
	}

	return true;
}

// Task-5 selected-value contract (token-efficiency TE05) for material.get_node: the string
// array `properties` restricts the serialized editable expression fields to the requested
// names; absence/empty keeps the current full read. Node identity and the special
// collection/parameter selectors must survive the selection.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialGetNodeSelectedPropertiesTest,
	"Cortex.Material.Graph.GetNode.SelectedProperties",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialGetNodeSelectedPropertiesTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestGetNodeSel_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_GetNodeSel_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	const FString MpcName = FString::Printf(TEXT("MPC_TestSel_%s"), *Suffix);
	const FString MpcDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_MPCSel_%s"), *Suffix);

	FCortexMaterialCommandHandler Handler;

	// The collection-parameter expression keeps the collection/parameter selectors in scope.
	TSharedPtr<FJsonObject> CreateMpcParams = MakeShared<FJsonObject>();
	CreateMpcParams->SetStringField(TEXT("asset_path"), MpcDir);
	CreateMpcParams->SetStringField(TEXT("name"), MpcName);
	FCortexCommandResult MpcResult = Handler.Execute(TEXT("create_collection"), CreateMpcParams);
	TestTrue(TEXT("collection fixture is created"), MpcResult.bSuccess);
	FString MpcPath;
	if (MpcResult.Data.IsValid())
	{
		MpcResult.Data->TryGetStringField(TEXT("asset_path"), MpcPath);
	}

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionCollectionParameter"));
	FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
	TestTrue(TEXT("collection parameter node is added"), AddResult.bSuccess);
	FString NodeId;
	if (AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}
	TestFalse(TEXT("node_id is populated"), NodeId.IsEmpty());

	TSharedPtr<FJsonObject> SetCollectionParams = MakeShared<FJsonObject>();
	SetCollectionParams->SetStringField(TEXT("asset_path"), MatPath);
	SetCollectionParams->SetStringField(TEXT("node_id"), NodeId);
	SetCollectionParams->SetStringField(TEXT("property_name"), TEXT("Collection"));
	SetCollectionParams->SetStringField(TEXT("value"), MpcPath);
	TestTrue(TEXT("Collection is set"),
		Handler.Execute(TEXT("set_node_property"), SetCollectionParams).bSuccess);

	TSharedPtr<FJsonObject> SetNameParams = MakeShared<FJsonObject>();
	SetNameParams->SetStringField(TEXT("asset_path"), MatPath);
	SetNameParams->SetStringField(TEXT("node_id"), NodeId);
	SetNameParams->SetStringField(TEXT("property_name"), TEXT("ParameterName"));
	SetNameParams->SetStringField(TEXT("value"), TEXT("Task5Selected"));
	TestTrue(TEXT("ParameterName is set"),
		Handler.Execute(TEXT("set_node_property"), SetNameParams).bSuccess);

	// Unfiltered read keeps every editable property (the fallback contract).
	TSharedPtr<FJsonObject> FullParams = MakeShared<FJsonObject>();
	FullParams->SetStringField(TEXT("asset_path"), MatPath);
	FullParams->SetStringField(TEXT("node_id"), NodeId);
	const FCortexCommandResult Full = Handler.Execute(TEXT("get_node"), FullParams);
	TestTrue(TEXT("unfiltered get_node succeeds"), Full.bSuccess);
	if (Full.Data.IsValid())
	{
		const TSharedPtr<FJsonObject>* FullProperties = nullptr;
		const bool bHasFullProperties =
			Full.Data->TryGetObjectField(TEXT("properties"), FullProperties)
			&& FullProperties != nullptr && FullProperties->IsValid();
		TestTrue(TEXT("unfiltered read keeps the properties object"), bHasFullProperties);
		if (bHasFullProperties)
		{
			TestTrue(TEXT("unfiltered read keeps an unrelated editable property"),
				(*FullProperties)->HasField(TEXT("Desc")));
			TestTrue(TEXT("unfiltered read keeps the selectable property"),
				(*FullProperties)->HasField(TEXT("ParameterName")));
		}
	}

	// Selected read exposes only the requested editable property.
	TSharedPtr<FJsonObject> SelectedParams = MakeShared<FJsonObject>();
	SelectedParams->SetStringField(TEXT("asset_path"), MatPath);
	SelectedParams->SetStringField(TEXT("node_id"), NodeId);
	SelectedParams->SetArrayField(TEXT("properties"), {
		MakeShared<FJsonValueString>(TEXT("ParameterName")) });
	const FCortexCommandResult Selected = Handler.Execute(TEXT("get_node"), SelectedParams);
	TestTrue(TEXT("selected get_node succeeds"), Selected.bSuccess);
	TestTrue(TEXT("selected get_node returns a payload"), Selected.Data.IsValid());
	if (!Selected.Data.IsValid())
	{
		return false;
	}

	const TSharedPtr<FJsonObject>* SelectedProperties = nullptr;
	TestTrue(TEXT("selected get_node keeps the properties object"),
		Selected.Data->TryGetObjectField(TEXT("properties"), SelectedProperties)
			&& SelectedProperties != nullptr
			&& SelectedProperties->IsValid());
	if (SelectedProperties != nullptr && SelectedProperties->IsValid())
	{
		TestEqual(TEXT("exact selected property count"), (*SelectedProperties)->Values.Num(), 1);

		FString SelectedPropertyValue;
		TestTrue(TEXT("selected editable property is exposed"),
			(*SelectedProperties)->TryGetStringField(TEXT("ParameterName"), SelectedPropertyValue));
		TestEqual(TEXT("selected editable property keeps its value"),
			SelectedPropertyValue, TEXT("Task5Selected"));
		TestFalse(TEXT("selected read excludes an unrequested editable property"),
			(*SelectedProperties)->HasField(TEXT("Desc")));
		TestFalse(TEXT("selected read excludes the unrequested object reference"),
			(*SelectedProperties)->HasField(TEXT("Collection")));
	}

	// Node identity and the special collection/parameter selectors survive selection.
	FString ResultNodeId;
	Selected.Data->TryGetStringField(TEXT("node_id"), ResultNodeId);
	TestEqual(TEXT("selected read keeps node_id"), ResultNodeId, NodeId);
	FString ResultExprClass;
	Selected.Data->TryGetStringField(TEXT("expression_class"), ResultExprClass);
	TestEqual(TEXT("selected read keeps expression_class"), ResultExprClass,
		TEXT("MaterialExpressionCollectionParameter"));
	TestTrue(TEXT("selected read keeps position"),
		Selected.Data->HasTypedField<EJson::Object>(TEXT("position")));
	FString SelectedCollectionPath;
	Selected.Data->TryGetStringField(TEXT("collection_path"), SelectedCollectionPath);
	TestTrue(TEXT("selected read keeps collection_path"),
		SelectedCollectionPath.Contains(MpcName));
	FString SelectedParameterName;
	Selected.Data->TryGetStringField(TEXT("parameter_name"), SelectedParameterName);
	TestEqual(TEXT("selected read keeps parameter_name"), SelectedParameterName,
		TEXT("Task5Selected"));

	// An empty selector is the documented full-read fallback.
	TSharedPtr<FJsonObject> EmptyParams = MakeShared<FJsonObject>();
	EmptyParams->SetStringField(TEXT("asset_path"), MatPath);
	EmptyParams->SetStringField(TEXT("node_id"), NodeId);
	EmptyParams->SetArrayField(TEXT("properties"), TArray<TSharedPtr<FJsonValue>>());
	const FCortexCommandResult Empty = Handler.Execute(TEXT("get_node"), EmptyParams);
	TestTrue(TEXT("empty selected get_node succeeds"), Empty.bSuccess);
	if (Empty.Data.IsValid())
	{
		const TSharedPtr<FJsonObject>* EmptyProperties = nullptr;
		const bool bHasEmptyProperties =
			Empty.Data->TryGetObjectField(TEXT("properties"), EmptyProperties)
			&& EmptyProperties != nullptr && EmptyProperties->IsValid();
		TestTrue(TEXT("empty selector keeps the properties object"), bHasEmptyProperties);
		if (bHasEmptyProperties)
		{
			TestTrue(TEXT("empty selector keeps the complete property set"),
				(*EmptyProperties)->HasField(TEXT("Desc")));
		}
	}

	// An unknown selected property refuses; it must not fall back to the full read.
	TSharedPtr<FJsonObject> UnknownParams = MakeShared<FJsonObject>();
	UnknownParams->SetStringField(TEXT("asset_path"), MatPath);
	UnknownParams->SetStringField(TEXT("node_id"), NodeId);
	UnknownParams->SetArrayField(TEXT("properties"), {
		MakeShared<FJsonValueString>(TEXT("CortexTask5NoSuchProperty")) });
	const FCortexCommandResult Unknown = Handler.Execute(TEXT("get_node"), UnknownParams);
	TestFalse(TEXT("unknown selected property refuses"), Unknown.bSuccess);
	TestEqual(TEXT("unknown selected property refuses with PROPERTY_NOT_FOUND"),
		Unknown.ErrorCode, CortexErrorCodes::PropertyNotFound);
	TestTrue(TEXT("unknown selected property refusal does not fall back to the full read"),
		!Unknown.Data.IsValid() || !Unknown.Data->HasField(TEXT("properties")));

	// Cleanup
	UObject* LoadedMat = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedMat) LoadedMat->MarkAsGarbage();

	UObject* LoadedMpc = LoadObject<UObject>(nullptr, *MpcPath);
	if (LoadedMpc) LoadedMpc->MarkAsGarbage();

	return true;
}

// Task-5 review fix: the material selector validates the ROOT segment with the same editable
// admission before traversing, so a dotted selector cannot cross a non-editable root into the
// owning material. `MaterialExpression::Material` is a plain `UPROPERTY()` pointer
// (MaterialExpression.h:179-184) that the full node read excludes, while the owning material's
// `TwoSided` is editable (Material.h:559-561): the pair is exactly the reviewed
// excluded-root/editable-leaf case.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialGetNodeSelectedPropertiesExcludedRootTest,
	"Cortex.Material.Graph.GetNode.SelectedPropertiesExcludedRoot",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialGetNodeSelectedPropertiesExcludedRootTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestGetNodeRoot_%s"), *Suffix);
	const FString MatDir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_GetNodeRoot_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *MatDir, *MatName);

	FCortexMaterialCommandHandler Handler;

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), MatDir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
	AddParams->SetStringField(TEXT("asset_path"), MatPath);
	AddParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
	const FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
	TestTrue(TEXT("scalar parameter node is added"), AddResult.bSuccess);
	FString NodeId;
	if (AddResult.Data.IsValid())
	{
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}
	TestFalse(TEXT("node_id is populated"), NodeId.IsEmpty());

	UMaterial* Material = LoadObject<UMaterial>(nullptr, *MatPath);
	TestNotNull(TEXT("material fixture loads"), Material);
	if (Material == nullptr)
	{
		return false;
	}

	UMaterialExpression* Expr = nullptr;
	for (UMaterialExpression* Candidate : Material->GetExpressions())
	{
		if (Candidate != nullptr && Candidate->GetName() == NodeId)
		{
			Expr = Candidate;
			break;
		}
	}
	TestNotNull(TEXT("fixture expression resolves"), Expr);
	if (Expr == nullptr)
	{
		Material->MarkAsGarbage();
		return false;
	}

	// Fixture setup: the engine sets `MaterialExpression::Material` when an expression is
	// loaded/duplicated (MaterialExpressions.cpp:896). A freshly created expression in this editor
	// session may not have it yet, so establish the same engine state explicitly — the regression
	// must exercise the root admission, never a null object pointer.
	if (Expr->Material == nullptr)
	{
		Expr->Material = Material;
	}
	TestNotNull(TEXT("fixture expression has a populated Material root"), Expr->Material.Get());

	// Pin the exact reviewed shape: the root is excluded by the readable admission while the leaf
	// it reaches is editable.
	FProperty* RootProperty = Expr->GetClass()->FindPropertyByName(FName(TEXT("Material")));
	TestNotNull(TEXT("excluded root property exists on the expression"), RootProperty);
	if (RootProperty != nullptr)
	{
		TestTrue(TEXT("root property is excluded by the editable admission"),
			!RootProperty->HasAnyPropertyFlags(CPF_Edit)
			|| RootProperty->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_DisableEditOnInstance));
	}
	FProperty* LeafProperty = UMaterial::StaticClass()->FindPropertyByName(FName(TEXT("TwoSided")));
	TestNotNull(TEXT("editable leaf property exists on the owning material"), LeafProperty);
	if (LeafProperty != nullptr)
	{
		TestTrue(TEXT("leaf property is editable"), LeafProperty->HasAnyPropertyFlags(CPF_Edit));
	}

	// The full node read excludes the non-editable root entirely.
	{
		TSharedPtr<FJsonObject> FullParams = MakeShared<FJsonObject>();
		FullParams->SetStringField(TEXT("asset_path"), MatPath);
		FullParams->SetStringField(TEXT("node_id"), NodeId);
		const FCortexCommandResult Full = Handler.Execute(TEXT("get_node"), FullParams);
		TestTrue(TEXT("full read succeeds"), Full.bSuccess);
		if (Full.Data.IsValid())
		{
			const TSharedPtr<FJsonObject>* FullProperties = nullptr;
			const bool bHasFullProperties =
				Full.Data->TryGetObjectField(TEXT("properties"), FullProperties)
				&& FullProperties != nullptr && FullProperties->IsValid();
			TestTrue(TEXT("full read keeps the properties object"), bHasFullProperties);
			if (bHasFullProperties)
			{
				TestFalse(TEXT("full read excludes the non-editable Material root"),
					(*FullProperties)->HasField(TEXT("Material")));
			}
		}
	}

	// A dotted selector through that excluded root refuses with no properties payload.
	{
		TSharedPtr<FJsonObject> SelectedParams = MakeShared<FJsonObject>();
		SelectedParams->SetStringField(TEXT("asset_path"), MatPath);
		SelectedParams->SetStringField(TEXT("node_id"), NodeId);
		SelectedParams->SetArrayField(TEXT("properties"), {
			MakeShared<FJsonValueString>(TEXT("Material.TwoSided")) });
		const FCortexCommandResult Selected = Handler.Execute(TEXT("get_node"), SelectedParams);
		TestFalse(TEXT("selector through an excluded root refuses"), Selected.bSuccess);
		TestEqual(TEXT("excluded-root refusal uses PROPERTY_NOT_FOUND"),
			Selected.ErrorCode, CortexErrorCodes::PropertyNotFound);
		TestTrue(TEXT("excluded-root refusal carries no properties payload"),
			!Selected.Data.IsValid() || !Selected.Data->HasField(TEXT("properties")));
	}

	// Cleanup
	UObject* LoadedMat = LoadObject<UMaterial>(nullptr, *MatPath);
	if (LoadedMat) LoadedMat->MarkAsGarbage();

	return true;
}
