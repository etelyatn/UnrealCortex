#include "Misc/AutomationTest.h"
#include "CortexBPCommandHandler.h"
#include "CortexCommandRouter.h"
#include "CortexTestRetire.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/TimelineTemplate.h"
#include "K2Node_CallFunction.h"
#include "K2Node_Timeline.h"
#include "Kismet/KismetMathLibrary.h"
#include "Misc/Guid.h"

namespace CortexBPTimelineNodeRefreshTest
{
	/** One entry per track: "float:Name" or "vector:Name". */
	FCortexCommandResult Configure(const FString& BlueprintPath, const TArray<FString>& Tracks)
	{
		TArray<TSharedPtr<FJsonValue>> TracksArray;
		for (const FString& Entry : Tracks)
		{
			FString Type;
			FString Name;
			Entry.Split(TEXT(":"), &Type, &Name);

			TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
			Key->SetNumberField(TEXT("time"), 0.0);
			Key->SetNumberField(TEXT("value"), 1.0);
			Key->SetNumberField(TEXT("x"), 1.0);
			Key->SetNumberField(TEXT("y"), 1.0);
			Key->SetNumberField(TEXT("z"), 1.0);

			TSharedPtr<FJsonObject> Track = MakeShared<FJsonObject>();
			Track->SetStringField(TEXT("type"), Type);
			Track->SetStringField(TEXT("name"), Name);
			Track->SetArrayField(TEXT("keys"), { MakeShared<FJsonValueObject>(Key) });
			TracksArray.Add(MakeShared<FJsonValueObject>(Track));
		}

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), BlueprintPath);
		Params->SetStringField(TEXT("timeline_name"), TEXT("Anim"));
		Params->SetArrayField(TEXT("tracks"), TracksArray);
		return FCortexBPCommandHandler().Execute(TEXT("configure_timeline"), Params);
	}

	/** Names of the tracks in display order; "<invalid>" for an entry that points outside its array. */
	FString DisplayOrder(UTimelineTemplate* Timeline)
	{
		TArray<FString> Names;
		for (int32 Index = 0; Index < Timeline->GetNumDisplayTracks(); ++Index)
		{
			const FTTTrackId Id = Timeline->GetDisplayTrackId(Index);
			if (Id.TrackType == FTTTrackBase::TT_FloatInterp && Timeline->FloatTracks.IsValidIndex(Id.TrackIndex))
			{
				Names.Add(Timeline->FloatTracks[Id.TrackIndex].GetTrackName().ToString());
			}
			else if (Id.TrackType == FTTTrackBase::TT_VectorInterp && Timeline->VectorTracks.IsValidIndex(Id.TrackIndex))
			{
				Names.Add(Timeline->VectorTracks[Id.TrackIndex].GetTrackName().ToString());
			}
			else
			{
				Names.Add(TEXT("<invalid>"));
			}
		}
		return FString::Join(Names, TEXT(","));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPTimelineNodeRefreshTest,
	"Cortex.Blueprint.ConfigureTimelineRefreshesNodes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPTimelineNodeRefreshTest::RunTest(const FString& Parameters)
{
	using namespace CortexBPTimelineNodeRefreshTest;

	const FString UniqueSuffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString BlueprintName = FString::Printf(TEXT("BP_TimelineRefresh_%s"), *UniqueSuffix);
	const FString TestPath = FString::Printf(TEXT("/Game/Temp/CortexBPTest_TimelineRefresh_%s"), *UniqueSuffix);
	const FString BlueprintPath = FString::Printf(TEXT("%s/%s"), *TestPath, *BlueprintName);

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("name"), BlueprintName);
	CreateParams->SetStringField(TEXT("path"), TestPath);
	CreateParams->SetStringField(TEXT("type"), TEXT("Actor"));
	TestTrue(TEXT("create"), FCortexBPCommandHandler().Execute(TEXT("create"), CreateParams).bSuccess);
	TestTrue(TEXT("create the empty timeline"), Configure(BlueprintPath, {}).bSuccess);

	UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *BlueprintPath);
	if (!TestNotNull(TEXT("Blueprint"), Blueprint) || !TestTrue(TEXT("event graph"), Blueprint->UbergraphPages.Num() > 0))
	{
		return false;
	}
	UTimelineTemplate* Timeline = Blueprint->FindTimelineTemplateByVariableName(TEXT("Anim"));
	UEdGraph* Graph = Blueprint->UbergraphPages[0];
	if (!TestNotNull(TEXT("Timeline"), Timeline))
	{
		return false;
	}

	FGraphNodeCreator<UK2Node_Timeline> NodeCreator(*Graph);
	UK2Node_Timeline* Node = NodeCreator.CreateNode();
	Node->TimelineName = TEXT("Anim");
	NodeCreator.Finalize();

	TestTrue(TEXT("add tracks"), Configure(BlueprintPath, { TEXT("float:Alpha") }).bSuccess);
	TestNotNull(TEXT("existing node gets the new track pin"), Node->FindPin(TEXT("Alpha")));
	TestEqual(TEXT("order after first track"), DisplayOrder(Timeline), FString(TEXT("Alpha")));

	FGraphNodeCreator<UK2Node_CallFunction> AbsCreator(*Graph);
	UK2Node_CallFunction* Abs = AbsCreator.CreateNode();
	Abs->SetFromFunction(UKismetMathLibrary::StaticClass()->FindFunctionByName(
		GET_FUNCTION_NAME_CHECKED(UKismetMathLibrary, Abs)));
	AbsCreator.Finalize();
	if (UEdGraphPin* AlphaPin = Node->FindPin(TEXT("Alpha")))
	{
		TestTrue(TEXT("connect Alpha"),
			GetDefault<UEdGraphSchema_K2>()->TryCreateConnection(AlphaPin, Abs->FindPinChecked(TEXT("A"))));
	}

	TestTrue(TEXT("add a second track"),
		Configure(BlueprintPath, { TEXT("float:Alpha"), TEXT("vector:Offset") }).bSuccess);
	TestNotNull(TEXT("vector pin"), Node->FindPin(TEXT("Offset")));
	UEdGraphPin* KeptPin = Node->FindPin(TEXT("Alpha"));
	TestTrue(TEXT("kept track stays connected"), KeptPin != nullptr && KeptPin->LinkedTo.Num() == 1);
	TestEqual(TEXT("order with two tracks"), DisplayOrder(Timeline), FString(TEXT("Alpha,Offset")));

	// Removing a connected track behaves like the Timeline editor: the pin stays orphaned and compile reports it.
	AddExpectedErrorPlain(TEXT("no longer exists"), EAutomationExpectedErrorFlags::Contains, 0);
	const FCortexCommandResult Removed = Configure(BlueprintPath, { TEXT("vector:Offset") });
	TestFalse(TEXT("removing a connected track is reported"), Removed.bSuccess);
	TestEqual(TEXT("error code"), Removed.ErrorCode, CortexErrorCodes::CompileFailed);
	UEdGraphPin* OrphanPin = Node->FindPin(TEXT("Alpha"));
	TestTrue(TEXT("removed pin is orphaned"), OrphanPin != nullptr && OrphanPin->bOrphanedPin);
	TestEqual(TEXT("order with fewer tracks"), DisplayOrder(Timeline), FString(TEXT("Offset")));

	if (OrphanPin != nullptr)
	{
		OrphanPin->BreakAllPinLinks();
	}
	TestTrue(TEXT("replace all tracks"), Configure(BlueprintPath, { TEXT("float:Beta") }).bSuccess);
	TestNull(TEXT("old float pin gone"), Node->FindPin(TEXT("Alpha")));
	TestNull(TEXT("old vector pin gone"), Node->FindPin(TEXT("Offset")));
	TestNotNull(TEXT("new pin"), Node->FindPin(TEXT("Beta")));
	TestEqual(TEXT("order after replacement"), DisplayOrder(Timeline), FString(TEXT("Beta")));

	// A call without tracks repairs an order left stale by an earlier version before the node reads it.
	// (A completely empty order is refilled by the engine, so leave one entry.)
	TestTrue(TEXT("two tracks"), Configure(BlueprintPath, { TEXT("float:Beta"), TEXT("float:Gamma") }).bSuccess);
	Timeline->RemoveDisplayTrack(0);
	Timeline->AddDisplayTrack(FTTTrackId(FTTTrackBase::TT_FloatInterp, 5));
	TSharedPtr<FJsonObject> LoopParams = MakeShared<FJsonObject>();
	LoopParams->SetStringField(TEXT("asset_path"), BlueprintPath);
	LoopParams->SetStringField(TEXT("timeline_name"), TEXT("Anim"));
	LoopParams->SetBoolField(TEXT("loop"), true);
	TestTrue(TEXT("loop only"), FCortexBPCommandHandler().Execute(TEXT("configure_timeline"), LoopParams).bSuccess);
	TestEqual(TEXT("repaired order"), DisplayOrder(Timeline), FString(TEXT("Beta,Gamma")));
	TestNotNull(TEXT("repaired pin"), Node->FindPin(TEXT("Gamma")));

	CortexTest::Retire(Blueprint->GetOutermost());
	return true;
}
