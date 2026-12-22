#include "Misc/AutomationTest.h"

#include "Channels/MovieSceneEvent.h"
#include "CortexSequencerCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Kismet/KismetMathLibrary.h"
#include "Engine/World.h"
#include "LevelSequence.h"
#include "MovieScene.h"
#include "MovieSceneBinding.h"
#include "Operations/CortexSequencerEventEndpoint.h"
#include "Operations/CortexSequencerTypes.h"
#include "Sections/MovieSceneEventTriggerSection.h"
#include "Tests/CortexSequencerTestUtils.h"
#include "Tracks/MovieSceneEventTrack.h"
#include "UObject/Package.h"

namespace
{
using namespace CortexSequencerTest;
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerEventEndpointFailureTest,
	"Cortex.Sequencer.Authoring.EventEndpointFailure",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerEventEndpointFailureTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_EventEndpointFailure"));
	if (!TestNotNull(TEXT("sequence is created"), Created.Get()))
	{
		return false;
	}
	FString AssetPath;
	Created->TryGetStringField(TEXT("asset_path"), AssetPath);
	TSharedPtr<FJsonObject> Fingerprint = FingerprintOf(Created);

	TSharedPtr<FJsonObject> BindParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	BindParams->SetStringField(TEXT("spawnable"), TEXT("/Script/Engine.CameraActor"));
	const FCortexCommandResult BindResult = Run(Handler, TEXT("add_binding"), BindParams);
	if (!TestTrue(TEXT("spawnable binding succeeds"), BindResult.bSuccess))
	{
		DeleteSequence(AssetPath);
		return false;
	}
	const FString BindingId = BindResult.Data->GetStringField(TEXT("binding_id"));
	FGuid BindingGuid;
	FGuid::Parse(BindingId, BindingGuid);

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> TrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	TrackParams->SetStringField(TEXT("binding"), BindingId);
	TrackParams->SetStringField(TEXT("track_type"), TEXT("event"));
	const FCortexCommandResult TrackResult = Run(Handler, TEXT("add_track"), TrackParams);
	const int32 TrackIndex = static_cast<int32>(TrackResult.Data->GetNumberField(TEXT("track_index")));

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> SectionParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	SectionParams->SetStringField(TEXT("binding"), BindingId);
	SectionParams->SetNumberField(TEXT("track"), TrackIndex);
	SectionParams->SetNumberField(TEXT("start"), 0);
	SectionParams->SetNumberField(TEXT("end"), 100);
	SectionParams->SetStringField(TEXT("time_unit"), TEXT("tick"));
	const FCortexCommandResult SectionResult = Run(Handler, TEXT("add_section"), SectionParams);
	if (!TestTrue(TEXT("event section succeeds"), SectionResult.bSuccess))
	{
		DeleteSequence(AssetPath);
		return false;
	}
	const int32 SectionIndex = static_cast<int32>(SectionResult.Data->GetNumberField(TEXT("section_index")));

	ULevelSequence* Sequence = LoadObject<ULevelSequence>(nullptr, *AssetPath);
	UMovieScene* MovieScene = Sequence != nullptr ? Sequence->GetMovieScene() : nullptr;
	if (!TestNotNull(TEXT("sequence loads"), Sequence) || !TestNotNull(TEXT("movie scene exists"), MovieScene))
	{
		DeleteSequence(AssetPath);
		return false;
	}

	const FMovieSceneBinding* Binding = MovieScene->FindBinding(BindingGuid);
	if (!TestNotNull(TEXT("event binding exists"), Binding)
		|| !TestTrue(TEXT("event track exists"), Binding->GetTracks().IsValidIndex(TrackIndex)))
	{
		DeleteSequence(AssetPath);
		return false;
	}
	UMovieSceneEventTrack* EventTrack = Cast<UMovieSceneEventTrack>(Binding->GetTracks()[TrackIndex]);
	if (!TestNotNull(TEXT("event track type is correct"), EventTrack)
		|| !TestTrue(TEXT("event section exists"), EventTrack->GetAllSections().IsValidIndex(SectionIndex)))
	{
		DeleteSequence(AssetPath);
		return false;
	}
	UMovieSceneEventTriggerSection* EventSection = Cast<UMovieSceneEventTriggerSection>(EventTrack->GetAllSections()[SectionIndex]);
	if (!TestNotNull(TEXT("event trigger section exists"), EventSection))
	{
		DeleteSequence(AssetPath);
		return false;
	}

	auto Data = EventSection->EventChannel.GetData();
	FMovieSceneEvent Event;
	const int32 KeyIndex = Data.AddKey(FFrameNumber(50), Event);
	FMovieSceneEvent* EventValue = &Data.GetValues()[KeyIndex];

	UFunction* BadFunction = UKismetMathLibrary::StaticClass()->FindFunctionByName(TEXT("RandomFloat"));
	if (!TestNotNull(TEXT("deliberately incompatible function exists"), BadFunction))
	{
		DeleteSequence(AssetPath);
		return false;
	}

	FString DirectorFunction;
	FCortexCommandResult EndpointError;
	const bool bCreated = FCortexSequencerEventEndpoint::EnsureEndpoint(
		Sequence,
		EventTrack,
		EventSection,
		EventValue,
		BadFunction,
		{},
		DirectorFunction,
		EndpointError);
	TestFalse(TEXT("an incompatible call node fails endpoint creation"), bCreated);
	TestEqual(
		TEXT("endpoint failure code"),
		EndpointError.ErrorCode,
		CortexSequencerErrorCodes::EventEndpointCompileFailed);
	TestNull(TEXT("a director Blueprint created by the failed call is removed"), Sequence->GetDirectorBlueprint());

	TArray<FKeyHandle> Handles;
	Handles.Add(Data.GetHandle(KeyIndex));
	Data.DeleteKeys(Handles);
	DeleteSequence(AssetPath);
	return true;
}
