#include "Misc/AutomationTest.h"
#include "CortexEngineCompat.h"
#include "CortexBPCommandHandler.h"
#include "CortexTypes.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "K2Node_VariableGet.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "GameFramework/Actor.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "UObject/SavePackage.h"
#include "HAL/FileManager.h"
#include "CortexTestRetire.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalyzeForMigrationBasicTest,
	"Cortex.Blueprint.AnalyzeForMigration.Basic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPAnalyzeForMigrationBasicTest::RunTest(const FString& Parameters)
{
	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> AnalyzeParams = MakeShared<FJsonObject>();
	AnalyzeParams->SetStringField(TEXT("asset_path"), TEXT("/Game/Blueprints/BP_ComplexActor"));

	FCortexCommandResult AnalyzeResult = Handler.Execute(TEXT("analyze_for_migration"), AnalyzeParams);

	if (!AnalyzeResult.bSuccess)
	{
		AddInfo(TEXT("BP_ComplexActor not available in this project — skipping content-dependent assertions"));
		return true;
	}

	TestTrue(TEXT("AnalyzeForMigration should return data"), AnalyzeResult.Data.IsValid());

	if (AnalyzeResult.Data.IsValid())
	{
		// Verify all expected top-level fields exist
		const TArray<TSharedPtr<FJsonValue>>* VariablesArray = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* FunctionsArray = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* ComponentsArray = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* DynComponentsArray = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* GraphsArray = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* TimelinesArray = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* DispatchersArray = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* InterfacesArray = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* LatentNodesArray = nullptr;
		const TSharedPtr<FJsonObject>* ComplexityObj = nullptr;

		TestTrue(TEXT("variables field should exist"),
			AnalyzeResult.Data->TryGetArrayField(TEXT("variables"), VariablesArray));
		TestTrue(TEXT("functions field should exist"),
			AnalyzeResult.Data->TryGetArrayField(TEXT("functions"), FunctionsArray));
		TestTrue(TEXT("scs_components field should exist"),
			AnalyzeResult.Data->TryGetArrayField(TEXT("scs_components"), ComponentsArray));
		TestTrue(TEXT("dynamic_components field should exist"),
			AnalyzeResult.Data->TryGetArrayField(TEXT("dynamic_components"), DynComponentsArray));
		TestTrue(TEXT("graphs field should exist"),
			AnalyzeResult.Data->TryGetArrayField(TEXT("graphs"), GraphsArray));
		TestTrue(TEXT("timelines field should exist"),
			AnalyzeResult.Data->TryGetArrayField(TEXT("timelines"), TimelinesArray));
		TestTrue(TEXT("event_dispatchers field should exist"),
			AnalyzeResult.Data->TryGetArrayField(TEXT("event_dispatchers"), DispatchersArray));
		TestTrue(TEXT("interfaces_implemented field should exist"),
			AnalyzeResult.Data->TryGetArrayField(TEXT("interfaces_implemented"), InterfacesArray));
		TestTrue(TEXT("latent_nodes field should exist"),
			AnalyzeResult.Data->TryGetArrayField(TEXT("latent_nodes"), LatentNodesArray));
		TestTrue(TEXT("complexity_metrics field should exist"),
			AnalyzeResult.Data->TryGetObjectField(TEXT("complexity_metrics"), ComplexityObj));

		// Verify metadata fields
		FString Name;
		TestTrue(TEXT("name field should exist"), AnalyzeResult.Data->TryGetStringField(TEXT("name"), Name));
		TestEqual(TEXT("name should be BP_ComplexActor"), Name, TEXT("BP_ComplexActor"));

		FString Type;
		TestTrue(TEXT("type field should exist"), AnalyzeResult.Data->TryGetStringField(TEXT("type"), Type));
		TestFalse(TEXT("type should not be Unknown"), Type == TEXT("Unknown"));

		FString ParentClass;
		TestTrue(TEXT("parent_class should exist"), AnalyzeResult.Data->TryGetStringField(TEXT("parent_class"), ParentClass));

		bool bIsCompiled = false;
		TestTrue(TEXT("is_compiled should exist"), AnalyzeResult.Data->TryGetBoolField(TEXT("is_compiled"), bIsCompiled));

		// Verify complexity_metrics fields
		if (ComplexityObj && ComplexityObj->IsValid())
		{
			double TotalNodes = 0;
			TestTrue(TEXT("total_nodes should exist"),
				(*ComplexityObj)->TryGetNumberField(TEXT("total_nodes"), TotalNodes));
			TestTrue(TEXT("total_nodes should be > 0"), TotalNodes > 0);

			FString Confidence;
			TestTrue(TEXT("migration_confidence should exist"),
				(*ComplexityObj)->TryGetStringField(TEXT("migration_confidence"), Confidence));
			TestTrue(TEXT("migration_confidence should be high/medium/low"),
				Confidence == TEXT("high") || Confidence == TEXT("medium") || Confidence == TEXT("low"));
		}

		// Verify graphs have expected sub-fields
		if (GraphsArray && GraphsArray->Num() > 0)
		{
			const TSharedPtr<FJsonObject> GraphObj = (*GraphsArray)[0]->AsObject();
			TestTrue(TEXT("graphs[0] should have name"), GraphObj->HasField(TEXT("name")));
			TestTrue(TEXT("graphs[0] should have node_count"), GraphObj->HasField(TEXT("node_count")));
			TestTrue(TEXT("graphs[0] should have has_tick"), GraphObj->HasField(TEXT("has_tick")));
			TestTrue(TEXT("graphs[0] should have custom_event_params"), GraphObj->HasField(TEXT("custom_event_params")));
		}

		if (ComponentsArray && ComponentsArray->Num() > 0)
		{
			const TSharedPtr<FJsonObject> FirstComp = (*ComponentsArray)[0]->AsObject();
			TestTrue(TEXT("scs_component should have delegates field"),
				FirstComp->HasField(TEXT("delegates")));
			TestTrue(TEXT("scs_component should have bound_events_in_graph field"),
				FirstComp->HasField(TEXT("bound_events_in_graph")));
		}

		if (TimelinesArray && TimelinesArray->Num() > 0)
		{
			const TSharedPtr<FJsonObject> FirstTimeline = (*TimelinesArray)[0]->AsObject();
			TestTrue(TEXT("timeline should have replicated field"),
				FirstTimeline->HasField(TEXT("replicated")));
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalyzeForMigrationSelfContainedTest,
	"Cortex.Blueprint.AnalyzeForMigration.SelfContained",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPAnalyzeForMigrationSelfContainedTest::RunTest(const FString& Parameters)
{
	// Create a transient Blueprint programmatically
	UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(),
		GetTransientPackage(),
		FName(TEXT("BP_AnalysisTest_Transient")),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass()
	);

	if (!TestBP)
	{
		AddError(TEXT("Failed to create test Blueprint"));
		return false;
	}

	// Add a variable to the Blueprint
	FEdGraphPinType FloatPinType;
	FloatPinType.PinCategory = UEdGraphSchema_K2::PC_Real;
	FloatPinType.PinSubCategory = UEdGraphSchema_K2::PC_Float;
	FBlueprintEditorUtils::AddMemberVariable(TestBP, TEXT("TestHealth"), FloatPinType, TEXT("100.0"));

	// Compile so the generated class is available
	FKismetEditorUtilities::CompileBlueprint(TestBP);

	// Run the analysis via the command handler
	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TestBP->GetPathName());

	FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);

	TestTrue(TEXT("Analysis should succeed on transient BP"), Result.bSuccess);
	TestTrue(TEXT("Data should be valid"), Result.Data.IsValid());

	if (Result.Data.IsValid())
	{
		// Verify name
		FString Name;
		Result.Data->TryGetStringField(TEXT("name"), Name);
		TestEqual(TEXT("Name should match"), Name, TEXT("BP_AnalysisTest_Transient"));

		// Verify type
		FString Type;
		Result.Data->TryGetStringField(TEXT("type"), Type);
		TestEqual(TEXT("Type should be Actor"), Type, TEXT("Actor"));

		// Verify parent class
		FString ParentClass;
		Result.Data->TryGetStringField(TEXT("parent_class"), ParentClass);
		TestEqual(TEXT("Parent class should be Actor"), ParentClass, TEXT("Actor"));

		// Verify compiled
		bool bIsCompiled = false;
		Result.Data->TryGetBoolField(TEXT("is_compiled"), bIsCompiled);
		TestTrue(TEXT("Should be compiled"), bIsCompiled);

		// Verify variables include our TestHealth with new schema fields
		const TArray<TSharedPtr<FJsonValue>>* Variables = nullptr;
		if (Result.Data->TryGetArrayField(TEXT("variables"), Variables) && Variables && Variables->Num() > 0)
		{
			bool bFoundTestHealth = false;
			for (const TSharedPtr<FJsonValue>& VarVal : *Variables)
			{
				const TSharedPtr<FJsonObject> VarObj = VarVal->AsObject();
				if (!VarObj.IsValid())
				{
					continue;
				}
				FString VarName;
				VarObj->TryGetStringField(TEXT("name"), VarName);
				if (VarName == TEXT("TestHealth"))
				{
					bFoundTestHealth = true;

					// Verify new schema fields exist
					TestTrue(TEXT("Variable should have is_replicated field"),
						VarObj->HasField(TEXT("is_replicated")));
					TestTrue(TEXT("Variable should have container_type field"),
						VarObj->HasField(TEXT("container_type")));

					FString ContainerType;
					VarObj->TryGetStringField(TEXT("container_type"), ContainerType);
					TestEqual(TEXT("container_type should be None for scalar"), ContainerType, TEXT("None"));

					bool bReplicated = true;
					VarObj->TryGetBoolField(TEXT("is_replicated"), bReplicated);
					TestFalse(TEXT("TestHealth should not be replicated"), bReplicated);
					break;
				}
			}
			TestTrue(TEXT("Should find TestHealth variable"), bFoundTestHealth);
		}
		else
		{
			AddError(TEXT("Variables array should not be empty"));
		}

		// Verify at least one graph exists (EventGraph)
		const TArray<TSharedPtr<FJsonValue>>* Graphs = nullptr;
		if (Result.Data->TryGetArrayField(TEXT("graphs"), Graphs))
		{
			TestTrue(TEXT("Should have at least 1 graph"), Graphs->Num() >= 1);
		}

		// Verify complexity_metrics
		const TSharedPtr<FJsonObject>* Metrics = nullptr;
		if (Result.Data->TryGetObjectField(TEXT("complexity_metrics"), Metrics) && Metrics && Metrics->IsValid())
		{
			FString Confidence;
			(*Metrics)->TryGetStringField(TEXT("migration_confidence"), Confidence);
			TestEqual(TEXT("Simple BP should have high confidence"), Confidence, TEXT("high"));
		}

		TestTrue(TEXT("dynamic_components should exist"), Result.Data->HasField(TEXT("dynamic_components")));
		TestTrue(TEXT("instanced_subobjects should exist"), Result.Data->HasField(TEXT("instanced_subobjects")));
		TestTrue(TEXT("referenced_user_types should exist"), Result.Data->HasField(TEXT("referenced_user_types")));
		TestTrue(TEXT("cdo_overrides should exist"), Result.Data->HasField(TEXT("cdo_overrides")));
		TestTrue(TEXT("entity_summary should exist"), Result.Data->HasField(TEXT("entity_summary")));

		FString ParentClassPath;
		TestTrue(TEXT("parent_class_path should exist"),
			Result.Data->TryGetStringField(TEXT("parent_class_path"), ParentClassPath));
		TestTrue(TEXT("parent_class_path should contain /Script/"),
			ParentClassPath.Contains(TEXT("/Script/")));
	}

	// Cleanup
	CortexTest::Retire(TestBP);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalyzeForMigrationInvalidPathTest,
	"Cortex.Blueprint.AnalyzeForMigration.InvalidPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPAnalyzeForMigrationInvalidPathTest::RunTest(const FString& Parameters)
{
	FCortexBPCommandHandler Handler;

	// Test with non-existent path
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TEXT("/Game/NonExistent/BP_DoesNotExist"));

	FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
	TestFalse(TEXT("Should fail for non-existent BP"), Result.bSuccess);

	// Test with missing asset_path param
	TSharedPtr<FJsonObject> EmptyParams = MakeShared<FJsonObject>();
	FCortexCommandResult EmptyResult = Handler.Execute(TEXT("analyze_for_migration"), EmptyParams);
	TestFalse(TEXT("Should fail for missing asset_path"), EmptyResult.bSuccess);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalyzeForMigrationSectionsSelectorTest,
	"Cortex.Blueprint.AnalyzeForMigration.SectionsSelector",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPAnalyzeForMigrationSectionsSelectorTest::RunTest(const FString& Parameters)
{
	UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(),
		GetTransientPackage(),
		FName(TEXT("BP_AnalysisSections_Transient")),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass());
	if (!TestBP)
	{
		AddError(TEXT("Failed to create test Blueprint"));
		return false;
	}

	FKismetEditorUtilities::CompileBlueprint(TestBP);

	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TestBP->GetPathName());

	// Omitted selector = full output
	const FCortexCommandResult Full = Handler.Execute(TEXT("analyze_for_migration"), Params);
	TestTrue(TEXT("Unfiltered analysis should succeed"), Full.bSuccess);

	TArray<TSharedPtr<FJsonValue>> Sections;
	Sections.Add(MakeShared<FJsonValueString>(TEXT("variables")));
	Sections.Add(MakeShared<FJsonValueString>(TEXT("complexity_metrics")));
	Params->SetArrayField(TEXT("sections"), Sections);

	const FCortexCommandResult Selected = Handler.Execute(TEXT("analyze_for_migration"), Params);
	TestTrue(TEXT("Selected analysis should succeed"), Selected.bSuccess);
	if (Selected.bSuccess && Selected.Data.IsValid())
	{
		TSet<FString> Keys;
		for (const auto& Pair : Selected.Data->Values)
		{
			Keys.Add(CortexEngineCompat::JsonKeyToString(Pair.Key));
		}
		const TSet<FString> Expected = {
			TEXT("name"), TEXT("asset_path"), TEXT("type"), TEXT("parent_class"), TEXT("native_parent_class"),
			TEXT("parent_class_path"),
			TEXT("variables"), TEXT("complexity_metrics")};
		TestTrue(TEXT("Output must be exactly identity fields plus the selected sections"),
			Keys.Num() == Expected.Num() && Keys.Includes(Expected));
		if (Full.bSuccess && Full.Data.IsValid())
		{
			TestTrue(TEXT("Unfiltered output must carry the other sections"),
				Full.Data->HasField(TEXT("functions")) && Full.Data->HasField(TEXT("entity_summary")));
		}
	}

	CortexTest::Retire(TestBP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalyzeForMigrationUnknownSectionRefusedTest,
	"Cortex.Blueprint.AnalyzeForMigration.UnknownSectionRefused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPAnalyzeForMigrationUnknownSectionRefusedTest::RunTest(const FString& Parameters)
{
	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TEXT("/Game/NonExistent/BP_DoesNotExist"));

	TArray<TSharedPtr<FJsonValue>> Sections;
	Sections.Add(MakeShared<FJsonValueString>(TEXT("variables")));
	Sections.Add(MakeShared<FJsonValueString>(TEXT("bogus_section")));
	Sections.Add(MakeShared<FJsonValueNumber>(7));
	Params->SetArrayField(TEXT("sections"), Sections);

	const FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
	TestFalse(TEXT("Unknown section must be refused"), Result.bSuccess);
	TestEqual(TEXT("Error code"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	TestTrue(TEXT("Message names the unknown section"), Result.ErrorMessage.Contains(TEXT("bogus_section")));
	TestTrue(TEXT("Message names the non-string entry"), Result.ErrorMessage.Contains(TEXT("non-string")));
	TestTrue(TEXT("Message lists valid names"), Result.ErrorMessage.Contains(TEXT("complexity_metrics")));
	TestFalse(TEXT("Refusal precedes asset loading (not a BLUEPRINT_NOT_FOUND)"),
		Result.ErrorCode == CortexErrorCodes::BlueprintNotFound);

	// Empty array = all sections (accepted)
	Params->SetArrayField(TEXT("sections"), TArray<TSharedPtr<FJsonValue>>());
	const FCortexCommandResult Empty = Handler.Execute(TEXT("analyze_for_migration"), Params);
	TestEqual(TEXT("Empty selector proceeds to asset load"), Empty.ErrorCode, CortexErrorCodes::BlueprintNotFound);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalysisV3VariableFieldsTest,
	"Cortex.Blueprint.Analysis.V3VariableFields",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisV3VariableFieldsTest::RunTest(const FString& Parameters)
{
	// Create transient Blueprint (same pattern as SelfContainedTest)
	UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(),
		GetTransientPackage(),
		FName(TEXT("BP_V3VarFieldsTest")),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass());
	TestNotNull(TEXT("Test Blueprint created"), TestBP);
	if (!TestBP) { return false; }

	// Add a variable with known flags
	FEdGraphPinType PinType;
	PinType.PinCategory = UEdGraphSchema_K2::PC_Float;
	const bool bAdded = FBlueprintEditorUtils::AddMemberVariable(TestBP, TEXT("TestHealth"), PinType);
	TestTrue(TEXT("Variable added"), bAdded);
	if (!bAdded || TestBP->NewVariables.Num() == 0)
	{
		CortexTest::Retire(TestBP);
		return false;
	}

	// Explicitly make it internal/transient to verify "None" access output.
	TestBP->NewVariables[0].PropertyFlags = CPF_Transient;

	// Compile
	FKismetEditorUtilities::CompileBlueprint(TestBP);

	// Run analysis via command handler (same pattern as SelfContainedTest)
	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TestBP->GetPathName());
	FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
	TestTrue(TEXT("Analysis succeeded"), Result.bSuccess);

	if (!Result.bSuccess || !Result.Data.IsValid())
	{
		CortexTest::Retire(TestBP);
		return false;
	}

	// Check variable has new V3 fields
	const TArray<TSharedPtr<FJsonValue>>* Variables = nullptr;
	TestTrue(TEXT("Has variables"), Result.Data->TryGetArrayField(TEXT("variables"), Variables));
	if (Variables && Variables->Num() > 0)
	{
		const TSharedPtr<FJsonObject>& VarObj = (*Variables)[0]->AsObject();
		TestTrue(TEXT("Has uproperty_specifier"), VarObj->HasField(TEXT("uproperty_specifier")));
		TestTrue(TEXT("Has blueprint_access"), VarObj->HasField(TEXT("blueprint_access")));
		TestTrue(TEXT("Has reference_type"), VarObj->HasField(TEXT("reference_type")));
		TestTrue(TEXT("Has replication object"), VarObj->HasField(TEXT("replication")));
		TestTrue(TEXT("Has is_save_game"), VarObj->HasField(TEXT("is_save_game")));
		TestTrue(TEXT("Has is_transient"), VarObj->HasField(TEXT("is_transient")));
		TestTrue(TEXT("Has is_gameplay_tag"), VarObj->HasField(TEXT("is_gameplay_tag")));
		TestTrue(TEXT("Has is_instanced"), VarObj->HasField(TEXT("is_instanced")));
		TestEqual(TEXT("uproperty_specifier should be None for internal var"),
			VarObj->GetStringField(TEXT("uproperty_specifier")), FString(TEXT("None")));
		TestEqual(TEXT("blueprint_access should be None for internal var"),
			VarObj->GetStringField(TEXT("blueprint_access")), FString(TEXT("None")));
	}

	CortexTest::Retire(TestBP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexBPAnalysisV3FunctionFieldsTest,
    "Cortex.Blueprint.Analysis.V3FunctionFields",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisV3FunctionFieldsTest::RunTest(const FString& Parameters)
{
    UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
        AActor::StaticClass(),
        GetTransientPackage(),
        FName(TEXT("BP_V3FuncFieldsTest")),
        BPTYPE_Normal,
        UBlueprint::StaticClass(),
        UBlueprintGeneratedClass::StaticClass());
    TestNotNull(TEXT("Test Blueprint created"), TestBP);
    if (!TestBP) { return false; }

    // Add a function graph with a unique name to avoid duplicate function conflicts
    UEdGraph* FuncGraph = FBlueprintEditorUtils::CreateNewGraph(
        TestBP, FName(TEXT("V3UniqueFunc")), UEdGraph::StaticClass(),
        UEdGraphSchema_K2::StaticClass());
    FBlueprintEditorUtils::AddFunctionGraph<UClass>(TestBP, FuncGraph, true, static_cast<UClass*>(nullptr));
    FKismetEditorUtilities::CompileBlueprint(TestBP);

    FCortexBPCommandHandler Handler;
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("asset_path"), TestBP->GetPathName());
    FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
    TestTrue(TEXT("Analysis succeeded"), Result.bSuccess);

    const TArray<TSharedPtr<FJsonValue>>* Functions;
    TestTrue(TEXT("Has functions"), Result.Data->TryGetArrayField(TEXT("functions"), Functions));
    if (Functions && Functions->Num() > 0)
    {
        const TSharedPtr<FJsonObject>& FuncObj = (*Functions)[0]->AsObject();
        TestTrue(TEXT("Has is_override"), FuncObj->HasField(TEXT("is_override")));
        TestTrue(TEXT("Has rpc_type"), FuncObj->HasField(TEXT("rpc_type")));
        TestTrue(TEXT("Has access"), FuncObj->HasField(TEXT("access")));
        TestTrue(TEXT("Has local_variables"), FuncObj->HasField(TEXT("local_variables")));
    }

    CortexTest::Retire(TestBP);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexBPAnalysisV3InputBindingsTest,
    "Cortex.Blueprint.Analysis.V3InputBindings",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisV3InputBindingsTest::RunTest(const FString& Parameters)
{
    UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
        AActor::StaticClass(),
        GetTransientPackage(),
        FName(TEXT("BP_V3InputTest")),
        BPTYPE_Normal,
        UBlueprint::StaticClass(),
        UBlueprintGeneratedClass::StaticClass());
    TestNotNull(TEXT("Test Blueprint created"), TestBP);
    if (!TestBP) { return false; }

    FKismetEditorUtilities::CompileBlueprint(TestBP);

    FCortexBPCommandHandler Handler;
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("asset_path"), TestBP->GetPathName());
    FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
    TestTrue(TEXT("Analysis succeeded"), Result.bSuccess);
    // Should have the field even if empty
    TestTrue(TEXT("Has input_bindings"), Result.Data->HasField(TEXT("input_bindings")));

    CortexTest::Retire(TestBP);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexBPAnalysisV3ConstructionScriptTest,
    "Cortex.Blueprint.Analysis.V3ConstructionScript",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisV3ConstructionScriptTest::RunTest(const FString& Parameters)
{
    UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
        AActor::StaticClass(),
        GetTransientPackage(),
        FName(TEXT("BP_V3ConstructionTest")),
        BPTYPE_Normal,
        UBlueprint::StaticClass(),
        UBlueprintGeneratedClass::StaticClass());
    TestNotNull(TEXT("Test Blueprint created"), TestBP);
    if (!TestBP) { return false; }

    FKismetEditorUtilities::CompileBlueprint(TestBP);

    FCortexBPCommandHandler Handler;
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("asset_path"), TestBP->GetPathName());
    FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
    TestTrue(TEXT("Analysis succeeded"), Result.bSuccess);
    TestTrue(TEXT("Has construction_script"), Result.Data->HasField(TEXT("construction_script")));

    CortexTest::Retire(TestBP);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCortexBPAnalysisV3ConfidenceTest,
    "Cortex.Blueprint.Analysis.V3Confidence",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisV3ConfidenceTest::RunTest(const FString& Parameters)
{
    UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
        AActor::StaticClass(),
        GetTransientPackage(),
        FName(TEXT("BP_V3ConfidenceTest")),
        BPTYPE_Normal,
        UBlueprint::StaticClass(),
        UBlueprintGeneratedClass::StaticClass());
    TestNotNull(TEXT("Test Blueprint created"), TestBP);
    if (!TestBP) { return false; }

    FKismetEditorUtilities::CompileBlueprint(TestBP);

    FCortexBPCommandHandler Handler;
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("asset_path"), TestBP->GetPathName());
    FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
    TestTrue(TEXT("Analysis succeeded"), Result.bSuccess);

    const TSharedPtr<FJsonObject>* Metrics;
    TestTrue(TEXT("Has metrics"), Result.Data->TryGetObjectField(TEXT("complexity_metrics"), Metrics));
    if (Metrics)
    {
        TestTrue(TEXT("Has macro_instance_count"), (*Metrics)->HasField(TEXT("macro_instance_count")));
        TestTrue(TEXT("Has parent_is_blueprint"), (*Metrics)->HasField(TEXT("parent_is_blueprint")));
        TestTrue(TEXT("Has unsupported_node_count"), (*Metrics)->HasField(TEXT("unsupported_node_count")));
        TestTrue(TEXT("Has user_defined_type_count"), (*Metrics)->HasField(TEXT("user_defined_type_count")));
        TestTrue(TEXT("Has interface_count"), (*Metrics)->HasField(TEXT("interface_count")));
    }

	CortexTest::Retire(TestBP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalysisV4TopLevelSchemaTest,
	"Cortex.Blueprint.Analysis.V4TopLevelSchema",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisV4TopLevelSchemaTest::RunTest(const FString& Parameters)
{
	UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(),
		GetTransientPackage(),
		FName(TEXT("BP_V4SchemaTest")),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass());
	TestNotNull(TEXT("Test BP created"), TestBP);
	if (!TestBP) { return false; }

	FKismetEditorUtilities::CompileBlueprint(TestBP);

	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TestBP->GetPathName());
	const FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
	TestTrue(TEXT("Analysis succeeded"), Result.bSuccess);
	if (!Result.bSuccess || !Result.Data.IsValid())
	{
		CortexTest::Retire(TestBP);
		return false;
	}

	TestTrue(TEXT("Has scs_components"), Result.Data->HasField(TEXT("scs_components")));
	TestTrue(TEXT("Has dynamic_components"), Result.Data->HasField(TEXT("dynamic_components")));
	TestTrue(TEXT("Has widgets"), Result.Data->HasField(TEXT("widgets")));
	TestTrue(TEXT("Has widget_animations"), Result.Data->HasField(TEXT("widget_animations")));
	TestTrue(TEXT("Has named_slots"), Result.Data->HasField(TEXT("named_slots")));
	TestTrue(TEXT("Has instanced_subobjects"), Result.Data->HasField(TEXT("instanced_subobjects")));
	TestTrue(TEXT("Has entity_summary"), Result.Data->HasField(TEXT("entity_summary")));
	TestTrue(TEXT("Has referenced_user_types"), Result.Data->HasField(TEXT("referenced_user_types")));
	TestTrue(TEXT("Has cdo_overrides"), Result.Data->HasField(TEXT("cdo_overrides")));
	TestFalse(TEXT("Legacy components field removed"), Result.Data->HasField(TEXT("components")));
	TestTrue(TEXT("Has widget_bindings"), Result.Data->HasField(TEXT("widget_bindings")));
	TestTrue(TEXT("Has widget_dependencies"), Result.Data->HasField(TEXT("widget_dependencies")));

	const TSharedPtr<FJsonObject>* Metrics = nullptr;
	TestTrue(TEXT("Has complexity_metrics"),
		Result.Data->TryGetObjectField(TEXT("complexity_metrics"), Metrics));
	if (Metrics && Metrics->IsValid())
	{
		TestTrue(TEXT("Has graph_logic_node_count"), (*Metrics)->HasField(TEXT("graph_logic_node_count")));
	}

	CortexTest::Retire(TestBP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalysisV4BoundDelegatesOnlyTest,
	"Cortex.Blueprint.Analysis.V4BoundDelegatesOnly",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisV4BoundDelegatesOnlyTest::RunTest(const FString& Parameters)
{
	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TEXT("/Game/Blueprints/BP_ComplexActor"));
	const FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
	if (!Result.bSuccess)
	{
		AddInfo(TEXT("BP_ComplexActor missing; skip content-dependent assertions"));
		return true;
	}

	const TArray<TSharedPtr<FJsonValue>>* Scs = nullptr;
	if (Result.Data->TryGetArrayField(TEXT("scs_components"), Scs) && Scs && Scs->Num() > 0)
	{
		const TSharedPtr<FJsonObject> First = (*Scs)[0]->AsObject();
		TestTrue(TEXT("scs component has bound_events_in_graph"), First->HasField(TEXT("bound_events_in_graph")));
		if (First->HasField(TEXT("delegates")) && First->HasField(TEXT("bound_events_in_graph")))
		{
			const TArray<TSharedPtr<FJsonValue>>& Delegates = First->GetArrayField(TEXT("delegates"));
			const TArray<TSharedPtr<FJsonValue>>& Bound = First->GetArrayField(TEXT("bound_events_in_graph"));
			TestTrue(TEXT("delegate list should not exceed bound event list"), Delegates.Num() <= Bound.Num());
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalysisV4SupplementalSectionsTest,
	"Cortex.Blueprint.Analysis.V4SupplementalSections",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisV4SupplementalSectionsTest::RunTest(const FString& Parameters)
{
	UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(),
		GetTransientPackage(),
		FName(TEXT("BP_V4Supplemental")),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass());
	if (!TestBP) { return false; }

	UEdGraph* FuncGraph = FBlueprintEditorUtils::CreateNewGraph(
		TestBP, FName(TEXT("V4SupplementalFunction")), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	FBlueprintEditorUtils::AddFunctionGraph<UClass>(TestBP, FuncGraph, true, static_cast<UClass*>(nullptr));

	FEdGraphPinType LocalVarType;
	LocalVarType.PinCategory = UEdGraphSchema_K2::PC_Int;
	const bool bAddedLocal = FBlueprintEditorUtils::AddLocalVariable(
		TestBP, FuncGraph, FName(TEXT("LocalCounter")), LocalVarType, TEXT("3"));
	TestTrue(TEXT("Local variable added"), bAddedLocal);

	FKismetEditorUtilities::CompileBlueprint(TestBP);

	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TestBP->GetPathName());
	const FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
	TestTrue(TEXT("Analysis succeeded"), Result.bSuccess);
	if (!Result.bSuccess || !Result.Data.IsValid())
	{
		CortexTest::Retire(TestBP);
		return false;
	}

	TestTrue(TEXT("Has referenced_user_types"), Result.Data->HasField(TEXT("referenced_user_types")));
	TestTrue(TEXT("Has cdo_overrides"), Result.Data->HasField(TEXT("cdo_overrides")));
	TestTrue(TEXT("Has instanced_subobjects"), Result.Data->HasField(TEXT("instanced_subobjects")));

	const TArray<TSharedPtr<FJsonValue>>* Functions = nullptr;
	if (Result.Data->TryGetArrayField(TEXT("functions"), Functions) && Functions && Functions->Num() > 0)
	{
		bool bFoundTargetFunction = false;
		for (const TSharedPtr<FJsonValue>& FunctionValue : *Functions)
		{
			const TSharedPtr<FJsonObject> Fn = FunctionValue->AsObject();
			if (!Fn.IsValid())
			{
				continue;
			}

			FString FunctionName;
			Fn->TryGetStringField(TEXT("name"), FunctionName);
			if (FunctionName != TEXT("V4SupplementalFunction"))
			{
				continue;
			}

			bFoundTargetFunction = true;
			TestTrue(TEXT("Function has access"), Fn->HasField(TEXT("access")));
			TestTrue(TEXT("Function has local_variables"), Fn->HasField(TEXT("local_variables")));

			const TArray<TSharedPtr<FJsonValue>>& LocalVariables = Fn->GetArrayField(TEXT("local_variables"));
			TestTrue(TEXT("Function local_variables should contain added local"), LocalVariables.Num() >= 1);
			break;
		}
		TestTrue(TEXT("Found supplemental function"), bFoundTargetFunction);
	}

	CortexTest::Retire(TestBP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalysisWidgetTypeDetectionTest,
	"Cortex.Blueprint.Analysis.V4WidgetTypeDetection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisWidgetTypeDetectionTest::RunTest(const FString& Parameters)
{
	UClass* UserWidgetClass = FindObject<UClass>(nullptr, TEXT("/Script/UMG.UserWidget"));
	UClass* WidgetBlueprintClass = FindObject<UClass>(nullptr, TEXT("/Script/UMGEditor.WidgetBlueprint"));
	if (!UserWidgetClass || !WidgetBlueprintClass)
	{
		AddInfo(TEXT("UMG module not available - skipping Widget type detection test"));
		return true;
	}

	UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
		UserWidgetClass,
		GetTransientPackage(),
		FName(TEXT("WBP_V4TypeTest")),
		BPTYPE_Normal,
		WidgetBlueprintClass,
		UBlueprintGeneratedClass::StaticClass());
	TestNotNull(TEXT("Widget Blueprint created"), TestBP);
	if (!TestBP) { return false; }

	FKismetEditorUtilities::CompileBlueprint(TestBP);

	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TestBP->GetPathName());
	FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
	TestTrue(TEXT("Analysis should succeed"), Result.bSuccess);

	if (Result.Data.IsValid())
	{
		FString Type;
		Result.Data->TryGetStringField(TEXT("type"), Type);
		TestEqual(TEXT("Type should be Widget"), Type, TEXT("Widget"));
		TestTrue(TEXT("widgets should exist"), Result.Data->HasField(TEXT("widgets")));
		TestTrue(TEXT("widget_animations should exist"), Result.Data->HasField(TEXT("widget_animations")));
		TestTrue(TEXT("named_slots should exist"), Result.Data->HasField(TEXT("named_slots")));
		TestTrue(TEXT("widget_bindings should exist"), Result.Data->HasField(TEXT("widget_bindings")));
		TestTrue(TEXT("widget_dependencies should exist"), Result.Data->HasField(TEXT("widget_dependencies")));
	}

	CortexTest::Retire(TestBP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalysisV4WidgetEntitiesTest,
	"Cortex.Blueprint.Analysis.V4WidgetEntities",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisV4WidgetEntitiesTest::RunTest(const FString& Parameters)
{
	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TEXT("/Game/UI/WBP_Inventory"));
	const FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
	if (!Result.bSuccess)
	{
		AddInfo(TEXT("WBP_Inventory missing; skip content-dependent assertions"));
		return true;
	}

	FString Type;
	Result.Data->TryGetStringField(TEXT("type"), Type);
	TestEqual(TEXT("type is Widget"), Type, TEXT("Widget"));

	const TArray<TSharedPtr<FJsonValue>>* Widgets = nullptr;
	const TArray<TSharedPtr<FJsonValue>>* NamedSlots = nullptr;
	TestTrue(TEXT("Has widgets"), Result.Data->TryGetArrayField(TEXT("widgets"), Widgets));
	TestTrue(TEXT("Has named_slots"), Result.Data->TryGetArrayField(TEXT("named_slots"), NamedSlots));

	if (Widgets)
	{
		for (const TSharedPtr<FJsonValue>& WidgetVal : *Widgets)
		{
			const TSharedPtr<FJsonObject> WidgetObj = WidgetVal->AsObject();
			if (!WidgetObj.IsValid()) { continue; }
			const bool bIsVariable = WidgetObj->GetBoolField(TEXT("is_variable"));
			const int32 BoundCount = WidgetObj->GetArrayField(TEXT("bound_events_in_graph")).Num();
			TestTrue(TEXT("Widget passes filter"), bIsVariable || BoundCount > 0);
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalysisV4WidgetMetadataTest,
	"Cortex.Blueprint.Analysis.V4WidgetMetadata",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisV4WidgetMetadataTest::RunTest(const FString& Parameters)
{
	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TEXT("/Game/UI/WBP_Inventory"));
	const FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
	if (!Result.bSuccess)
	{
		AddInfo(TEXT("WBP_Inventory missing; skip content-dependent assertions"));
		return true;
	}

	TestTrue(TEXT("Has widget_animations"), Result.Data->HasField(TEXT("widget_animations")));
	TestTrue(TEXT("Has widget_bindings"), Result.Data->HasField(TEXT("widget_bindings")));
	TestTrue(TEXT("Has widget_dependencies"), Result.Data->HasField(TEXT("widget_dependencies")));

	const TArray<TSharedPtr<FJsonValue>>* Widgets = nullptr;
	if (Result.Data->TryGetArrayField(TEXT("widgets"), Widgets) && Widgets)
	{
		for (const TSharedPtr<FJsonValue>& WidgetVal : *Widgets)
		{
			const TSharedPtr<FJsonObject> WidgetObj = WidgetVal->AsObject();
			if (!WidgetObj.IsValid()) { continue; }
			if (WidgetObj->HasField(TEXT("list_view_type")))
			{
				TestTrue(TEXT("ListView has entry_widget_class"), WidgetObj->HasField(TEXT("entry_widget_class")));
			}
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalysisV4EntitySummaryTest,
	"Cortex.Blueprint.Analysis.V4EntitySummary",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisV4EntitySummaryTest::RunTest(const FString& Parameters)
{
	UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(),
		GetTransientPackage(),
		FName(TEXT("BP_V4EntitySummary")),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass());
	if (!TestBP) { return false; }

	FKismetEditorUtilities::CompileBlueprint(TestBP);

	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TestBP->GetPathName());
	const FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
	TestTrue(TEXT("Analysis succeeded"), Result.bSuccess);
	if (!Result.bSuccess || !Result.Data.IsValid())
	{
		CortexTest::Retire(TestBP);
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* Summary = nullptr;
	TestTrue(TEXT("entity_summary exists"), Result.Data->TryGetArrayField(TEXT("entity_summary"), Summary));
	if (Summary && Summary->Num() > 0)
	{
		const TSharedPtr<FJsonObject> Entry = (*Summary)[0]->AsObject();
		TestTrue(TEXT("Summary has name"), Entry->HasField(TEXT("name")));
		TestTrue(TEXT("Summary has entity_type"), Entry->HasField(TEXT("entity_type")));
	}

	const TSharedPtr<FJsonObject>* Metrics = nullptr;
	TestTrue(TEXT("metrics exists"), Result.Data->TryGetObjectField(TEXT("complexity_metrics"), Metrics));
	if (Metrics && Metrics->IsValid())
	{
		double LogicCount = -1;
		TestTrue(TEXT("graph_logic_node_count numeric"), (*Metrics)->TryGetNumberField(TEXT("graph_logic_node_count"), LogicCount));
		TestTrue(TEXT("graph_logic_node_count non-negative"), LogicCount >= 0);
	}

	CortexTest::Retire(TestBP);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalysisPerGraphElementsTest,
	"Cortex.Blueprint.Analysis.PerGraphElements",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisPerGraphElementsTest::RunTest(const FString& Parameters)
{
	UBlueprint* TestBP = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(),
		GetTransientPackage(),
		FName(TEXT("BP_PerGraphElementsTest")),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass());
	TestNotNull(TEXT("Test Blueprint created"), TestBP);
	if (!TestBP)
	{
		return false;
	}

	FEdGraphPinType FloatType;
	FloatType.PinCategory = UEdGraphSchema_K2::PC_Float;
	const bool bVariableAdded = FBlueprintEditorUtils::AddMemberVariable(TestBP, TEXT("Health"), FloatType);
	TestTrue(TEXT("Health variable added"), bVariableAdded);

	UEdGraph* EventGraph = TestBP->UbergraphPages.Num() > 0 ? TestBP->UbergraphPages[0] : nullptr;
	TestNotNull(TEXT("Event graph exists"), EventGraph);
	if (EventGraph)
	{
		UK2Node_VariableGet* VariableGet = NewObject<UK2Node_VariableGet>(EventGraph);
		VariableGet->VariableReference.SetSelfMember(TEXT("Health"));
		EventGraph->AddNode(VariableGet, true, false);
		VariableGet->AllocateDefaultPins();
	}

	FKismetEditorUtilities::CompileBlueprint(TestBP);

	FCortexBPCommandHandler Handler;
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), TestBP->GetPathName());
	const FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
	TestTrue(TEXT("Analysis succeeded"), Result.bSuccess);
	if (!Result.bSuccess || !Result.Data.IsValid())
	{
		CortexTest::Retire(TestBP);
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* PerGraphElements = nullptr;
	TestTrue(TEXT("Has per_graph_elements"),
		Result.Data->TryGetArrayField(TEXT("per_graph_elements"), PerGraphElements));

	bool bFoundHealthRead = false;
	if (PerGraphElements)
	{
		for (const TSharedPtr<FJsonValue>& EntryValue : *PerGraphElements)
		{
			const TSharedPtr<FJsonObject> Entry = EntryValue->AsObject();
			if (!Entry.IsValid())
			{
				continue;
			}

			FString Name;
			Entry->TryGetStringField(TEXT("name"), Name);
			if (Name != TEXT("EventGraph"))
			{
				continue;
			}

			const TArray<TSharedPtr<FJsonValue>> Reads = Entry->GetArrayField(TEXT("variables_read"));
			for (const TSharedPtr<FJsonValue>& ReadValue : Reads)
			{
				if (ReadValue->AsString() == TEXT("Health"))
				{
					bFoundHealthRead = true;
					break;
				}
			}
		}
	}
	TestTrue(TEXT("EventGraph variables_read contains Health"), bFoundHealthRead);

	CortexTest::Retire(TestBP);
	return true;
}

// Regression test for Issue 2: FBlueprintEditorUtils::PreloadMembers must be called before
// iterating BP->Timelines in AnalyzeForMigration. Without it, LoadObject only loads the outer
// Blueprint and inner UTimelineTemplate sub-objects remain unresident, making BP->Timelines
// appear empty even when timeline nodes exist on disk.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPAnalysisTimelinesPreloadMembersTest,
	"Cortex.Blueprint.Analysis.TimelinesPreloadMembers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPAnalysisTimelinesPreloadMembersTest::RunTest(const FString& Parameters)
{
	FCortexBPCommandHandler Handler;
	const FString UniqueSuffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString BlueprintName = FString::Printf(TEXT("BP_TimelinePreload_%s"), *UniqueSuffix);
	const FString TestPath = FString::Printf(TEXT("/Game/Temp/CortexBPTest_TimelinePreload_%s"), *UniqueSuffix);
	const FString TestBPPath = FString::Printf(TEXT("%s/%s"), *TestPath, *BlueprintName);

	// Step 1: Create a Blueprint at a real /Game/ path (saved to disk by the create command).
	{
		TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
		CreateParams->SetStringField(TEXT("name"), BlueprintName);
		CreateParams->SetStringField(TEXT("path"), TestPath);
		CreateParams->SetStringField(TEXT("type"), TEXT("Actor"));
		const FCortexCommandResult CreateResult = Handler.Execute(TEXT("create"), CreateParams);
		if (!CreateResult.bSuccess)
		{
			AddError(TEXT("create command failed — cannot proceed"));
			return false;
		}
	}

	// Step 2: Add a Timeline via configure_timeline (modifies in-memory BP, compiles but does not save).
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);
		Params->SetStringField(TEXT("timeline_name"), TEXT("TestTimeline"));
		Params->SetNumberField(TEXT("length"), 1.0);
		Params->SetBoolField(TEXT("loop"), false);

		TArray<TSharedPtr<FJsonValue>> TracksArray;
		TSharedPtr<FJsonObject> Track = MakeShared<FJsonObject>();
		Track->SetStringField(TEXT("type"), TEXT("float"));
		Track->SetStringField(TEXT("name"), TEXT("Alpha"));
		TArray<TSharedPtr<FJsonValue>> Keys;
		auto MakeKey = [](float Time, float Value) -> TSharedPtr<FJsonValue>
		{
			TSharedPtr<FJsonObject> K = MakeShared<FJsonObject>();
			K->SetNumberField(TEXT("time"), Time);
			K->SetNumberField(TEXT("value"), Value);
			return MakeShared<FJsonValueObject>(K);
		};
		Keys.Add(MakeKey(0.0f, 0.0f));
		Keys.Add(MakeKey(1.0f, 1.0f));
		Track->SetArrayField(TEXT("keys"), Keys);
		TracksArray.Add(MakeShared<FJsonValueObject>(Track));
		Params->SetArrayField(TEXT("tracks"), TracksArray);

		const FCortexCommandResult TimelineResult = Handler.Execute(TEXT("configure_timeline"), Params);
		if (!TimelineResult.bSuccess)
		{
			AddError(TEXT("configure_timeline failed — cannot proceed"));
			// Clean up the created asset
			if (UObject* Obj = FindObject<UBlueprint>(nullptr, *TestBPPath))
			{
				CortexTest::Retire(Obj->GetOutermost());
			}
			return false;
		}
	}

	// Step 3: Save the package to disk so the timeline is persisted as a sub-object.
	{
		const FString PkgName = FPackageName::ObjectPathToPackageName(TestBPPath);
		UPackage* Pkg = FindPackage(nullptr, *PkgName);
		if (!Pkg)
		{
			AddError(TEXT("Package not found after configure_timeline"));
			return false;
		}

		FString PackageFilename;
		if (!FPackageName::TryConvertLongPackageNameToFilename(PkgName, PackageFilename, FPackageName::GetAssetPackageExtension()))
		{
			AddError(TEXT("Failed to resolve package filename for save"));
			CortexTest::Retire(Pkg);
			return false;
		}

		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		UBlueprint* BP = FindObject<UBlueprint>(nullptr, *TestBPPath);
		if (!UPackage::SavePackage(Pkg, BP, *PackageFilename, SaveArgs))
		{
			AddError(TEXT("SavePackage failed"));
			CortexTest::Retire(Pkg);
			return false;
		}
	}

	// Step 4: Flush the package from memory so AnalyzeForMigration is forced through LoadObject.
	// This is the critical step — without PreloadMembers, BP->Timelines will be empty after reload.
	{
		const FString PkgName = FPackageName::ObjectPathToPackageName(TestBPPath);
		UPackage* Pkg = FindPackage(nullptr, *PkgName);
		if (Pkg)
		{
			ResetLoaders(Pkg);
			CortexTest::Retire(Pkg);
		}
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	}

	// Step 5: analyze_for_migration now calls LoadObject (in-memory check misses since we purged).
	// Without PreloadMembers, BP->Timelines is empty → timelines array count == 0 → test fails.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TestBPPath);
		const FCortexCommandResult Result = Handler.Execute(TEXT("analyze_for_migration"), Params);
		TestTrue(TEXT("analyze_for_migration should succeed after reload"), Result.bSuccess);

		if (!Result.Data.IsValid())
		{
			AddError(TEXT("Result data is null"));
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* TimelinesArray = nullptr;
		TestTrue(TEXT("timelines field should exist"),
			Result.Data->TryGetArrayField(TEXT("timelines"), TimelinesArray));

		// This is the regression assertion: without PreloadMembers, the timeline sub-object is
		// not loaded and BP->Timelines is empty, making this count 0 instead of 1.
		if (TimelinesArray)
		{
			TestEqual(TEXT("timelines should contain exactly 1 entry (requires PreloadMembers)"),
				TimelinesArray->Num(), 1);
		}
	}

	// Cleanup
	{
		const FString PkgName = FPackageName::ObjectPathToPackageName(TestBPPath);
		if (FindPackage(nullptr, *PkgName) || FPackageName::DoesPackageExist(PkgName))
		{
			if (UObject* Obj = FindObject<UBlueprint>(nullptr, *TestBPPath))
			{
				CortexTest::Retire(Obj->GetOutermost());
			}

			// Delete the on-disk file to avoid polluting Content/Temp between runs
			FString PackageFilename;
			if (FPackageName::TryConvertLongPackageNameToFilename(
				PkgName, PackageFilename, FPackageName::GetAssetPackageExtension()))
			{
				IFileManager::Get().Delete(*PackageFilename);
			}
		}
	}

	return true;
}
