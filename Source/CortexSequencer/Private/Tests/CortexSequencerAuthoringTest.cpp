#include "Misc/AutomationTest.h"

#include "CortexSequencerCommandHandler.h"
#include "CortexTypes.h"
#include "Misc/ScopeExit.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "LevelSequence.h"
#include "LevelSequencePlayer.h"
#include "MovieScene.h"
#include "MovieSceneSequence.h"
#include "Operations/CortexSequencerTypes.h"
#include "Tests/CortexSequencerTestUtils.h"
#include "Tracks/MovieSceneDoubleTrack.h"
#include "Tracks/MovieSceneEulerTransformTrack.h"
#include "Tracks/MovieSceneFadeTrack.h"
#include "UObject/Package.h"

namespace
{
using namespace CortexSequencerTest;

const TSharedPtr<FJsonObject> FindSection(
	const TSharedPtr<FJsonObject>& Model,
	const FString& BindingId,
	const TCHAR* TrackType)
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
		FString CandidateType;
		if (Section.IsValid()
			&& Section->TryGetStringField(TEXT("binding_id"), CandidateBinding)
			&& Section->TryGetStringField(TEXT("track_type"), CandidateType)
			&& CandidateBinding == BindingId
			&& CandidateType == TrackType)
		{
			return Section;
		}
	}
	return nullptr;
}

const TSharedPtr<FJsonObject> FindChannel(
	const TSharedPtr<FJsonObject>& Section,
	const TCHAR* ChannelName)
{
	const TArray<TSharedPtr<FJsonValue>>* Channels = nullptr;
	if (!Section.IsValid() || !Section->TryGetArrayField(TEXT("channels"), Channels) || Channels == nullptr)
	{
		return nullptr;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Channels)
	{
		const TSharedPtr<FJsonObject> Channel = Value.IsValid() ? Value->AsObject() : nullptr;
		FString Name;
		if (Channel.IsValid() && Channel->TryGetStringField(TEXT("name"), Name) && Name == ChannelName)
		{
			return Channel;
		}
	}
	return nullptr;
}

const TArray<TSharedPtr<FJsonValue>>* KeysOf(const TSharedPtr<FJsonObject>& Channel)
{
	const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
	if (!Channel.IsValid() || !Channel->TryGetArrayField(TEXT("keys"), Keys) || Keys == nullptr)
	{
		return nullptr;
	}
	return Keys;
}

int32 TrackIndexForType(const TSharedPtr<FJsonObject>& Model, const TSharedPtr<FJsonObject>& Binding, const TCHAR* TrackType)
{
	const TArray<TSharedPtr<FJsonValue>>* Tracks = nullptr;
	if (!Model.IsValid() || !Model->TryGetArrayField(TEXT("tracks"), Tracks) || Tracks == nullptr)
	{
		return INDEX_NONE;
	}
	const TArray<TSharedPtr<FJsonValue>>* BindingTracks = nullptr;
	if (!Binding.IsValid() || !Binding->TryGetArrayField(TEXT("tracks"), BindingTracks) || BindingTracks == nullptr)
	{
		return INDEX_NONE;
	}
	for (const TSharedPtr<FJsonValue>& Value : *BindingTracks)
	{
		const TSharedPtr<FJsonObject> Track = Value.IsValid() ? Value->AsObject() : nullptr;
		FString Type;
		if (Track.IsValid() && Track->TryGetStringField(TEXT("track_type"), Type) && Type == TrackType)
		{
			double Index = 0.0;
			Track->TryGetNumberField(TEXT("track_index"), Index);
			return static_cast<int32>(Index);
		}
	}
	return INDEX_NONE;
}

const TSharedPtr<FJsonObject> FirstBinding(const TSharedPtr<FJsonObject>& Model)
{
	const TArray<TSharedPtr<FJsonValue>>* Bindings = nullptr;
	if (!Model.IsValid() || !Model->TryGetArrayField(TEXT("bindings"), Bindings) || Bindings == nullptr || Bindings->Num() == 0)
	{
		return nullptr;
	}
	return (*Bindings)[0]->AsObject();
}

