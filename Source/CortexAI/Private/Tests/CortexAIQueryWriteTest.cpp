#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "AIGraph.h"
#include "DataProviders/AIDataProvider_QueryParams.h"
#include "EdGraph/EdGraph.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "EnvironmentQuery/Contexts/EnvQueryContext_BlueprintBase.h"
#include "EnvironmentQuery/Contexts/EnvQueryContext_Item.h"
#include "EnvironmentQuery/EnvQuery.h"
#include "EnvironmentQuery/EnvQueryOption.h"
#include "EnvironmentQuery/Generators/EnvQueryGenerator_ActorsOfClass.h"
#include "EnvironmentQuery/Generators/EnvQueryGenerator_Composite.h"
#include "EnvironmentQuery/Generators/EnvQueryGenerator_OnCircle.h"
#include "EnvironmentQuery/Generators/EnvQueryGenerator_SimpleGrid.h"
#include "EnvironmentQuery/Items/EnvQueryItemType_Actor.h"
#include "EnvironmentQuery/Tests/EnvQueryTest_Distance.h"
#include "EnvironmentQuery/Tests/EnvQueryTest_Pathfinding.h"
#include "EnvironmentQuery/Tests/EnvQueryTest_Trace.h"
#include "GameFramework/Controller.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "Tests/CortexAITestUtils.h"

namespace CortexAIQueryWriteTests
{
	using namespace CortexAITest;

	const TCHAR* ItemContext = TEXT("/Script/AIModule.EnvQueryContext_Item");

