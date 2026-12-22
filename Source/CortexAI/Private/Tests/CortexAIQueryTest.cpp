#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "AIGraphNode.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphSchema.h"
#include "EnvironmentQuery/Contexts/EnvQueryContext_Querier.h"
#include "EnvironmentQuery/EnvQuery.h"
#include "EnvironmentQuery/EnvQueryOption.h"
#include "EnvironmentQuery/Generators/EnvQueryGenerator_Composite.h"
#include "EnvironmentQuery/Generators/EnvQueryGenerator_SimpleGrid.h"
#include "EnvironmentQuery/Tests/EnvQueryTest_Distance.h"
#include "EnvironmentQuery/Tests/EnvQueryTest_Trace.h"
#include "Tests/CortexAITestUtils.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAIQueryReadbackTest,
	"Cortex.AI.Query.Readback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAIQueryReadbackTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAITest;
	FFixture Fixture;

	UEnvQuery* Query = Fixture.NewAsset<UEnvQuery>(TEXT("EQS_Test"));
	UEnvQueryOption* Option = NewObject<UEnvQueryOption>(Query);
	UEnvQueryGenerator_SimpleGrid* Grid = NewObject<UEnvQueryGenerator_SimpleGrid>(Query);
	Grid->GridSize.DefaultValue = 321.0f;
	Option->Generator = Grid;
	UEnvQueryTest_Distance* Distance = NewObject<UEnvQueryTest_Distance>(Query);
	Distance->ScoringFactor.DefaultValue = 2.5f;
	Option->Tests.Add(Distance);
	Query->GetOptionsMutable().Add(Option);

	const FCortexCommandResult Read = Fixture.Run(TEXT("get_query"), AssetParams(Query->GetPathName()));
	if (!TestTrue(TEXT("get_query succeeds: ") + Read.ErrorMessage, Read.bSuccess))
	{
		return true;
	}
	const TArray<TSharedPtr<FJsonObject>> Options = Objects(Read.Data, TEXT("options"));
	if (!TestEqual(TEXT("one option"), Options.Num(), 1))
	{
		return true;
	}
	TestEqual(TEXT("generator"), String(Object(Options[0], TEXT("generator")), TEXT("class")), TEXT("EnvQueryGenerator_SimpleGrid"));
	const TSharedPtr<FJsonObject> GridSize = Object(Object(Object(Options[0], TEXT("generator")), TEXT("properties")), TEXT("GridSize"));
	TestTrue(TEXT("generator settings are readable"), GridSize.IsValid() && GridSize->GetNumberField(TEXT("DefaultValue")) == 321.0);
	const TArray<TSharedPtr<FJsonObject>> Tests = Objects(Options[0], TEXT("tests"));
	if (TestEqual(TEXT("one test"), Tests.Num(), 1))
	{
		TestEqual(TEXT("test class"), String(Tests[0], TEXT("class")), TEXT("EnvQueryTest_Distance"));
		TestEqual(TEXT("scoring factor"), Tests[0]->GetNumberField(TEXT("scoring_factor")), 2.5);
	}
	const TArray<TSharedPtr<FJsonValue>>* Contexts = nullptr;
	const FString Querier = UEnvQueryContext_Querier::StaticClass()->GetPathName();
	TestTrue(TEXT("querier context reported"), Read.Data->TryGetArrayField(TEXT("contexts"), Contexts)
		&& Contexts->ContainsByPredicate([&Querier](const TSharedPtr<FJsonValue>& Value) { return Value->AsString() == Querier; }));

	// A test disabled in the editor is compiled out of the runtime options and only lives in the graph.
	UClass* GraphClass = FindObject<UClass>(nullptr, TEXT("/Script/EnvironmentQueryEditor.EnvironmentQueryGraph"));
	UClass* SchemaClass = FindObject<UClass>(nullptr, TEXT("/Script/EnvironmentQueryEditor.EdGraphSchema_EnvironmentQuery"));
	UClass* OptionNodeClass = FindObject<UClass>(nullptr, TEXT("/Script/EnvironmentQueryEditor.EnvironmentQueryGraphNode_Option"));
	UClass* TestNodeClass = FindObject<UClass>(nullptr, TEXT("/Script/EnvironmentQueryEditor.EnvironmentQueryGraphNode_Test"));
	if (!GraphClass || !SchemaClass || !OptionNodeClass || !TestNodeClass)
	{
		AddInfo(TEXT("EnvironmentQueryEditor plugin is not loaded; disabled-test readback skipped"));
	}
	else
	{
		UEdGraph* Graph = NewObject<UEdGraph>(Query, GraphClass, TEXT("EnvironmentQuery"), RF_Transactional);
		Graph->Schema = SchemaClass;
		const FObjectProperty* GraphProperty = FindFProperty<FObjectProperty>(UEnvQuery::StaticClass(), TEXT("EdGraph"));
		GraphProperty->SetObjectPropertyValue_InContainer(Query, Graph);
		Graph->GetSchema()->CreateDefaultNodesForGraph(*Graph);
		UAIGraphNode* OptionNode = NewObject<UAIGraphNode>(Graph, OptionNodeClass);
		OptionNode->NodeInstance = Option;
		OptionNode->CreateNewGuid();
		OptionNode->AllocateDefaultPins();
		Graph->Nodes.Add(OptionNode);
		CastChecked<UAIGraphNode>(Graph->Nodes[0])->GetOutputPin()->MakeLinkTo(OptionNode->GetInputPin());
		UAIGraphNode* EnabledNode = NewObject<UAIGraphNode>(Graph, TestNodeClass);
		EnabledNode->NodeInstance = Distance;
		EnabledNode->CreateNewGuid();
		UAIGraphNode* DisabledNode = NewObject<UAIGraphNode>(Graph, TestNodeClass);
		DisabledNode->NodeInstance = NewObject<UEnvQueryTest_Trace>(Query);
		DisabledNode->CreateNewGuid();
		FindFProperty<FBoolProperty>(TestNodeClass, TEXT("bTestEnabled"))->SetPropertyValue_InContainer(DisabledNode, false);
		OptionNode->SubNodes = { DisabledNode, EnabledNode };

		const FCortexCommandResult WithGraph = Fixture.Run(TEXT("get_query"), AssetParams(Query->GetPathName()));
		const TArray<TSharedPtr<FJsonObject>> GraphOptions = Objects(WithGraph.Data, TEXT("options"));
		const TArray<TSharedPtr<FJsonObject>> Disabled = GraphOptions.Num() == 1
			? Objects(GraphOptions[0], TEXT("disabled_tests")) : TArray<TSharedPtr<FJsonObject>>();
		if (TestTrue(TEXT("disabled test reported"), Disabled.Num() == 1 && String(Disabled[0], TEXT("class")) == TEXT("EnvQueryTest_Trace")))
		{
			const TArray<TSharedPtr<FJsonObject>> Enabled = Objects(GraphOptions[0], TEXT("tests"));
			TestTrue(TEXT("positions count disabled tests"), Int(Disabled[0], TEXT("index")) == 0
				&& Enabled.Num() == 1 && Int(Enabled[0], TEXT("index")) == 1);

			// A disabled test is editable and stays disabled.
			TSharedPtr<FJsonObject> Edit = Fixture.WriteParams(Query);
			TSharedPtr<FJsonObject> Properties = Params();
			Properties->SetNumberField(TEXT("ItemHeightOffset"), 55);
			Edit->SetStringField(TEXT("node"), String(Disabled[0], TEXT("node_id")));
			Edit->SetObjectField(TEXT("properties"), Properties);
			const FCortexCommandResult Edited = Fixture.Run(TEXT("set_query_node_properties"), Edit);
			TestTrue(TEXT("disabled test edited: ") + Edited.ErrorMessage, Edited.bSuccess
				&& CastChecked<UEnvQueryTest_Trace>(DisabledNode->NodeInstance)->ItemHeightOffset.DefaultValue == 55.0f);
			TestTrue(TEXT("disabled test stays out of the runtime option"), Option->Tests.Num() == 1 && Option->Tests[0] == Distance);
		}
	}

	// A composite generator holds its generators as subobjects; their contexts are the query's contexts.
	UEnvQuery* Nested = Fixture.NewAsset<UEnvQuery>(TEXT("EQS_Nested"));
	UEnvQueryOption* NestedOption = NewObject<UEnvQueryOption>(Nested);
	UEnvQueryGenerator_Composite* Composite = NewObject<UEnvQueryGenerator_Composite>(Nested);
	const FArrayProperty* Generators = FindFProperty<FArrayProperty>(UEnvQueryGenerator_Composite::StaticClass(), TEXT("Generators"));
	FScriptArrayHelper Helper(Generators, Generators->ContainerPtrToValuePtr<void>(Composite));
	Helper.AddValue();
	CastFieldChecked<FObjectProperty>(Generators->Inner)->SetObjectPropertyValue(
		Helper.GetRawPtr(0), NewObject<UEnvQueryGenerator_SimpleGrid>(Composite));
	NestedOption->Generator = Composite;
	Nested->GetOptionsMutable().Add(NestedOption);
	const FCortexCommandResult NestedRead = Fixture.Run(TEXT("get_query"), AssetParams(Nested->GetPathName()));
	const TArray<TSharedPtr<FJsonValue>>* NestedContexts = nullptr;
	TestTrue(TEXT("nested generator context reported"), NestedRead.Data.IsValid()
		&& NestedRead.Data->TryGetArrayField(TEXT("contexts"), NestedContexts)
		&& NestedContexts->ContainsByPredicate([&Querier](const TSharedPtr<FJsonValue>& Value) { return Value->AsString() == Querier; }));

	TSharedPtr<FJsonObject> ListParams = Params();
	ListParams->SetStringField(TEXT("path_filter"), Fixture.Root);
	const TArray<TSharedPtr<FJsonObject>> Queries = Objects(Fixture.Run(TEXT("list_queries"), ListParams).Data, TEXT("queries"));
	TestTrue(TEXT("listed"), Queries.Num() == 2 && String(Queries[1], TEXT("asset_path")) == Query->GetPathName());

	TestEqual(TEXT("unknown asset"),
		Fixture.Run(TEXT("get_query"), AssetParams(TEXT("/Game/Temp/CortexAITest_Missing/EQS_None"))).ErrorCode,
		CortexErrorCodes::AssetNotFound);
	UBehaviorTree* Tree = Fixture.NewAsset<UBehaviorTree>(TEXT("BT_NotAQuery"));
	TestEqual(TEXT("wrong asset type"),
		Fixture.Run(TEXT("get_query"), AssetParams(Tree->GetPathName())).ErrorCode, CortexErrorCodes::AssetNotFound);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