const TSharedPtr<FJsonObject> MasterTrack(const TSharedPtr<FJsonObject>& Model, int32 Index)
{
	const TArray<TSharedPtr<FJsonValue>>* Tracks = nullptr;
	if (!Model.IsValid() || !Model->TryGetArrayField(TEXT("tracks"), Tracks) || Tracks == nullptr || !Tracks->IsValidIndex(Index))
	{
		return nullptr;
	}
	return (*Tracks)[Index]->AsObject();
}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerUnsupportedTrackOpsTest,
	"Cortex.Sequencer.Authoring.UnsupportedTrackOps",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerUnsupportedTrackOpsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_Unsupported"));
	if (!TestNotNull(TEXT("sequence is created"), Created.Get()))
	{
		return false;
	}
	FString AssetPath;
	Created->TryGetStringField(TEXT("asset_path"), AssetPath);
	ON_SCOPE_EXIT
	{
		DeleteSequence(AssetPath);
	};

	TSharedPtr<FJsonObject> BindParams = WithFingerprint(ParamsWithPath(AssetPath), FingerprintOf(Created));
	BindParams->SetStringField(TEXT("spawnable"), TEXT("/Script/Engine.CameraActor"));
	const FCortexCommandResult BindResult = Run(Handler, TEXT("add_binding"), BindParams);
	if (!TestTrue(*FString::Printf(TEXT("spawnable binding succeeds: %s"), *BindResult.ErrorMessage), BindResult.bSuccess))
	{
		return false;
	}
	const FString BindingId = BindResult.Data->GetStringField(TEXT("binding_id"));

	auto Request = [&Handler, &AssetPath, &BindingId]()
	{
		TSharedPtr<FJsonObject> Result = WithFingerprint(ParamsWithPath(AssetPath), FingerprintOf(ReadModel(Handler, AssetPath)));
		Result->SetStringField(TEXT("binding"), BindingId);
		return Result;
	};
	auto AddTrack = [this, &Handler, &Request](const TCHAR* Type, const TCHAR* Property)
	{
		TSharedPtr<FJsonObject> TrackParams = Request();
		TrackParams->SetStringField(TEXT("track_type"), Type);
		if (Property != nullptr)
		{
			TrackParams->SetStringField(TEXT("property"), Property);
		}
		const FCortexCommandResult Result = Run(Handler, TEXT("add_track"), TrackParams);
		TestTrue(*FString::Printf(TEXT("%s track succeeds: %s"), Type, *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? static_cast<int32>(Result.Data->GetNumberField(TEXT("track_index"))) : INDEX_NONE;
	};
	auto AddSection = [&Handler, &Request](int32 Track)
	{
		TSharedPtr<FJsonObject> SectionParams = Request();
		SectionParams->SetNumberField(TEXT("track"), Track);
		SectionParams->SetNumberField(TEXT("start"), 0);
		SectionParams->SetNumberField(TEXT("end"), 48);
		SectionParams->SetStringField(TEXT("time_unit"), TEXT("display"));
		return Run(Handler, TEXT("add_section"), SectionParams);
	};
	auto SetKeys = [&Handler, &Request](int32 Track, int32 Section, const TSharedPtr<FJsonObject>& Key)
	{
		TSharedPtr<FJsonObject> KeysParams = Request();
		KeysParams->SetNumberField(TEXT("track"), Track);
		KeysParams->SetNumberField(TEXT("section"), Section);
		KeysParams->SetStringField(TEXT("time_unit"), TEXT("display"));
		KeysParams->SetArrayField(TEXT("keys"), { MakeShared<FJsonValueObject>(Key) });
		return Run(Handler, TEXT("set_keys"), KeysParams);
	};
	auto SectionCount = [&Handler, &AssetPath](int32 Track)
	{
		const TSharedPtr<FJsonObject> Binding = FirstBinding(ReadModel(Handler, AssetPath));
		const TArray<TSharedPtr<FJsonValue>>& Tracks = Binding->GetArrayField(TEXT("tracks"));
		return static_cast<int32>(Tracks[Track]->AsObject()->GetNumberField(TEXT("section_count")));
	};
	auto TestRefusal = [this](const TCHAR* What, const FCortexCommandResult& Result, const TCHAR* TrackType, const TCHAR* Compatible)
	{
		TestFalse(*FString::Printf(TEXT("%s is refused"), What), Result.bSuccess);
		TestEqual(*FString::Printf(TEXT("%s error code"), What), Result.ErrorCode, CortexErrorCodes::InvalidOperation);
		TestTrue(
			*FString::Printf(TEXT("%s names the track type: %s"), What, *Result.ErrorMessage),
			Result.ErrorMessage.Contains(FString::Printf(TEXT("type '%s'"), TrackType)));
		TestTrue(
			*FString::Printf(TEXT("%s names the usable track indices: %s"), What, *Result.ErrorMessage),
			Result.ErrorMessage.EndsWith(Compatible));
	};

	const int32 FloatTrack = AddTrack(TEXT("float"), TEXT("CustomTimeDilation"));
	const int32 EventTrack = AddTrack(TEXT("event"), nullptr);
	const int32 TransformTrack = AddTrack(TEXT("transform"), nullptr);
	TestEqual(TEXT("user tracks start after the reserved spawn track"), FloatTrack, 1);
	const int32 SpawnSections = SectionCount(0);

	TestRefusal(TEXT("add_section on the spawn track"), AddSection(0), TEXT("spawn"), TEXT("1 (float), 2 (event), 3 (transform)."));
	TestEqual(TEXT("no section is created on the spawn track"), SectionCount(0), SpawnSections);

	TestRefusal(TEXT("numeric set_keys on the spawn track"), SetKeys(0, 0, MakeKey(0, 1.0)), TEXT("spawn"), TEXT("1 (float), 3 (transform)."));
	TSharedPtr<FJsonObject> BoolKey = MakeKey(0, 0);
	BoolKey->SetBoolField(TEXT("value"), false);
	TestRefusal(TEXT("bool set_keys on the spawn track"), SetKeys(0, 0, BoolKey), TEXT("spawn"), TEXT("1 (float), 3 (transform)."));
	TestRefusal(TEXT("set_keys on a missing spawn section"), SetKeys(0, 7, BoolKey), TEXT("spawn"), TEXT("1 (float), 3 (transform)."));
	TestRefusal(TEXT("set_keys on an event track"), SetKeys(EventTrack, 0, BoolKey), TEXT("event"), TEXT("1 (float), 3 (transform)."));

	auto AddEventKey = [&Handler, &Request](int32 Track)
	{
		TSharedPtr<FJsonObject> EventParams = Request();
		EventParams->SetNumberField(TEXT("track"), Track);
		EventParams->SetNumberField(TEXT("section"), 0);
		EventParams->SetNumberField(TEXT("time"), 0);
		EventParams->SetStringField(TEXT("time_unit"), TEXT("display"));
		EventParams->SetStringField(TEXT("function"), TEXT("K2_DestroyActor"));
		return Run(Handler, TEXT("add_event_key"), EventParams);
	};
	TestRefusal(TEXT("add_event_key on the spawn track"), AddEventKey(0), TEXT("spawn"), TEXT("2 (event)."));
	TestRefusal(TEXT("add_event_key on a float track"), AddEventKey(FloatTrack), TEXT("float"), TEXT("2 (event)."));

	for (const int32 Track : { FloatTrack, EventTrack, TransformTrack })
	{
		const FCortexCommandResult Result = AddSection(Track);
		TestTrue(*FString::Printf(TEXT("add_section succeeds on the returned track %d: %s"), Track, *Result.ErrorMessage), Result.bSuccess);
	}

	// Tracks authored outside this domain read back as "other".
	ULevelSequence* Sequence = LoadObject<ULevelSequence>(nullptr, *AssetPath);
	FGuid BindingGuid;
	if (!TestNotNull(TEXT("sequence loads"), Sequence) || !TestTrue(TEXT("binding id parses"), FGuid::Parse(BindingId, BindingGuid)))
	{
		return false;
	}
	UMovieScene* MovieScene = Sequence->GetMovieScene();
	MovieScene->AddTrack(UMovieSceneDoubleTrack::StaticClass(), BindingGuid);
	UMovieSceneTrack* EulerTrack = MovieScene->AddTrack(UMovieSceneEulerTransformTrack::StaticClass(), BindingGuid);
	if (!TestNotNull(TEXT("euler transform track is added"), EulerTrack))
	{
		return false;
	}
	EulerTrack->AddSection(*EulerTrack->CreateNewSection());

	TestRefusal(TEXT("add_section on an unsupported track"), AddSection(4), TEXT("other"), TEXT("1 (float), 2 (event), 3 (transform)."));
	TestEqual(TEXT("no section is created on the unsupported track"), SectionCount(4), 0);

	TSharedPtr<FJsonObject> LocationKey = MakeTransformKey(0, FVector(1, 2, 3), TOptional<FRotator>(), TOptional<FVector>());
	const FCortexCommandResult EulerKeys = SetKeys(5, 0, LocationKey);
	TestTrue(*FString::Printf(TEXT("set_keys still writes an authored transform section: %s"), *EulerKeys.ErrorMessage), EulerKeys.bSuccess);

	const FCortexCommandResult Validation = Run(Handler, TEXT("validate"), ParamsWithPath(AssetPath));
	TestTrue(TEXT("the sequence still validates"), Validation.bSuccess && Validation.Data->GetBoolField(TEXT("valid")));

	TestRefusal(TEXT("set_keys hint with an authored transform track"), SetKeys(0, 0, BoolKey), TEXT("spawn"), TEXT("1 (float), 3 (transform), 5 (other)."));

	// A fade track reads as "float" but its section has no float channel this command can write.
	UMovieSceneTrack* FadeTrack = MovieScene->AddTrack(UMovieSceneFadeTrack::StaticClass());
	if (!TestNotNull(TEXT("fade track is added"), FadeTrack))
	{
		return false;
	}
	FadeTrack->AddSection(*FadeTrack->CreateNewSection());

	TSharedPtr<FJsonObject> FadeParams = Request();
	FadeParams->RemoveField(TEXT("binding"));
	FadeParams->SetNumberField(TEXT("track"), 0);
	FadeParams->SetNumberField(TEXT("section"), 0);
	FadeParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	FadeParams->SetArrayField(TEXT("keys"), { MakeShared<FJsonValueObject>(MakeKey(0, 1.0)) });
	TestRefusal(TEXT("set_keys on a fade track"), Run(Handler, TEXT("set_keys"), FadeParams), TEXT("float"), TEXT("pass binding to target a binding track."));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerCreateReadTest,
	"Cortex.Sequencer.Authoring.CreateRead",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerCreateReadTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_CreateRead"));
	if (!TestNotNull(TEXT("create returns the canonical model"), Created.Get()))
	{
		return false;
	}

	FString AssetPath;
	Created->TryGetStringField(TEXT("asset_path"), AssetPath);
	TestTrue(TEXT("created flag is true"), Created->GetBoolField(TEXT("created")));

	const TSharedPtr<FJsonObject>* DisplayRate = nullptr;
	const TSharedPtr<FJsonObject>* TickResolution = nullptr;
	if (TestTrue(TEXT("display_rate is present"), Created->TryGetObjectField(TEXT("display_rate"), DisplayRate))
		&& TestTrue(TEXT("tick_resolution is present"), Created->TryGetObjectField(TEXT("tick_resolution"), TickResolution)))
	{
		TestEqual(TEXT("display numerator is exact"), static_cast<int32>((*DisplayRate)->GetNumberField(TEXT("numerator"))), 24);
		TestEqual(TEXT("display denominator is exact"), static_cast<int32>((*DisplayRate)->GetNumberField(TEXT("denominator"))), 1);
		TestEqual(TEXT("tick numerator is exact"), static_cast<int32>((*TickResolution)->GetNumberField(TEXT("numerator"))), 24000);
		TestEqual(TEXT("tick denominator is exact"), static_cast<int32>((*TickResolution)->GetNumberField(TEXT("denominator"))), 1);
	}

	const TArray<TSharedPtr<FJsonValue>>* Bindings = nullptr;
	TestTrue(TEXT("new sequence has no bindings"), Created->TryGetArrayField(TEXT("bindings"), Bindings) && Bindings != nullptr && Bindings->Num() == 0);

	const TSharedPtr<FJsonObject> Read = ReadModel(Handler, AssetPath);
	if (TestNotNull(TEXT("get returns the model"), Read.Get()))
	{
		TestEqual(TEXT("read asset path matches"), Read->GetStringField(TEXT("asset_path")), AssetPath);
		TestNotNull(TEXT("read fingerprint is present"), FingerprintOf(Read).Get());
	}

	DeleteSequence(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerTimeExactnessTest,
	"Cortex.Sequencer.Authoring.TimeExactness",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerTimeExactnessTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_Time"), 30, 1, 1000, 1);
	if (!TestNotNull(TEXT("sequence is created"), Created.Get()))
	{
		return false;
	}
	FString AssetPath;
	Created->TryGetStringField(TEXT("asset_path"), AssetPath);
	const TSharedPtr<FJsonObject> Fingerprint = FingerprintOf(Created);
	if (!TestNotNull(TEXT("fingerprint exists"), Fingerprint.Get()))
	{
		DeleteSequence(AssetPath);
		return false;
	}

	TSharedPtr<FJsonObject> BadRange = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	BadRange->SetNumberField(TEXT("start"), 1);
	BadRange->SetNumberField(TEXT("end"), 2);
	BadRange->SetStringField(TEXT("time_unit"), TEXT("display"));
	const FCortexCommandResult BadResult = Run(Handler, TEXT("set_range"), BadRange);
	TestFalse(TEXT("a fractional display-to-tick conversion is refused"), BadResult.bSuccess);
	TestEqual(TEXT("fractional conversion error code"), BadResult.ErrorCode, CortexSequencerErrorCodes::TimeNotRepresentable);

	TSharedPtr<FJsonObject> GoodRange = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	GoodRange->SetNumberField(TEXT("start"), 3);
	GoodRange->SetNumberField(TEXT("end"), 6);
	GoodRange->SetStringField(TEXT("time_unit"), TEXT("display"));
	const FCortexCommandResult GoodResult = Run(Handler, TEXT("set_range"), GoodRange);
	if (TestTrue(TEXT("an exact display range is accepted"), GoodResult.bSuccess))
	{
		const TSharedPtr<FJsonObject>* Range = nullptr;
		TestTrue(TEXT("set_range returns playback_range"), GoodResult.Data->TryGetObjectField(TEXT("playback_range"), Range));
		if (Range != nullptr)
		{
			TestEqual(TEXT("start tick is exact"), static_cast<int32>((*Range)->GetNumberField(TEXT("start_tick"))), 100);
			TestEqual(TEXT("end tick is exact"), static_cast<int32>((*Range)->GetNumberField(TEXT("end_tick"))), 200);
			TestTrue(TEXT("start display is exact"), (*Range)->GetBoolField(TEXT("start_exact")));
		}
	}

	const TSharedPtr<FJsonObject> Current = ReadModel(Handler, AssetPath);
	const TSharedPtr<FJsonObject> CurrentFingerprint = FingerprintOf(Current);
	TSharedPtr<FJsonObject> Overflow = WithFingerprint(ParamsWithPath(AssetPath), CurrentFingerprint);
	Overflow->SetNumberField(TEXT("start"), 2147483646.0);
	Overflow->SetNumberField(TEXT("end"), 2147483647.0);
	Overflow->SetStringField(TEXT("time_unit"), TEXT("display"));
	const FCortexCommandResult OverflowResult = Run(Handler, TEXT("set_range"), Overflow);
	TestFalse(TEXT("an out-of-range display frame is refused"), OverflowResult.bSuccess);
	TestEqual(TEXT("overflow error code"), OverflowResult.ErrorCode, CortexSequencerErrorCodes::TimeNotRepresentable);

	DeleteSequence(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerTransformAuthoringTest,
	"Cortex.Sequencer.Authoring.Transform",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerTransformAuthoringTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_Transform"));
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
	if (!TestTrue(*FString::Printf(TEXT("spawnable binding succeeds: %s"), *BindResult.ErrorMessage), BindResult.bSuccess))
	{
		DeleteSequence(AssetPath);
		return false;
	}
	FString BindingId;
	BindResult.Data->TryGetStringField(TEXT("binding_id"), BindingId);
	TestEqual(TEXT("spawnable kind is reported"), BindResult.Data->GetStringField(TEXT("kind")), FString(TEXT("spawnable")));

	const TSharedPtr<FJsonObject> AfterBinding = ReadModel(Handler, AssetPath);
	Fingerprint = FingerprintOf(AfterBinding);
	const TSharedPtr<FJsonObject> Binding = FirstBinding(AfterBinding);
	if (!TestNotNull(TEXT("binding readback exists"), Binding.Get()))
	{
		DeleteSequence(AssetPath);
		return false;
	}

	TSharedPtr<FJsonObject> TrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	TrackParams->SetStringField(TEXT("binding"), BindingId);
	TrackParams->SetStringField(TEXT("track_type"), TEXT("transform"));
	const FCortexCommandResult TrackResult = Run(Handler, TEXT("add_track"), TrackParams);
	if (!TestTrue(*FString::Printf(TEXT("transform track succeeds: %s"), *TrackResult.ErrorMessage), TrackResult.bSuccess))
	{
		DeleteSequence(AssetPath);
		return false;
	}
	const int32 TrackIndex = static_cast<int32>(TrackResult.Data->GetNumberField(TEXT("track_index")));

	const TSharedPtr<FJsonObject> AfterTrack = ReadModel(Handler, AssetPath);
	Fingerprint = FingerprintOf(AfterTrack);
	const TSharedPtr<FJsonObject> TransformBinding = FirstBinding(AfterTrack);
	TestEqual(TEXT("transform track index is stable"), TrackIndexForType(AfterTrack, TransformBinding, TEXT("transform")), TrackIndex);

	TSharedPtr<FJsonObject> RepeatTrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	RepeatTrackParams->SetStringField(TEXT("binding"), BindingId);
	RepeatTrackParams->SetStringField(TEXT("track_type"), TEXT("transform"));
	const FCortexCommandResult RepeatTrack = Run(Handler, TEXT("add_track"), RepeatTrackParams);
	TestTrue(TEXT("repeated transform track succeeds"), RepeatTrack.bSuccess);
	TestFalse(TEXT("repeated transform track reports no change"), RepeatTrack.Data->GetBoolField(TEXT("changed")));
	TestEqual(TEXT("repeated transform track returns the same index"), static_cast<int32>(RepeatTrack.Data->GetNumberField(TEXT("track_index"))), TrackIndex);

	TSharedPtr<FJsonObject> SectionParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	SectionParams->SetStringField(TEXT("binding"), BindingId);
	SectionParams->SetNumberField(TEXT("track"), TrackIndex);
	SectionParams->SetNumberField(TEXT("start"), 0);
	SectionParams->SetNumberField(TEXT("end"), 48);
	SectionParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	const FCortexCommandResult SectionResult = Run(Handler, TEXT("add_section"), SectionParams);
	if (!TestTrue(*FString::Printf(TEXT("transform section succeeds: %s"), *SectionResult.ErrorMessage), SectionResult.bSuccess))
	{
		DeleteSequence(AssetPath);
		return false;
	}
	const int32 SectionIndex = static_cast<int32>(SectionResult.Data->GetNumberField(TEXT("section_index")));

	const TSharedPtr<FJsonObject> AfterSection = ReadModel(Handler, AssetPath);
	Fingerprint = FingerprintOf(AfterSection);

	TArray<TSharedPtr<FJsonValue>> Keys;
	Keys.Add(MakeShared<FJsonValueObject>(MakeTransformKey(0, TOptional<FVector>(FVector(100, 200, 300)), TOptional<FRotator>(), TOptional<FVector>())));
	Keys.Add(MakeShared<FJsonValueObject>(MakeTransformKey(12, TOptional<FVector>(FVector(110, 210, 310)), TOptional<FRotator>(), TOptional<FVector>())));
	Keys.Add(MakeShared<FJsonValueObject>(MakeTransformKey(24, TOptional<FVector>(FVector(120, 220, 320)), TOptional<FRotator>(), TOptional<FVector>())));

	TSharedPtr<FJsonObject> KeysParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	KeysParams->SetStringField(TEXT("binding"), BindingId);
	KeysParams->SetNumberField(TEXT("track"), TrackIndex);
	KeysParams->SetNumberField(TEXT("section"), SectionIndex);
	KeysParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	KeysParams->SetArrayField(TEXT("keys"), Keys);
	const FCortexCommandResult KeysResult = Run(Handler, TEXT("set_keys"), KeysParams);
	if (!TestTrue(*FString::Printf(TEXT("transform keys succeed: %s"), *KeysResult.ErrorMessage), KeysResult.bSuccess))
	{
		DeleteSequence(AssetPath);
		return false;
	}

	const TSharedPtr<FJsonObject> AfterKeys = ReadModel(Handler, AssetPath);
	Fingerprint = FingerprintOf(AfterKeys);
	const TSharedPtr<FJsonObject> Section = FindSection(AfterKeys, BindingId, TEXT("transform"));
	if (TestNotNull(TEXT("transform section readback exists"), Section.Get()))
	{
		TestEqual(TEXT("section start tick is exact"), static_cast<int32>(Section->GetNumberField(TEXT("start_tick"))), 0);
		TestEqual(TEXT("section end tick is exact"), static_cast<int32>(Section->GetNumberField(TEXT("end_tick"))), 48000);
		const TSharedPtr<FJsonObject> Channel = FindChannel(Section, TEXT("Location.X"));
		if (TestNotNull(TEXT("Location.X channel exists"), Channel.Get()))
		{
			const TArray<TSharedPtr<FJsonValue>>* KeysRead = KeysOf(Channel);
			if (TestNotNull(TEXT("Location.X keys exist"), KeysRead))
			{
				TestEqual(TEXT("Location.X has three keys"), KeysRead->Num(), 3);
				TestEqual(TEXT("first key value is exact"), static_cast<int32>((*KeysRead)[0]->AsObject()->GetNumberField(TEXT("value"))), 100);
				TestEqual(TEXT("first key tick is exact"), static_cast<int32>((*KeysRead)[0]->AsObject()->GetNumberField(TEXT("time_tick"))), 0);
				TestEqual(TEXT("second key display is exact"), static_cast<int32>((*KeysRead)[1]->AsObject()->GetNumberField(TEXT("time_display"))), 12);
				TestEqual(TEXT("third key value is exact"), static_cast<int32>((*KeysRead)[2]->AsObject()->GetNumberField(TEXT("value"))), 120);
			}
		}
	}

	TSharedPtr<FJsonObject> RangeParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	RangeParams->SetNumberField(TEXT("start"), 0);
	RangeParams->SetNumberField(TEXT("end"), 48);
	RangeParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	const FCortexCommandResult RangeResult = Run(Handler, TEXT("set_range"), RangeParams);
	TestTrue(TEXT("playback range succeeds"), RangeResult.bSuccess);

	const TSharedPtr<FJsonObject> Final = ReadModel(Handler, AssetPath);
	const TSharedPtr<FJsonObject>* PlaybackRange = nullptr;
	if (TestTrue(TEXT("playback_range is present"), Final->TryGetObjectField(TEXT("playback_range"), PlaybackRange)))
	{
		TestEqual(TEXT("playback end tick is exact"), static_cast<int32>((*PlaybackRange)->GetNumberField(TEXT("end_tick"))), 48000);
		TestEqual(TEXT("playback end display is exact"), static_cast<int32>((*PlaybackRange)->GetNumberField(TEXT("end_display"))), 48);
	}

	DeleteSequence(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerPropertyTracksTest,
	"Cortex.Sequencer.Authoring.PropertyTracks",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerPropertyTracksTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_Properties"));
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
	FString BindingId;
	BindResult.Data->TryGetStringField(TEXT("binding_id"), BindingId);
	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));

	TSharedPtr<FJsonObject> FloatTrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	FloatTrackParams->SetStringField(TEXT("binding"), BindingId);
	FloatTrackParams->SetStringField(TEXT("track_type"), TEXT("float"));
	FloatTrackParams->SetStringField(TEXT("property"), TEXT("CustomTimeDilation"));
	const FCortexCommandResult FloatTrack = Run(Handler, TEXT("add_track"), FloatTrackParams);
	if (!TestTrue(*FString::Printf(TEXT("float property track succeeds: %s"), *FloatTrack.ErrorMessage), FloatTrack.bSuccess))
	{
		DeleteSequence(AssetPath);
		return false;
	}
	TestEqual(TEXT("float property name is reported"), FloatTrack.Data->GetStringField(TEXT("property_name")), FString(TEXT("CustomTimeDilation")));
	const int32 FloatTrackIndex = static_cast<int32>(FloatTrack.Data->GetNumberField(TEXT("track_index")));

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> FloatSectionParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	FloatSectionParams->SetStringField(TEXT("binding"), BindingId);
	FloatSectionParams->SetNumberField(TEXT("track"), FloatTrackIndex);
	FloatSectionParams->SetNumberField(TEXT("start"), 0);
	FloatSectionParams->SetNumberField(TEXT("end"), 48);
	FloatSectionParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	const FCortexCommandResult FloatSection = Run(Handler, TEXT("add_section"), FloatSectionParams);
	TestTrue(TEXT("float section succeeds"), FloatSection.bSuccess);
	const int32 FloatSectionIndex = static_cast<int32>(FloatSection.Data->GetNumberField(TEXT("section_index")));

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TArray<TSharedPtr<FJsonValue>> FloatKeys;
	FloatKeys.Add(MakeShared<FJsonValueObject>(MakeKey(0, 1.5)));
	FloatKeys.Add(MakeShared<FJsonValueObject>(MakeKey(24, 2.5, TEXT("constant"))));
	TSharedPtr<FJsonObject> FloatKeysParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	FloatKeysParams->SetStringField(TEXT("binding"), BindingId);
	FloatKeysParams->SetNumberField(TEXT("track"), FloatTrackIndex);
	FloatKeysParams->SetNumberField(TEXT("section"), FloatSectionIndex);
	FloatKeysParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	FloatKeysParams->SetArrayField(TEXT("keys"), FloatKeys);
	const FCortexCommandResult FloatKeysResult = Run(Handler, TEXT("set_keys"), FloatKeysParams);
	TestTrue(*FString::Printf(TEXT("float keys succeed: %s"), *FloatKeysResult.ErrorMessage), FloatKeysResult.bSuccess);

	const TSharedPtr<FJsonObject> AfterFloat = ReadModel(Handler, AssetPath);
	const TSharedPtr<FJsonObject> FloatSectionJson = FindSection(AfterFloat, BindingId, TEXT("float"));
	if (TestNotNull(TEXT("float section readback exists"), FloatSectionJson.Get()))
	{
		const TSharedPtr<FJsonObject> Channel = FindChannel(FloatSectionJson, TEXT("value"));
		if (TestNotNull(TEXT("float value channel exists"), Channel.Get()))
		{
			const TArray<TSharedPtr<FJsonValue>>* KeysRead = KeysOf(Channel);
			if (TestNotNull(TEXT("float keys exist"), KeysRead))
			{
				TestEqual(TEXT("float key count is exact"), KeysRead->Num(), 2);
				TestEqual(TEXT("first float value is exact"), (*KeysRead)[0]->AsObject()->GetNumberField(TEXT("value")), 1.5);
				TestEqual(TEXT("second float interp is exact"), (*KeysRead)[1]->AsObject()->GetStringField(TEXT("interp")), FString(TEXT("constant")));
			}
		}
	}

	Fingerprint = FingerprintOf(AfterFloat);
	TSharedPtr<FJsonObject> BoolTrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	BoolTrackParams->SetStringField(TEXT("binding"), BindingId);
	BoolTrackParams->SetStringField(TEXT("track_type"), TEXT("bool"));
	BoolTrackParams->SetStringField(TEXT("property"), TEXT("bHidden"));
	const FCortexCommandResult BoolTrack = Run(Handler, TEXT("add_track"), BoolTrackParams);
	TestTrue(TEXT("bool property track succeeds"), BoolTrack.bSuccess);
	const int32 BoolTrackIndex = static_cast<int32>(BoolTrack.Data->GetNumberField(TEXT("track_index")));

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> BoolSectionParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	BoolSectionParams->SetStringField(TEXT("binding"), BindingId);
	BoolSectionParams->SetNumberField(TEXT("track"), BoolTrackIndex);
	BoolSectionParams->SetNumberField(TEXT("start"), 0);
	BoolSectionParams->SetNumberField(TEXT("end"), 48);
	BoolSectionParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	const FCortexCommandResult BoolSection = Run(Handler, TEXT("add_section"), BoolSectionParams);
	TestTrue(TEXT("bool section succeeds"), BoolSection.bSuccess);

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TArray<TSharedPtr<FJsonValue>> BoolKeys;
	TSharedPtr<FJsonObject> TrueKey = MakeKey(0, 0);
	TrueKey->RemoveField(TEXT("value"));
	TrueKey->SetBoolField(TEXT("value"), true);
	BoolKeys.Add(MakeShared<FJsonValueObject>(TrueKey));
	TSharedPtr<FJsonObject> FalseKey = MakeKey(24, 0);
	FalseKey->RemoveField(TEXT("value"));
	FalseKey->SetBoolField(TEXT("value"), false);
	BoolKeys.Add(MakeShared<FJsonValueObject>(FalseKey));
	TSharedPtr<FJsonObject> BoolKeysParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	BoolKeysParams->SetStringField(TEXT("binding"), BindingId);
	BoolKeysParams->SetNumberField(TEXT("track"), BoolTrackIndex);
	BoolKeysParams->SetNumberField(TEXT("section"), static_cast<int32>(BoolSection.Data->GetNumberField(TEXT("section_index"))));
	BoolKeysParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	BoolKeysParams->SetArrayField(TEXT("keys"), BoolKeys);
	const FCortexCommandResult BoolKeysResult = Run(Handler, TEXT("set_keys"), BoolKeysParams);
	TestTrue(*FString::Printf(TEXT("bool keys succeed: %s"), *BoolKeysResult.ErrorMessage), BoolKeysResult.bSuccess);

	const TSharedPtr<FJsonObject> AfterBool = ReadModel(Handler, AssetPath);
	const TSharedPtr<FJsonObject> BoolSectionJson = FindSection(AfterBool, BindingId, TEXT("bool"));
	if (TestNotNull(TEXT("bool section readback exists"), BoolSectionJson.Get()))
	{
		const TSharedPtr<FJsonObject> Channel = FindChannel(BoolSectionJson, TEXT("value"));
		if (TestNotNull(TEXT("bool value channel exists"), Channel.Get()))
		{
			const TArray<TSharedPtr<FJsonValue>>* KeysRead = KeysOf(Channel);
			if (TestNotNull(TEXT("bool keys exist"), KeysRead))
			{
				TestEqual(TEXT("first bool value is read exactly"), (*KeysRead)[0]->AsObject()->GetBoolField(TEXT("value")), true);
				TestEqual(TEXT("second bool value is read exactly"), (*KeysRead)[1]->AsObject()->GetBoolField(TEXT("value")), false);
			}
		}
	}

	Fingerprint = FingerprintOf(AfterBool);
	TSharedPtr<FJsonObject> DottedTrack = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	DottedTrack->SetStringField(TEXT("binding"), BindingId);
	DottedTrack->SetStringField(TEXT("track_type"), TEXT("float"));
	DottedTrack->SetStringField(TEXT("property"), TEXT("CameraComponent.FieldOfView"));
	const FCortexCommandResult DottedResult = Run(Handler, TEXT("add_track"), DottedTrack);
	TestTrue(*FString::Printf(TEXT("dotted property track succeeds: %s"), *DottedResult.ErrorMessage), DottedResult.bSuccess);
	if (DottedResult.bSuccess)
	{
		TestEqual(TEXT("dotted property name is the leaf"), DottedResult.Data->GetStringField(TEXT("property_name")), FString(TEXT("FieldOfView")));
		TestEqual(TEXT("dotted property path is preserved"), DottedResult.Data->GetStringField(TEXT("property_path")), FString(TEXT("CameraComponent.FieldOfView")));
	}

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> BadDotted = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	BadDotted->SetStringField(TEXT("binding"), BindingId);
	BadDotted->SetStringField(TEXT("track_type"), TEXT("float"));
	BadDotted->SetStringField(TEXT("property"), TEXT("Bogus.CustomTimeDilation"));
	const FCortexCommandResult BadDottedResult = Run(Handler, TEXT("add_track"), BadDotted);
	TestFalse(TEXT("unresolved dotted prefix is refused"), BadDottedResult.bSuccess);
	TestEqual(TEXT("unresolved dotted prefix error code"), BadDottedResult.ErrorCode, CortexErrorCodes::InvalidPropertyPath);

	TSharedPtr<FJsonObject> MissingProperty = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	MissingProperty->SetStringField(TEXT("binding"), BindingId);
	MissingProperty->SetStringField(TEXT("track_type"), TEXT("float"));
	MissingProperty->SetStringField(TEXT("property"), TEXT("NoSuchProperty"));
	const FCortexCommandResult MissingResult = Run(Handler, TEXT("add_track"), MissingProperty);
	TestEqual(TEXT("missing property is refused"), MissingResult.ErrorCode, CortexErrorCodes::PropertyNotFound);

	TSharedPtr<FJsonObject> WrongType = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	WrongType->SetStringField(TEXT("binding"), BindingId);
	WrongType->SetStringField(TEXT("track_type"), TEXT("float"));
	WrongType->SetStringField(TEXT("property"), TEXT("bHidden"));
	const FCortexCommandResult WrongTypeResult = Run(Handler, TEXT("add_track"), WrongType);
	TestEqual(TEXT("wrong property type is refused"), WrongTypeResult.ErrorCode, CortexErrorCodes::TypeMismatch);

	DeleteSequence(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerTransformRotationTest,
	"Cortex.Sequencer.Authoring.TransformRotation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerTransformRotationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_Rotation"));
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
	FString BindingId;
	BindResult.Data->TryGetStringField(TEXT("binding_id"), BindingId);
	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));

	TSharedPtr<FJsonObject> TrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	TrackParams->SetStringField(TEXT("binding"), BindingId);
	TrackParams->SetStringField(TEXT("track_type"), TEXT("transform"));
	const FCortexCommandResult TrackResult = Run(Handler, TEXT("add_track"), TrackParams);
	const int32 TrackIndex = static_cast<int32>(TrackResult.Data->GetNumberField(TEXT("track_index")));
	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));

	TSharedPtr<FJsonObject> SectionParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	SectionParams->SetStringField(TEXT("binding"), BindingId);
	SectionParams->SetNumberField(TEXT("track"), TrackIndex);
	SectionParams->SetNumberField(TEXT("start"), 0);
	SectionParams->SetNumberField(TEXT("end"), 48);
	SectionParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	const FCortexCommandResult SectionResult = Run(Handler, TEXT("add_section"), SectionParams);
	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));

	TArray<TSharedPtr<FJsonValue>> Keys;
	Keys.Add(MakeShared<FJsonValueObject>(MakeTransformKey(0, TOptional<FVector>(), TOptional<FRotator>(FRotator(10, 20, 30)), TOptional<FVector>())));
	Keys.Add(MakeShared<FJsonValueObject>(MakeTransformKey(24, TOptional<FVector>(), TOptional<FRotator>(FRotator(20, 30, 40)), TOptional<FVector>())));
	TSharedPtr<FJsonObject> KeysParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	KeysParams->SetStringField(TEXT("binding"), BindingId);
	KeysParams->SetNumberField(TEXT("track"), TrackIndex);
	KeysParams->SetNumberField(TEXT("section"), static_cast<int32>(SectionResult.Data->GetNumberField(TEXT("section_index"))));
	KeysParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	KeysParams->SetArrayField(TEXT("keys"), Keys);
	const FCortexCommandResult KeysResult = Run(Handler, TEXT("set_keys"), KeysParams);
	TestTrue(*FString::Printf(TEXT("rotation keys succeed: %s"), *KeysResult.ErrorMessage), KeysResult.bSuccess);

	const TSharedPtr<FJsonObject> Model = ReadModel(Handler, AssetPath);
	const TSharedPtr<FJsonObject> Section = FindSection(Model, BindingId, TEXT("transform"));
	if (TestNotNull(TEXT("transform section readback exists"), Section.Get()))
	{
		const TSharedPtr<FJsonObject> Pitch = FindChannel(Section, TEXT("Rotation.Y"));
		const TSharedPtr<FJsonObject> Yaw = FindChannel(Section, TEXT("Rotation.Z"));
		const TSharedPtr<FJsonObject> Roll = FindChannel(Section, TEXT("Rotation.X"));
		if (TestNotNull(TEXT("pitch channel exists"), Pitch.Get())
			&& TestNotNull(TEXT("yaw channel exists"), Yaw.Get())
			&& TestNotNull(TEXT("roll channel exists"), Roll.Get()))
		{
			TestEqual(TEXT("pitch maps to Rotation.Y"), static_cast<int32>((*KeysOf(Pitch))[0]->AsObject()->GetNumberField(TEXT("value"))), 10);
			TestEqual(TEXT("yaw maps to Rotation.Z"), static_cast<int32>((*KeysOf(Yaw))[0]->AsObject()->GetNumberField(TEXT("value"))), 20);
			TestEqual(TEXT("roll maps to Rotation.X"), static_cast<int32>((*KeysOf(Roll))[0]->AsObject()->GetNumberField(TEXT("value"))), 30);
		}
	}

	DeleteSequence(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerMasterTracksTest,
	"Cortex.Sequencer.Authoring.MasterTracks",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerMasterTracksTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_Master"));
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
	FString BindingId;
	BindResult.Data->TryGetStringField(TEXT("binding_id"), BindingId);
	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));

	TSharedPtr<FJsonObject> CameraTrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	CameraTrackParams->SetStringField(TEXT("track_type"), TEXT("camera_cut"));
	const FCortexCommandResult CameraTrack = Run(Handler, TEXT("add_track"), CameraTrackParams);
	if (!TestTrue(*FString::Printf(TEXT("camera_cut track succeeds: %s"), *CameraTrack.ErrorMessage), CameraTrack.bSuccess))
	{
		DeleteSequence(AssetPath);
		return false;
	}
	TestEqual(TEXT("camera_cut is virtual master index 0"), static_cast<int32>(CameraTrack.Data->GetNumberField(TEXT("track_index"))), 0);

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> CameraSectionParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	CameraSectionParams->SetNumberField(TEXT("track"), 0);
	CameraSectionParams->SetNumberField(TEXT("start"), 0);
	CameraSectionParams->SetNumberField(TEXT("end"), 48);
	CameraSectionParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	CameraSectionParams->SetStringField(TEXT("camera_binding"), BindingId);
	const FCortexCommandResult CameraSection = Run(Handler, TEXT("add_section"), CameraSectionParams);
	if (!TestTrue(*FString::Printf(TEXT("camera_cut section succeeds: %s"), *CameraSection.ErrorMessage), CameraSection.bSuccess))
	{
		DeleteSequence(AssetPath);
		return false;
	}

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> AudioTrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	AudioTrackParams->SetStringField(TEXT("track_type"), TEXT("audio"));
	const FCortexCommandResult AudioTrack = Run(Handler, TEXT("add_track"), AudioTrackParams);
	if (!TestTrue(*FString::Printf(TEXT("audio track succeeds: %s"), *AudioTrack.ErrorMessage), AudioTrack.bSuccess))
	{
		DeleteSequence(AssetPath);
		return false;
	}
	TestEqual(TEXT("audio track follows camera_cut in the virtual master list"), static_cast<int32>(AudioTrack.Data->GetNumberField(TEXT("track_index"))), 1);

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> AudioSectionParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	AudioSectionParams->SetNumberField(TEXT("track"), 1);
	AudioSectionParams->SetNumberField(TEXT("start"), 0);
	AudioSectionParams->SetNumberField(TEXT("end"), 48);
	AudioSectionParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	const FCortexCommandResult AudioSection = Run(Handler, TEXT("add_section"), AudioSectionParams);
	TestTrue(TEXT("audio section succeeds without a sound"), AudioSection.bSuccess);

	const TSharedPtr<FJsonObject> AfterTracks = ReadModel(Handler, AssetPath);
	const TArray<TSharedPtr<FJsonValue>>* Sections = nullptr;
	bool bFoundCameraSection = false;
	bool bFoundAudioSection = false;
	if (TestTrue(TEXT("sections readback exists"), AfterTracks->TryGetArrayField(TEXT("sections"), Sections) && Sections != nullptr))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Sections)
		{
			const TSharedPtr<FJsonObject> Section = Value.IsValid() ? Value->AsObject() : nullptr;
			FString TrackType;
			if (!Section.IsValid() || !Section->TryGetStringField(TEXT("track_type"), TrackType))
			{
				continue;
			}
			if (TrackType == TEXT("camera_cut"))
			{
				bFoundCameraSection = true;
				TestEqual(TEXT("camera binding is read exactly"), Section->GetStringField(TEXT("camera_binding_id")), BindingId);
			}
			else if (TrackType == TEXT("audio"))
			{
				bFoundAudioSection = true;
				TestFalse(TEXT("audio section has no sound yet"), Section->HasField(TEXT("sound_asset")));
			}
		}
	}
	TestTrue(TEXT("camera_cut section is reported"), bFoundCameraSection);
	TestTrue(TEXT("audio section is reported"), bFoundAudioSection);

	TSharedPtr<FJsonObject> ValidateParams = ParamsWithPath(AssetPath);
	const FCortexCommandResult ValidateResult = Run(Handler, TEXT("validate"), ValidateParams);
	TestTrue(TEXT("validation succeeds"), ValidateResult.bSuccess);
	if (ValidateResult.bSuccess)
	{
		const TArray<TSharedPtr<FJsonValue>>* Warnings = nullptr;
		bool bFoundAudioWarning = false;
		if (ValidateResult.Data->TryGetArrayField(TEXT("warnings"), Warnings) && Warnings != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Warnings)
			{
				const TSharedPtr<FJsonObject> Warning = Value.IsValid() ? Value->AsObject() : nullptr;
				FString Code;
				if (Warning.IsValid() && Warning->TryGetStringField(TEXT("code"), Code) && Code == TEXT("AUDIO_SECTION_NO_SOUND"))
				{
					bFoundAudioWarning = true;
				}
			}
		}
		TestTrue(TEXT("validation reports the missing audio"), bFoundAudioWarning);
	}

	DeleteSequence(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerFingerprintTest,
	"Cortex.Sequencer.Authoring.Fingerprint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerFingerprintTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_Fingerprint"));
	if (!TestNotNull(TEXT("sequence is created"), Created.Get()))
	{
		return false;
	}
	FString AssetPath;
	Created->TryGetStringField(TEXT("asset_path"), AssetPath);
	const TSharedPtr<FJsonObject> OriginalFingerprint = FingerprintOf(Created);
	if (!TestNotNull(TEXT("original fingerprint exists"), OriginalFingerprint.Get()))
	{
		DeleteSequence(AssetPath);
		return false;
	}
	TestTrue(TEXT("unsaved creation reports a dirty package"), Created->GetObjectField(TEXT("fingerprint"))->GetBoolField(TEXT("is_dirty")));

	TSharedPtr<FJsonObject> FirstWrite = WithFingerprint(ParamsWithPath(AssetPath), OriginalFingerprint);
	FirstWrite->SetStringField(TEXT("track_type"), TEXT("camera_cut"));
	const FCortexCommandResult FirstResult = Run(Handler, TEXT("add_track"), FirstWrite);
	TestTrue(TEXT("a write with the current fingerprint succeeds"), FirstResult.bSuccess);

	TSharedPtr<FJsonObject> StaleWrite = WithFingerprint(ParamsWithPath(AssetPath), OriginalFingerprint);
	StaleWrite->SetStringField(TEXT("track_type"), TEXT("audio"));
	const FCortexCommandResult StaleResult = Run(Handler, TEXT("add_track"), StaleWrite);
	TestFalse(TEXT("a write with a stale fingerprint is refused"), StaleResult.bSuccess);
	TestEqual(TEXT("stale fingerprint error code"), StaleResult.ErrorCode, CortexErrorCodes::StalePrecondition);
	if (TestNotNull(TEXT("stale refusal carries details"), StaleResult.ErrorDetails.Get()))
	{
		const TSharedPtr<FJsonObject>* Current = nullptr;
		TestTrue(TEXT("stale refusal carries the current fingerprint"), StaleResult.ErrorDetails->TryGetObjectField(TEXT("current_fingerprint"), Current));
	}

	TSharedPtr<FJsonObject> PartialFingerprint = MakeShared<FJsonObject>();
	for (const auto& Pair : OriginalFingerprint->Values)
	{
		PartialFingerprint->SetField(Pair.Key, Pair.Value);
	}
	PartialFingerprint->RemoveField(TEXT("compiled_signature_crc"));
	TSharedPtr<FJsonObject> PartialWrite = WithFingerprint(ParamsWithPath(AssetPath), PartialFingerprint);
	PartialWrite->SetStringField(TEXT("track_type"), TEXT("audio"));
	const FCortexCommandResult PartialResult = Run(Handler, TEXT("add_track"), PartialWrite);
	TestFalse(TEXT("a partial fingerprint is refused"), PartialResult.bSuccess);
	TestEqual(TEXT("partial fingerprint error code"), PartialResult.ErrorCode, CortexErrorCodes::InvalidField);

	DeleteSequence(AssetPath);
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerActorBindingTest,
	"Cortex.Sequencer.Authoring.ActorBinding",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerActorBindingTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_ActorBinding"));
	if (!TestNotNull(TEXT("sequence is created"), Created.Get()))
	{
		return false;
	}
	FString AssetPath;
	Created->TryGetStringField(TEXT("asset_path"), AssetPath);
	TSharedPtr<FJsonObject> Fingerprint = FingerprintOf(Created);

	UWorld* World = GEditor != nullptr ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!TestNotNull(TEXT("editor world is available"), World))
	{
		DeleteSequence(AssetPath);
		return false;
	}

	const FString Label = FString::Printf(TEXT("SeqActor_%s"), *MakeSuffix());
	FActorSpawnParameters SpawnParameters;
	SpawnParameters.Name = FName(*Label);
	SpawnParameters.ObjectFlags |= RF_Transient;
	AActor* Actor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SpawnParameters);
	if (!TestNotNull(TEXT("test actor is placed"), Actor))
	{
		DeleteSequence(AssetPath);
		return false;
	}
	Actor->SetActorLabel(Label);

	TSharedPtr<FJsonObject> BindParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	BindParams->SetStringField(TEXT("actor"), Label);
	const FCortexCommandResult BindResult = Run(Handler, TEXT("add_binding"), BindParams);
	if (!TestTrue(*FString::Printf(TEXT("actor binding succeeds: %s"), *BindResult.ErrorMessage), BindResult.bSuccess))
	{
		World->DestroyActor(Actor);
		DeleteSequence(AssetPath);
		return false;
	}
	const FString BindingId = BindResult.Data->GetStringField(TEXT("binding_id"));
	TestEqual(TEXT("actor binding kind is possessable"), BindResult.Data->GetStringField(TEXT("kind")), FString(TEXT("possessable")));
	TestTrue(TEXT("new actor binding reports a change"), BindResult.Data->GetBoolField(TEXT("changed")));

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> RepeatParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	RepeatParams->SetStringField(TEXT("actor"), Label);
	const FCortexCommandResult RepeatResult = Run(Handler, TEXT("add_binding"), RepeatParams);
	TestTrue(TEXT("re-binding the same actor succeeds"), RepeatResult.bSuccess);
	TestFalse(TEXT("re-binding the same actor reports no change"), RepeatResult.Data->GetBoolField(TEXT("changed")));
	TestEqual(TEXT("re-binding returns the same binding id"), RepeatResult.Data->GetStringField(TEXT("binding_id")), BindingId);

	TSharedPtr<FJsonObject> RenameParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	RenameParams->SetStringField(TEXT("actor"), Label);
	RenameParams->SetStringField(TEXT("name"), TEXT("RenamedWhileIdle"));
	const FCortexCommandResult RenameResult = Run(Handler, TEXT("add_binding"), RenameParams);
	TestFalse(TEXT("renaming an existing binding during a no-op bind is refused"), RenameResult.bSuccess);
	TestEqual(TEXT("no-op rename error code"), RenameResult.ErrorCode, CortexErrorCodes::NameCollision);

	World->DestroyActor(Actor);
	DeleteSequence(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerSharedLabelBindingTest,
	"Cortex.Sequencer.Authoring.SharedLabelBindingIsRefused",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerSharedLabelBindingTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_SharedLabel"));
	if (!TestNotNull(TEXT("sequence is created"), Created.Get()))
	{
		return false;
	}
	FString AssetPath;
	Created->TryGetStringField(TEXT("asset_path"), AssetPath);

	UWorld* World = GEditor != nullptr ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!TestNotNull(TEXT("editor world is available"), World))
	{
		DeleteSequence(AssetPath);
		return false;
	}

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.ObjectFlags |= RF_Transient;
	AActor* First = World->SpawnActor<AActor>(SpawnParameters);
	AActor* Second = World->SpawnActor<AActor>(SpawnParameters);
	ON_SCOPE_EXIT
	{
		if (First)
		{
			World->DestroyActor(First);
		}
		if (Second)
		{
			World->DestroyActor(Second);
		}
		DeleteSequence(AssetPath);
	};
	if (!TestNotNull(TEXT("first actor"), First) || !TestNotNull(TEXT("second actor"), Second))
	{
		return false;
	}
	const FString Label = FString::Printf(TEXT("SeqShared_%s"), *MakeSuffix());
	First->SetActorLabel(Label);
	Second->SetActorLabel(Label);

	TSharedPtr<FJsonObject> BindParams = WithFingerprint(ParamsWithPath(AssetPath), FingerprintOf(Created));
	BindParams->SetStringField(TEXT("actor"), Label);
	const FCortexCommandResult Result = Run(Handler, TEXT("add_binding"), BindParams);
	TestFalse(TEXT("a shared label is not bound"), Result.bSuccess);
	TestEqual(TEXT("error code"), Result.ErrorCode, CortexErrorCodes::AmbiguousActor);

	const TArray<TSharedPtr<FJsonValue>>* Matches = nullptr;
	if (TestTrue(TEXT("the error lists the matches"),
		Result.ErrorDetails.IsValid() && Result.ErrorDetails->TryGetArrayField(TEXT("matches"), Matches)))
	{
		TArray<FString> Paths;
		for (const TSharedPtr<FJsonValue>& Match : *Matches)
		{
			Paths.Add(Match->AsString());
		}
		TestEqual(TEXT("match count"), Paths.Num(), 2);
		TestTrue(TEXT("first path listed"), Paths.Contains(First->GetPathName()));
		TestTrue(TEXT("second path listed"), Paths.Contains(Second->GetPathName()));
	}
	return true;
}
