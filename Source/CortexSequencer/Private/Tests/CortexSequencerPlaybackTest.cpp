#include "Misc/AutomationTest.h"

#include "CortexSequencerCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "LevelSequence.h"
#include "LevelSequenceActor.h"
#include "LevelSequencePlayer.h"
#include "MovieScene.h"
#include "MovieSceneSequence.h"
#include "Operations/CortexSequencerTypes.h"
#include "Tests/CortexSequencerTestUtils.h"
#include "UObject/Package.h"

namespace
{
using namespace CortexSequencerTest;

const TSharedPtr<FJsonObject> FindEventKey(
	const TSharedPtr<FJsonObject>& Model,
	const FString& BindingId)
{
	const TArray<TSharedPtr<FJsonValue>>* Sections = nullptr;
	if (!Model.IsValid() || !Model->TryGetArrayField(TEXT("sections"), Sections) || Sections == nullptr)
	{
		return nullptr;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Sections)
	{
		const TSharedPtr<FJsonObject> Section = Value.IsValid() ? Value->AsObject() : nullptr;
		FString CandidateBinding;
		FString TrackType;
		if (!Section.IsValid()
			|| !Section->TryGetStringField(TEXT("binding_id"), CandidateBinding)
			|| !Section->TryGetStringField(TEXT("track_type"), TrackType)
			|| CandidateBinding != BindingId
			|| TrackType != TEXT("event"))
		{
			continue;
		}

		const TArray<TSharedPtr<FJsonValue>>* Channels = nullptr;
		if (!Section->TryGetArrayField(TEXT("channels"), Channels) || Channels == nullptr)
		{
			continue;
		}
		for (const TSharedPtr<FJsonValue>& ChannelValue : *Channels)
		{
			const TSharedPtr<FJsonObject> Channel = ChannelValue.IsValid() ? ChannelValue->AsObject() : nullptr;
			FString Name;
			if (!Channel.IsValid() || !Channel->TryGetStringField(TEXT("name"), Name) || Name != TEXT("event"))
			{
				continue;
			}
			const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
			if (Channel->TryGetArrayField(TEXT("keys"), Keys) && Keys != nullptr && Keys->Num() > 0)
			{
				return (*Keys)[0]->AsObject();
			}
		}
	}
	return nullptr;
}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerEventPlaybackTest,
	"Cortex.Sequencer.Authoring.EventPlayback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerEventPlaybackTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_Event"));
	if (!TestNotNull(TEXT("sequence is created"), Created.Get()))
	{
		return false;
	}
	FString AssetPath;
	Created->TryGetStringField(TEXT("asset_path"), AssetPath);

	ULevelSequence* Sequence = LoadObject<ULevelSequence>(nullptr, *AssetPath);
	if (!TestNotNull(TEXT("sequence asset loads"), Sequence))
	{
		DeleteSequence(AssetPath);
		return false;
	}

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	WorldContext.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	AActor* Actor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity);
	if (!TestNotNull(TEXT("test actor spawns"), Actor))
	{
		World->BeginTearingDown();
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
		DeleteSequence(AssetPath);
		return false;
	}
	World->BeginPlay();

	const FGuid BindingGuid = static_cast<UMovieSceneSequence*>(Sequence)->CreatePossessable(Actor);
	if (!TestTrue(TEXT("possessable binding is created directly for the transient world actor"), BindingGuid.IsValid()))
	{
		World->BeginTearingDown();
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
		DeleteSequence(AssetPath);
		return false;
	}
	const FString BindingId = BindingGuid.ToString(EGuidFormats::DigitsWithHyphens);

	TSharedPtr<FJsonObject> Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> TrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	TrackParams->SetStringField(TEXT("binding"), BindingId);
	TrackParams->SetStringField(TEXT("track_type"), TEXT("event"));
	const FCortexCommandResult TrackResult = Run(Handler, TEXT("add_track"), TrackParams);
	if (!TestTrue(*FString::Printf(TEXT("event track succeeds: %s"), *TrackResult.ErrorMessage), TrackResult.bSuccess))
	{
		World->BeginTearingDown();
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
		DeleteSequence(AssetPath);
		return false;
	}
	const int32 TrackIndex = static_cast<int32>(TrackResult.Data->GetNumberField(TEXT("track_index")));

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> SectionParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	SectionParams->SetStringField(TEXT("binding"), BindingId);
	SectionParams->SetNumberField(TEXT("track"), TrackIndex);
	SectionParams->SetNumberField(TEXT("start"), 0);
	SectionParams->SetNumberField(TEXT("end"), 100);
	SectionParams->SetStringField(TEXT("time_unit"), TEXT("tick"));
	const FCortexCommandResult SectionResult = Run(Handler, TEXT("add_section"), SectionParams);
	if (!TestTrue(*FString::Printf(TEXT("event section succeeds: %s"), *SectionResult.ErrorMessage), SectionResult.bSuccess))
	{
		World->BeginTearingDown();
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
		DeleteSequence(AssetPath);
		return false;
	}
	const int32 SectionIndex = static_cast<int32>(SectionResult.Data->GetNumberField(TEXT("section_index")));

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> RangeParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	RangeParams->SetNumberField(TEXT("start"), 0);
	RangeParams->SetNumberField(TEXT("end"), 100);
	RangeParams->SetStringField(TEXT("time_unit"), TEXT("tick"));
	const FCortexCommandResult RangeResult = Run(Handler, TEXT("set_range"), RangeParams);
	TestTrue(*FString::Printf(TEXT("playback range succeeds: %s"), *RangeResult.ErrorMessage), RangeResult.bSuccess);

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> EventParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	EventParams->SetStringField(TEXT("binding"), BindingId);
	EventParams->SetNumberField(TEXT("track"), TrackIndex);
	EventParams->SetNumberField(TEXT("section"), SectionIndex);
	EventParams->SetNumberField(TEXT("time"), 50);
	EventParams->SetStringField(TEXT("time_unit"), TEXT("tick"));
	EventParams->SetStringField(TEXT("function"), TEXT("K2_DestroyActor"));
	const FCortexCommandResult EventResult = Run(Handler, TEXT("add_event_key"), EventParams);
	if (!TestTrue(*FString::Printf(TEXT("event key succeeds: %s"), *EventResult.ErrorMessage), EventResult.bSuccess))
	{
		World->BeginTearingDown();
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
		DeleteSequence(AssetPath);
		return false;
	}
	TestTrue(
		TEXT("the generated director function is reported"),
		!EventResult.Data->GetStringField(TEXT("director_function")).IsEmpty());

	const TSharedPtr<FJsonObject> Model = ReadModel(Handler, AssetPath);
	const TSharedPtr<FJsonObject> EventKey = FindEventKey(Model, BindingId);
	if (TestNotNull(TEXT("event key readback exists"), EventKey.Get()))
	{
		TestEqual(TEXT("event function is read exactly"), EventKey->GetStringField(TEXT("function")), FString(TEXT("K2_DestroyActor")));
		TestTrue(TEXT("event key is compiled and valid"), EventKey->GetBoolField(TEXT("valid")));
	}

	ALevelSequenceActor* PlayerActor = nullptr;
	FMovieSceneSequencePlaybackSettings Settings;
	ULevelSequencePlayer* Player = ULevelSequencePlayer::CreateLevelSequencePlayer(World, Sequence, Settings, PlayerActor);
	if (TestNotNull(TEXT("level sequence player is created"), Player))
	{
		Player->Play();
		World->Tick(ELevelTick::LEVELTICK_All, 0.016f);
		TestFalse(TEXT("the actor is alive before the event time"), Actor->IsActorBeingDestroyed());

		Player->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(FFrameTime(60), EUpdatePositionMethod::Play));
		World->Tick(ELevelTick::LEVELTICK_All, 0.016f);
		TestTrue(TEXT("the event calls K2_DestroyActor on the bound actor"), Actor->IsActorBeingDestroyed());
	}

	if (PlayerActor != nullptr)
	{
		World->DestroyActor(PlayerActor);
	}
	World->BeginTearingDown();
	World->DestroyWorld(false);
	GEngine->DestroyWorldContext(World);
	DeleteSequence(AssetPath);
	return true;
}