	TSharedPtr<FJsonObject> Json(const TCHAR* Text)
	{
		TSharedPtr<FJsonObject> Result;
		FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Result);
		check(Result.IsValid());
		return Result;
	}

	TSharedPtr<FJsonObject> Read(FFixture& Fixture, const FString& Path)
	{
		return Fixture.Run(TEXT("get_query"), AssetParams(Path)).Data;
	}

	/** Everything get_query says about the options, including ids. */
	FString OptionsText(FFixture& Fixture, const FString& Path)
	{
		FString Text;
		const TSharedPtr<FJsonObject> Data = Read(Fixture, Path);
		const TArray<TSharedPtr<FJsonValue>>* Options = nullptr;
		if (Data.IsValid() && Data->TryGetArrayField(TEXT("options"), Options))
		{
			FJsonSerializer::Serialize(*Options, TJsonWriterFactory<>::Create(&Text));
		}
		return Text;
	}

	double Hash(FFixture& Fixture, const UEnvQuery* Query)
	{
		const TSharedPtr<FJsonObject> Fingerprint = Fixture.Fingerprint(Query);
		return Fingerprint.IsValid() ? Fingerprint->GetNumberField(TEXT("content_hash")) : 0.0;
	}

	/** Runs a write with the current fingerprint. Extra holds the command's own params as JSON. */
	FCortexCommandResult Write(FFixture& Fixture, const UEnvQuery* Query, const TCHAR* Command, const FString& Extra)
	{
		TSharedPtr<FJsonObject> Params = Fixture.WriteParams(Query);
		Params->Values.Append(Json(*Extra)->Values);
		return Fixture.Run(Command, Params);
	}

	FString Apply(
		FAutomationTestBase& Test, FFixture& Fixture, const UEnvQuery* Query, const TCHAR* Command, const FString& Extra)
	{
		const FCortexCommandResult Result = Write(Fixture, Query, Command, Extra);
		Test.TestTrue(FString::Printf(TEXT("%s %s: %s"), Command, *Extra, *Result.ErrorMessage), Result.bSuccess);
		return String(Result.Data, TEXT("node_id"));
	}

	bool PluginLoaded(FAutomationTestBase& Test)
	{
		if (FindObject<UClass>(nullptr, TEXT("/Script/EnvironmentQueryEditor.EnvironmentQueryGraph")))
		{
			return true;
		}
		Test.AddInfo(TEXT("EnvironmentQueryEditor plugin is not loaded; skipped"));
		return false;
	}

	/** Test classes of an option in runtime order. */
	FString TestNames(const UEnvQueryOption* Option)
	{
		TArray<FString> Names;
		for (const UEnvQueryTest* Test : Option->Tests)
		{
			Names.Add(GetNameSafe(Test ? Test->GetClass() : nullptr));
		}
		return FString::Join(Names, TEXT(","));
	}

	FString GeneratorNames(const UEnvQuery* Query)
	{
		TArray<FString> Names;
		for (const UEnvQueryOption* Option : Query->GetOptions())
		{
			Names.Add(GetNameSafe(Option && Option->Generator ? Option->Generator->GetClass() : nullptr));
		}
		return FString::Join(Names, TEXT(","));
	}

	UBlueprint* NewContextBlueprint(FFixture& Fixture)
	{
		const FString PackageName = Fixture.Root / TEXT("EQC_Cover");
		UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
			UEnvQueryContext_BlueprintBase::StaticClass(), CreatePackage(*PackageName), TEXT("EQC_Cover"),
			BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		Fixture.Track(Blueprint);
		FFixture::Save(Blueprint);
		return Blueprint;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAIQueryAuthorTest,
	"Cortex.AI.Query.AuthorFromEmpty",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAIQueryAuthorTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAIQueryWriteTests;
	if (!PluginLoaded(*this))
	{
		return true;
	}
	FFixture Fixture;
	UEnvQuery* Query = Fixture.NewAsset<UEnvQuery>(TEXT("EQS_Author"));
	const FString Path = Query->GetPathName();
	const UBlueprint* Cover = NewContextBlueprint(Fixture);
	TestFalse(TEXT("fresh query has no graph"), Bool(Read(Fixture, Path), TEXT("has_graph")));

	// The preview supplies the fingerprint of the first write and leaves the asset alone.
	TSharedPtr<FJsonObject> First = AssetParams(Path);
	First->Values.Append(Json(TEXT(R"({"class": "EnvQueryGenerator_SimpleGrid",
		"properties": {"GridSize": 800, "SpaceBetween": {"DefaultValue": 50}}})"))->Values);
	First->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Preview = Fixture.Run(TEXT("add_option"), First);
	TestTrue(TEXT("preview: ") + Preview.ErrorMessage, Preview.bSuccess && Bool(Preview.Data, TEXT("dry_run")));
	TestTrue(TEXT("preview creates nothing"), Query->EdGraph == nullptr && Query->GetOptions().IsEmpty());
	First->RemoveField(TEXT("dry_run"));
	First->SetObjectField(TEXT("expected_fingerprint"), Object(Preview.Data, TEXT("fingerprint")));
	const FCortexCommandResult Added = Fixture.Run(TEXT("add_option"), First);
	if (!TestTrue(TEXT("add_option: ") + Added.ErrorMessage, Added.bSuccess))
	{
		return true;
	}
	const FString Grid = String(Added.Data, TEXT("node_id"));
	TestEqual(TEXT("echoed option"), String(Object(Object(Added.Data, TEXT("node")), TEXT("generator")), TEXT("class")),
		TEXT("EnvQueryGenerator_SimpleGrid"));
	TestFalse(TEXT("not saved by default"), Bool(Added.Data, TEXT("saved")));

	const FString Circle = Apply(*this, Fixture, Query, TEXT("add_option"),
		TEXT(R"({"class": "/Script/AIModule.EnvQueryGenerator_OnCircle", "index": 0, "properties": {"ArcAngle": 90}})"));
	Apply(*this, Fixture, Query, TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_CurrentLocation", "index": 1})"));
	TestEqual(TEXT("option order"), GeneratorNames(Query),
		TEXT("EnvQueryGenerator_OnCircle,EnvQueryGenerator_CurrentLocation,EnvQueryGenerator_SimpleGrid"));

	const FString Distance = Apply(*this, Fixture, Query, TEXT("add_test"), FString::Printf(
		TEXT(R"({"option": "%s", "class": "EnvQueryTest_Distance", "properties": {"TestPurpose": "Filter",
			"FilterType": "Maximum", "FloatValueMax": 1500, "ScoringFactor": 2.5, "DistanceTo": "%s"}})"),
		*Grid, *Cover->GetOutermost()->GetName()));
	const FString Trace = Apply(*this, Fixture, Query, TEXT("add_test"), FString::Printf(
		TEXT(R"({"option": "%s", "class": "EnvQueryTest_Trace", "index": 0, "properties": {"Context": "EnvQueryContext_Item",
			"TraceData": {"TraceChannel": "TraceTypeQuery2"}}})"), *Grid));
	// TestMode turns the pathfinding test from bool to float, which is what makes the other two legal.
	Apply(*this, Fixture, Query, TEXT("add_test"), FString::Printf(
		TEXT(R"({"option": "%s", "class": "EnvQueryTest_Pathfinding",
			"properties": {"FilterType": "Minimum", "ScoringEquation": "Square", "TestMode": "PathLength"}})"), *Grid));

	if (!TestEqual(TEXT("three runtime options"), Query->GetOptions().Num(), 3))
	{
		return true;
	}
	const UEnvQueryOption* GridOption = Query->GetOptions()[2];
	TestEqual(TEXT("test order"), TestNames(GridOption),
		TEXT("EnvQueryTest_Trace,EnvQueryTest_Distance,EnvQueryTest_Pathfinding"));
	const UEnvQueryGenerator_SimpleGrid* GridNode = Cast<UEnvQueryGenerator_SimpleGrid>(GridOption->Generator);
	TestTrue(TEXT("grid values"), GridNode && GridNode->GridSize.DefaultValue == 800.0f && GridNode->SpaceBetween.DefaultValue == 50.0f);
	const UEnvQueryGenerator_OnCircle* CircleNode = Cast<UEnvQueryGenerator_OnCircle>(Query->GetOptions()[0]->Generator);
	TestTrue(TEXT("generator derives its arc flag"), CircleNode && CircleNode->bDefineArc);
	if (GridOption->Tests.Num() == 3)
	{
		const UEnvQueryTest_Distance* DistanceTest = CastChecked<UEnvQueryTest_Distance>(GridOption->Tests[1]);
		TestTrue(TEXT("Blueprint context"), DistanceTest->DistanceTo.Get() == Cover->GeneratedClass);
		TestTrue(TEXT("filter"), DistanceTest->TestPurpose == EEnvTestPurpose::Filter
			&& DistanceTest->FilterType == EEnvTestFilterType::Maximum && DistanceTest->FloatValueMax.DefaultValue == 1500.0f);
		TestTrue(TEXT("native context"), CastChecked<UEnvQueryTest_Trace>(GridOption->Tests[0])->Context.Get()
			== UEnvQueryContext_Item::StaticClass());
		TestTrue(TEXT("mode-dependent values"), GridOption->Tests[2]->GetWorkOnFloatValues()
			&& GridOption->Tests[2]->ScoringEquation == EEnvTestScoreEquation::Square);
	}

	// Binding a value to a named query parameter, then saving.
	Apply(*this, Fixture, Query, TEXT("set_query_node_properties"), FString::Printf(
		TEXT(R"({"node": "%s", "properties": {"FloatValueMax": {"DefaultValue": 900, "DataField": "FloatValue",
			"DataBinding": {"_class": "AIDataProvider_QueryParams", "properties": {"ParamName": "MaxRange"}}}}})"), *Distance));
	const FCortexCommandResult Saved = Write(Fixture, Query, TEXT("set_query_node_properties"), FString::Printf(
		TEXT(R"({"node": "%s", "save": true, "properties": {"GenerateAround": "%s", "OptionName": "Cover"}})"),
		*Grid, *Cover->GeneratedClass->GetPathName()));
	TestTrue(TEXT("saved: ") + Saved.ErrorMessage, Saved.bSuccess && Bool(Saved.Data, TEXT("saved")));

	const TArray<TSharedPtr<FJsonObject>> Options = Objects(Read(Fixture, Path), TEXT("options"));
	if (TestEqual(TEXT("three options read back"), Options.Num(), 3))
	{
		TestEqual(TEXT("circle id"), String(Options[0], TEXT("node_id")), Circle);
		TestEqual(TEXT("grid id"), String(Options[2], TEXT("node_id")), Grid);
		TestEqual(TEXT("option index"), Int(Options[2], TEXT("index")), 2);
		const TArray<TSharedPtr<FJsonObject>> Tests = Objects(Options[2], TEXT("tests"));
		TestTrue(TEXT("test ids and positions"), Tests.Num() == 3
			&& String(Tests[0], TEXT("node_id")) == Trace && Int(Tests[0], TEXT("index")) == 0
			&& String(Tests[1], TEXT("node_id")) == Distance && Int(Tests[1], TEXT("index")) == 1);

		// Whatever get_query reports must be accepted back.
		for (const TSharedPtr<FJsonObject>& Entry : { Options[0], Options[2], Tests[1], Tests[2] })
		{
			TSharedPtr<FJsonObject> Params = Fixture.WriteParams(Query);
			Params->SetStringField(TEXT("node"), String(Entry, TEXT("node_id")));
			const TSharedPtr<FJsonObject> Generator = Object(Entry, TEXT("generator"));
			Params->SetObjectField(TEXT("properties"), Object(Generator ? Generator : Entry, TEXT("properties")));
			Params->SetBoolField(TEXT("dry_run"), true);
			const FCortexCommandResult RoundTrip = Fixture.Run(TEXT("set_query_node_properties"), Params);
			TestTrue(TEXT("read properties are writable: ") + RoundTrip.ErrorMessage, RoundTrip.bSuccess);
		}
	}

	FString Before = OptionsText(Fixture, Path);
	double HashBefore = Hash(Fixture, Query);
	if (!TestTrue(TEXT("unloaded"), FFixture::Unload({ Query->GetOutermost()->GetName() })))
	{
		return true;
	}
	UEnvQuery* Reloaded = LoadObject<UEnvQuery>(nullptr, *Path);
	if (!TestNotNull(TEXT("reloaded"), Reloaded))
	{
		return true;
	}
	TestEqual(TEXT("options survive reload"), OptionsText(Fixture, Path), Before);
	TestEqual(TEXT("content hash survives reload"), Hash(Fixture, Reloaded), HashBefore);
	const UEnvQueryOption* ReloadedGrid = Reloaded->GetOptions().Num() == 3 ? Reloaded->GetOptions()[2] : nullptr;
	const UAIDataProvider_QueryParams* Binding = ReloadedGrid && ReloadedGrid->Tests.Num() == 3
		? Cast<UAIDataProvider_QueryParams>(ReloadedGrid->Tests[1]->FloatValueMax.DataBinding) : nullptr;
	TestTrue(TEXT("binding survives reload"), Binding && Binding->ParamName == TEXT("MaxRange"));

	// A loaded node takes its trace channel from a second, serialized copy on the next load.
	auto TraceChannel = [](const UEnvQuery* From)
	{
		const UEnvQueryTest_Trace* Test = Cast<UEnvQueryTest_Trace>(From->GetOptions()[2]->Tests[0]);
		return static_cast<int32>(Test ? Test->TraceData.TraceChannel.GetValue() : TraceTypeQuery_MAX);
	};
	TestEqual(TEXT("trace channel survives reload"), TraceChannel(Reloaded), static_cast<int32>(TraceTypeQuery2));
	Apply(*this, Fixture, Reloaded, TEXT("set_query_node_properties"), FString::Printf(
		TEXT(R"({"node": "%s", "save": true, "properties": {"TraceData": {"TraceChannel": "TraceTypeQuery1"}}})"), *Trace));
	Before = OptionsText(Fixture, Path);
	HashBefore = Hash(Fixture, Reloaded);
	TestTrue(TEXT("unloaded again"), FFixture::Unload({ Reloaded->GetOutermost()->GetName() }));
	Reloaded = LoadObject<UEnvQuery>(nullptr, *Path);
	if (!TestNotNull(TEXT("reloaded again"), Reloaded))
	{
		return true;
	}
	TestEqual(TEXT("changed trace channel survives reload"), TraceChannel(Reloaded), static_cast<int32>(TraceTypeQuery1));
	TestEqual(TEXT("content hash survives the second reload"), Hash(Fixture, Reloaded), HashBefore);

	UAssetEditorSubsystem* Editors = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
	if (TestTrue(TEXT("opens in the EQS editor"), Editors->OpenEditorForAsset(Reloaded)))
	{
		TestEqual(TEXT("the editor keeps options and tests"), OptionsText(Fixture, Path), Before);
		TestEqual(TEXT("opening changes nothing"), Hash(Fixture, Reloaded), HashBefore);
		TestEqual(TEXT("root and three options"), Reloaded->EdGraph->Nodes.Num(), 4);

		// Writes and undo under an open editor.
		Apply(*this, Fixture, Reloaded, TEXT("remove_test"), FString::Printf(TEXT(R"({"test": "%s"})"), *Trace));
		Apply(*this, Fixture, Reloaded, TEXT("remove_option"), FString::Printf(TEXT(R"({"option": "%s"})"), *Circle));
		TestTrue(TEXT("undo with the editor open"), GEditor->UndoTransaction() && GEditor->UndoTransaction());
		TestEqual(TEXT("undo restores the query"), OptionsText(Fixture, Path), Before);
		Editors->CloseAllEditorsForAsset(Reloaded);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAIQueryUndoTest,
	"Cortex.AI.Query.Undo",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAIQueryUndoTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAIQueryWriteTests;
	if (!PluginLoaded(*this))
	{
		return true;
	}
	FFixture Fixture;
	UEnvQuery* Query = Fixture.NewAsset<UEnvQuery>(TEXT("EQS_Undo"));
	const FString Path = Query->GetPathName();

	// Each write is one undo step that restores the exact previous content, and redo reapplies it.
	auto Step = [this, &Fixture, Query, &Path](const TCHAR* Command, const FString& Extra) -> FString
	{
		const double Before = Hash(Fixture, Query);
		const FString TextBefore = OptionsText(Fixture, Path);
		const FString Id = Apply(*this, Fixture, Query, Command, Extra);
		const double After = Hash(Fixture, Query);
		const FString TextAfter = OptionsText(Fixture, Path);
		TestNotEqual(FString::Printf(TEXT("%s changes the asset"), Command), After, Before);
		TestTrue(FString::Printf(TEXT("undo %s"), Command), GEditor->UndoTransaction());
		TestEqual(FString::Printf(TEXT("undo %s: options"), Command), OptionsText(Fixture, Path), TextBefore);
		TestEqual(FString::Printf(TEXT("undo %s: content"), Command), Hash(Fixture, Query), Before);
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		TestTrue(FString::Printf(TEXT("redo %s"), Command), GEditor->RedoTransaction());
		TestEqual(FString::Printf(TEXT("redo %s: options"), Command), OptionsText(Fixture, Path), TextAfter);
		TestEqual(FString::Printf(TEXT("redo %s: content"), Command), Hash(Fixture, Query), After);
		// The graph must agree with the restored options, or the next compile brings removed nodes back.
		CastChecked<UAIGraph>(Query->EdGraph)->UpdateAsset();
		TestEqual(FString::Printf(TEXT("redo %s: graph"), Command), OptionsText(Fixture, Path), TextAfter);
		return Id;
	};

	const FString Composite = Step(TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_Composite", "properties": {"Generators": [
		{"_class": "EnvQueryGenerator_OnCircle", "properties": {"ArcAngle": 90, "CircleCenter": "EnvQueryContext_Item"}},
		{"_class": "EnvQueryGenerator_SimpleGrid", "properties": {"GridSize": 700}}]}})"));
	const UEnvQueryGenerator_Composite* Generator = Query->GetOptions().Num() == 1
		? Cast<UEnvQueryGenerator_Composite>(Query->GetOptions()[0]->Generator) : nullptr;
	if (!TestTrue(TEXT("nested generators"), Generator && Generator->Generators.Num() == 2 && Generator->bHasMatchingItemType))
	{
		return true;
	}
	const UEnvQueryGenerator_OnCircle* Nested = Cast<UEnvQueryGenerator_OnCircle>(Generator->Generators[0]);
	TestTrue(TEXT("nested generator derives its state and is versioned"), Nested && Nested->bDefineArc
		&& Nested->VerNum == EnvQueryGeneratorVersion::Latest && Nested->CircleCenter.Get() == UEnvQueryContext_Item::StaticClass());

	const FString Distance = Step(TEXT("add_test"), FString::Printf(
		TEXT(R"({"option": "%s", "class": "EnvQueryTest_Distance", "properties": {"ScoringFactor": 4}})"), *Composite));
	Step(TEXT("add_test"), FString::Printf(TEXT(R"({"option": "%s", "class": "EnvQueryTest_Trace", "index": 0})"), *Composite));
	// Replaces instanced subobjects, which retires the old ones.
	Step(TEXT("set_query_node_properties"), FString::Printf(
		TEXT(R"({"node": "%s", "properties": {"Generators": [{"_class": "EnvQueryGenerator_Donut"}]}})"), *Composite));
	Step(TEXT("set_query_node_properties"), FString::Printf(
		TEXT(R"({"node": "%s", "properties": {"ScoringFactor": {"DataBinding": {"_class": "AIDataProvider_QueryParams",
			"properties": {"ParamName": "Weight"}}}}})"), *Distance));
	// A literal drops the binding.
	Step(TEXT("set_query_node_properties"), FString::Printf(
		TEXT(R"({"node": "%s", "properties": {"ScoringFactor": 1.5}})"), *Distance));
	TestTrue(TEXT("literal clears the binding"), Query->GetOptions()[0]->Tests.Num() == 2
		&& !Query->GetOptions()[0]->Tests[1]->ScoringFactor.IsDynamic()
		&& Query->GetOptions()[0]->Tests[1]->ScoringFactor.DefaultValue == 1.5f);
	Step(TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_SimpleGrid", "index": 0})"));
	Step(TEXT("remove_test"), FString::Printf(TEXT(R"({"test": "%s"})"), *Distance));
	Step(TEXT("remove_option"), FString::Printf(TEXT(R"({"option": "%s"})"), *Composite));
	TestEqual(TEXT("remaining option"), GeneratorNames(Query), TEXT("EnvQueryGenerator_SimpleGrid"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAIQueryNestedTest,
	"Cortex.AI.Query.NestedGenerators",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAIQueryNestedTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAIQueryWriteTests;
	if (!PluginLoaded(*this))
	{
		return true;
	}
	FFixture Fixture;
	UEnvQuery* Query = Fixture.NewAsset<UEnvQuery>(TEXT("EQS_Nested"));

	// The item type decides the memory layout of generated items, so it always is the leaf generator's own.
	const FString Composite = Apply(*this, Fixture, Query, TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_Composite",
		"properties": {"Generators": [{"_class": "EnvQueryGenerator_Composite", "properties": {"Generators": [
			{"_class": "EnvQueryGenerator_ActorsOfClass", "properties": {
				"SearchedActorClass": "/Script/Engine.Controller", "ItemType": "EnvQueryItemType_Point"}}]}}]}})"));
	const UEnvQueryGenerator_Composite* Outer = Query->GetOptions().Num() == 1
		? Cast<UEnvQueryGenerator_Composite>(Query->GetOptions()[0]->Generator) : nullptr;
	const UEnvQueryGenerator_Composite* Inner = Outer && Outer->Generators.Num() == 1
		? Cast<UEnvQueryGenerator_Composite>(Outer->Generators[0]) : nullptr;
	const UEnvQueryGenerator_ActorsOfClass* Leaf = Inner && Inner->Generators.Num() == 1
		? Cast<UEnvQueryGenerator_ActorsOfClass>(Inner->Generators[0]) : nullptr;
	if (!TestNotNull(TEXT("nested leaf"), Leaf))
	{
		return true;
	}
	const UClass* ActorItem = UEnvQueryItemType_Actor::StaticClass();
	TestTrue(TEXT("leaf keeps its item type"), Leaf->ItemType.Get() == ActorItem);
	TestTrue(TEXT("item type reaches both composites"), Inner->ItemType.Get() == ActorItem && Outer->ItemType.Get() == ActorItem);
	TestTrue(TEXT("abstract class where the property allows it"), Leaf->SearchedActorClass.Get() == AController::StaticClass());

	const FString Arc = Apply(*this, Fixture, Query, TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_Composite",
		"properties": {"Generators": [{"_class": "EnvQueryGenerator_OnCircle", "properties": {"ArcAngle": 90}}]}})"));
	const FString Before = OptionsText(Fixture, Query->GetPathName());
	const TArray<TSharedPtr<FJsonObject>> Options = Objects(Read(Fixture, Query->GetPathName()), TEXT("options"));
	for (int32 Index = 0; Index < Options.Num(); ++Index)
	{
		TSharedPtr<FJsonObject> Params = Fixture.WriteParams(Query);
		Params->SetStringField(TEXT("node"), Index == 0 ? Composite : Arc);
		Params->SetObjectField(TEXT("properties"), Object(Object(Options[Index], TEXT("generator")), TEXT("properties")));
		const FCortexCommandResult Result = Fixture.Run(TEXT("set_query_node_properties"), Params);
		TestTrue(TEXT("nested readback is writable: ") + Result.ErrorMessage, Result.bSuccess);
	}
	TestEqual(TEXT("writing the readback changes nothing"), OptionsText(Fixture, Query->GetPathName()), Before);

	// The details panel can leave an async child in a composite; compiling that asserts in the engine.
	auto SetAsync = [Query]()
	{
		UEnvQueryGenerator* Child = CastChecked<UEnvQueryGenerator_Composite>(Query->GetOptions()[1]->Generator)->Generators[0];
		FindFProperty<FBoolProperty>(Child->GetClass(), TEXT("bCanRunAsync"))->SetPropertyValue_InContainer(Child, true);
	};
	SetAsync();
	TestEqual(TEXT("unrelated option refused"), Write(Fixture, Query, TEXT("add_option"),
		TEXT(R"({"class": "EnvQueryGenerator_SimpleGrid"})")).ErrorCode, CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("unrelated property refused"), Write(Fixture, Query, TEXT("set_query_node_properties"),
		FString::Printf(TEXT(R"({"node": "%s", "properties": {"OptionName": "X"}})"), *Arc)).ErrorCode, CortexErrorCodes::InvalidOperation);
	Apply(*this, Fixture, Query, TEXT("set_query_node_properties"), FString::Printf(
		TEXT(R"({"node": "%s", "properties": {"Generators": [{"_class": "EnvQueryGenerator_Donut"}]}})"), *Arc));
	SetAsync();
	Apply(*this, Fixture, Query, TEXT("remove_option"), FString::Printf(TEXT(R"({"option": "%s"})"), *Arc));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAIQueryRefusalTest,
	"Cortex.AI.Query.GuardsAndRefusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAIQueryRefusalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAIQueryWriteTests;
	if (!PluginLoaded(*this))
	{
		return true;
	}
	FFixture Fixture;
	UEnvQuery* Query = Fixture.NewAsset<UEnvQuery>(TEXT("EQS_Guards"));
	const FString Option = Apply(*this, Fixture, Query, TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_SimpleGrid"})"));
	const FString Distance = Apply(*this, Fixture, Query, TEXT("add_test"),
		FString::Printf(TEXT(R"({"option": "%s", "class": "EnvQueryTest_Distance"})"), *Option));
	const FString Trace = Apply(*this, Fixture, Query, TEXT("add_test"),
		FString::Printf(TEXT(R"({"option": "%s", "class": "EnvQueryTest_Trace"})"), *Option));
	const FString Composite = Apply(*this, Fixture, Query, TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_Composite"})"));
	const double Baseline = Hash(Fixture, Query);

	const FString CompositePath = GetPathNameSafe(Query->GetOptions()[1]->Generator);
	const FString GridPath = GetPathNameSafe(Query->GetOptions()[0]->Generator);
	auto Fill = [&](FString Text)
	{
		return Text.Replace(TEXT("$SELF"), *CompositePath).Replace(TEXT("$OTHER"), *GridPath).Replace(TEXT("$OPTION"), *Option).Replace(TEXT("$DISTANCE"), *Distance)
			.Replace(TEXT("$TRACE"), *Trace).Replace(TEXT("$COMPOSITE"), *Composite);
	};
	struct FCase
	{
		const TCHAR* Command;
		const TCHAR* Extra;
		FString Code;
	};
	const FCase Valid[] = {
		{ TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_SimpleGrid"})"), FString() },
		{ TEXT("remove_option"), TEXT(R"({"option": "$OPTION"})"), FString() },
		{ TEXT("add_test"), TEXT(R"({"option": "$OPTION", "class": "EnvQueryTest_Dot"})"), FString() },
		{ TEXT("remove_test"), TEXT(R"({"test": "$TRACE"})"), FString() },
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$OPTION", "properties": {"GridSize": 10}})"), FString() },
	};
	for (const FCase& Case : Valid)
	{
		TSharedPtr<FJsonObject> Params = AssetParams(Query->GetPathName());
		Params->Values.Append(Json(*Fill(Case.Extra))->Values);
		TestEqual(FString::Printf(TEXT("%s without a fingerprint"), Case.Command),
			Fixture.Run(Case.Command, Params).ErrorCode, CortexErrorCodes::StalePrecondition);
		Params->SetObjectField(TEXT("expected_fingerprint"), Fixture.Fingerprint(Query));
		Object(Params, TEXT("expected_fingerprint"))->SetNumberField(TEXT("content_hash"), 1);
		TestEqual(FString::Printf(TEXT("%s with a stale fingerprint"), Case.Command),
			Fixture.Run(Case.Command, Params).ErrorCode, CortexErrorCodes::StalePrecondition);
		Params->RemoveField(TEXT("expected_fingerprint"));
		Params->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult Preview = Fixture.Run(Case.Command, Params);
		TestTrue(FString::Printf(TEXT("%s preview: %s"), Case.Command, *Preview.ErrorMessage), Preview.bSuccess);
		TestEqual(FString::Printf(TEXT("%s preview changes nothing"), Case.Command), Hash(Fixture, Query), Baseline);
	}

	const FString& BadValue = CortexErrorCodes::InvalidValue;
	const FString& BadProperty = CortexErrorCodes::InvalidPropertyValue;
	const FCase Refused[] = {
		{ TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_Missing"})"), BadValue },
		{ TEXT("add_option"), TEXT(R"({"class": "EnvQueryTest_Distance"})"), BadValue },
		{ TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_BlueprintBase"})"), BadValue },
		{ TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_SimpleGrid", "index": 3})"), BadValue },
		{ TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_SimpleGrid", "index": -1})"), BadValue },
		{ TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_SimpleGrid", "properties": 5})"), BadValue },
		{ TEXT("add_test"), TEXT(R"({"option": "$OPTION", "class": "EnvQueryGenerator_SimpleGrid"})"), BadValue },
		{ TEXT("add_test"), TEXT(R"({"option": "$OPTION", "class": "EnvQueryTest_Dot", "index": 3})"), BadValue },
		{ TEXT("add_test"), TEXT(R"({"option": "$DISTANCE", "class": "EnvQueryTest_Dot"})"), CortexErrorCodes::NodeNotFound },
		{ TEXT("remove_option"), TEXT(R"({"option": "$DISTANCE"})"), CortexErrorCodes::NodeNotFound },
		{ TEXT("remove_test"), TEXT(R"({"test": "$OPTION"})"), CortexErrorCodes::NodeNotFound },
		{ TEXT("remove_test"), TEXT(R"({"test": "nonsense"})"), CortexErrorCodes::NodeNotFound },
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$OPTION", "properties": {}})"), CortexErrorCodes::InvalidField },
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$OPTION", "properties": {"ItemType": "EnvQueryItemType_Point"}})"),
			CortexErrorCodes::InvalidPropertyPath },
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$OPTION", "properties": {"GridSize": "wide"}})"), BadProperty },
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$OPTION", "properties": {"GridSize": {"Default": 5}}})"), BadProperty },
		// The serializer stores any class; only the property's own family may get through.
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$OPTION", "properties": {"GenerateAround": "/Script/Engine.Actor"}})"), BadProperty },
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$OPTION", "properties": {"GenerateAround": "EnvQueryContext_BlueprintBase"}})"), BadProperty },
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$DISTANCE", "properties": {"FilterType": "Match"}})"), BadProperty },
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$TRACE", "properties": {"FilterType": "Range"}})"), BadProperty },
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$TRACE", "properties": {"ScoringEquation": "Linear"}})"), BadProperty },
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$COMPOSITE", "properties": {"Generators": [
			{"_class": "EnvQueryTest_Distance"}]}})"), BadProperty },
		// A path would share a subobject; with its own path the composite would contain itself.
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$COMPOSITE", "properties": {"Generators": ["$SELF"]}})"), BadProperty },
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$COMPOSITE", "properties": {"Generators": ["$OTHER"]}})"), BadProperty },
		// Points and actors.
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$COMPOSITE", "properties": {"Generators": [
			{"_class": "EnvQueryGenerator_SimpleGrid"}, {"_class": "EnvQueryGenerator_ActorsOfClass"}]}})"), BadProperty },
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$COMPOSITE", "properties": {"Generators": [
			{"_class": "EnvQueryGenerator_Composite", "properties": {"Generators": [
				{"_class": "EnvQueryGenerator_SimpleGrid"}, {"_class": "EnvQueryGenerator_ActorsOfClass"}]}}]}})"), BadProperty },
		// No such trace channel in the project: the engine would store an invalid one.
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$TRACE", "properties": {"TraceData": {"TraceChannel": "TraceTypeQuery32"}}})"), BadProperty },
		// The engine asserts on this one.
		{ TEXT("set_query_node_properties"), TEXT(R"({"node": "$COMPOSITE", "properties": {"Generators": [
			{"_class": "EnvQueryGenerator_SimpleGrid", "properties": {"bCanRunAsync": true}}]}})"), BadProperty },
	};
	for (const FCase& Case : Refused)
	{
		const FCortexCommandResult Result = Write(Fixture, Query, Case.Command, Fill(Case.Extra));
		TestEqual(FString::Printf(TEXT("%s %s"), Case.Command, Case.Extra), Result.ErrorCode, Case.Code);
		TestEqual(FString::Printf(TEXT("refusal changes nothing: %s"), Case.Extra), Hash(Fixture, Query), Baseline);
	}

	// Rebuilding the options from the graph would drop what only the runtime has.
	UEnvQuery* NoGraph = Fixture.NewAsset<UEnvQuery>(TEXT("EQS_NoGraph"));
	UEnvQueryOption* Loose = NewObject<UEnvQueryOption>(NoGraph);
	Loose->Generator = NewObject<UEnvQueryGenerator_SimpleGrid>(NoGraph);
	NoGraph->GetOptionsMutable().Add(Loose);
	TestEqual(TEXT("options without a graph"),
		Write(Fixture, NoGraph, TEXT("add_option"), TEXT(R"({"class": "EnvQueryGenerator_SimpleGrid"})")).ErrorCode,
		CortexErrorCodes::InvalidOperation);
	Loose->Tests.Add(NewObject<UEnvQueryTest_Distance>(Query));
	Query->GetOptionsMutable()[0]->Tests.Add(NewObject<UEnvQueryTest_Distance>(Query));
	TestEqual(TEXT("runtime test without a graph node"),
		Write(Fixture, Query, TEXT("remove_option"), Fill(TEXT(R"({"option": "$OPTION"})"))).ErrorCode,
		CortexErrorCodes::InvalidOperation);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
