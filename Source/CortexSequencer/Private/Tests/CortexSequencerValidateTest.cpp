#include "Misc/AutomationTest.h"

#include "CortexSequencerCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "LevelSequence.h"
#include "MovieScene.h"
#include "MovieSceneBinding.h"
#include "MovieSceneTrack.h"
#include "Operations/CortexSequencerTypes.h"
#include "Sections/MovieSceneEventTriggerSection.h"
#include "Tests/CortexSequencerTestUtils.h"
#include "Tracks/MovieSceneEventTrack.h"
#include "UObject/Package.h"

namespace
{
using namespace CortexSequencerTest;

bool HasFinding(
	const TSharedPtr<FJsonObject>& Result,
	const TCHAR* ArrayField,
	const TCHAR* Code)
{
	const TArray<TSharedPtr<FJsonValue>>* Findings = nullptr;
	if (!Result.IsValid() || !Result->TryGetArrayField(ArrayField, Findings) || Findings == nullptr)
	{
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Findings)
	{
		const TSharedPtr<FJsonObject> Finding = Value.IsValid() ? Value->AsObject() : nullptr;
		FString Candidate;
		if (Finding.IsValid() && Finding->TryGetStringField(TEXT("code"), Candidate) && Candidate == Code)
		{
			return true;
		}
	}
	return false;
}

TSharedPtr<FJsonObject> AddCameraBinding(
	FAutomationTestBase& Test,
	FCortexSequencerCommandHandler& Handler,
	const FString& AssetPath)
{
	TSharedPtr<FJsonObject> Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> BindParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	BindParams->SetStringField(TEXT("spawnable"), TEXT("/Script/Engine.CameraActor"));
	FCortexCommandResult BindResult = Run(Handler, TEXT("add_binding"), BindParams);
	Test.TestTrue(TEXT("spawnable binding succeeds"), BindResult.bSuccess);
	return FingerprintOf(ReadModel(Handler, AssetPath));
}

int32 AddTransformSection(
	FAutomationTestBase& Test,
	FCortexSequencerCommandHandler& Handler,
	const FString& AssetPath,
	const FString& BindingId,
	const TCHAR* TimeUnit,
	double Start,
	double End)
{
	TSharedPtr<FJsonObject> Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> TrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	TrackParams->SetStringField(TEXT("binding"), BindingId);
	TrackParams->SetStringField(TEXT("track_type"), TEXT("transform"));
	FCortexCommandResult TrackResult = Run(Handler, TEXT("add_track"), TrackParams);
	Test.TestTrue(TEXT("transform track succeeds"), TrackResult.bSuccess);
	const int32 TrackIndex = static_cast<int32>(TrackResult.Data->GetNumberField(TEXT("track_index")));

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> SectionParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	SectionParams->SetStringField(TEXT("binding"), BindingId);
	SectionParams->SetNumberField(TEXT("track"), TrackIndex);
	SectionParams->SetNumberField(TEXT("start"), Start);
	SectionParams->SetNumberField(TEXT("end"), End);
	SectionParams->SetStringField(TEXT("time_unit"), TimeUnit);
	FCortexCommandResult SectionResult = Run(Handler, TEXT("add_section"), SectionParams);
	Test.TestTrue(TEXT("transform section succeeds"), SectionResult.bSuccess);
	return TrackIndex;
}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerValidateKeyRangeTest,
	"Cortex.Sequencer.Validate.KeyRange",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerValidateKeyRangeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_ValidateRange"));
	if (!TestNotNull(TEXT("sequence is created"), Created.Get()))
	{
		return false;
	}
	FString AssetPath;
	Created->TryGetStringField(TEXT("asset_path"), AssetPath);
	AddCameraBinding(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> Model = ReadModel(Handler, AssetPath);
	const TArray<TSharedPtr<FJsonValue>>* Bindings = nullptr;
	Model->TryGetArrayField(TEXT("bindings"), Bindings);
	FString BindingId = Bindings != nullptr && Bindings->Num() > 0
		? (*Bindings)[0]->AsObject()->GetStringField(TEXT("binding_id"))
		: FString();
	const int32 TrackIndex = AddTransformSection(*this, Handler, AssetPath, BindingId, TEXT("display"), 0, 48);

	TSharedPtr<FJsonObject> Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TArray<TSharedPtr<FJsonValue>> KeyValues;
	KeyValues.Add(MakeShared<FJsonValueObject>(MakeTransformKey(48, TOptional<FVector>(FVector(1, 2, 3)), TOptional<FRotator>(), TOptional<FVector>())));
	TSharedPtr<FJsonObject> KeysParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	KeysParams->SetStringField(TEXT("binding"), BindingId);
	KeysParams->SetNumberField(TEXT("track"), TrackIndex);
	KeysParams->SetNumberField(TEXT("section"), 0);
	KeysParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	KeysParams->SetArrayField(TEXT("keys"), KeyValues);
	FCortexCommandResult KeysResult = Run(Handler, TEXT("set_keys"), KeysParams);
	TestTrue(TEXT("key at the exclusive end is written"), KeysResult.bSuccess);

	FCortexCommandResult ValidateResult = Run(Handler, TEXT("validate"), ParamsWithPath(AssetPath));
	if (TestTrue(TEXT("validation succeeds"), ValidateResult.bSuccess))
	{
		TestFalse(TEXT("validation reports the range as invalid"), ValidateResult.Data->GetBoolField(TEXT("valid")));
		TestTrue(TEXT("the key outside the section is reported"), HasFinding(ValidateResult.Data, TEXT("errors"), TEXT("KEY_OUTSIDE_SECTION")));
	}

	DeleteSequence(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerValidateSubFrameTest,
	"Cortex.Sequencer.Validate.SubFrame",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerValidateSubFrameTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_ValidateSubFrame"), 30, 1, 1000, 1);
	if (!TestNotNull(TEXT("sequence is created"), Created.Get()))
	{
		return false;
	}
	FString AssetPath;
	Created->TryGetStringField(TEXT("asset_path"), AssetPath);
	AddCameraBinding(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> Model = ReadModel(Handler, AssetPath);
	const TArray<TSharedPtr<FJsonValue>>* Bindings = nullptr;
	Model->TryGetArrayField(TEXT("bindings"), Bindings);
	FString BindingId = Bindings != nullptr && Bindings->Num() > 0
		? (*Bindings)[0]->AsObject()->GetStringField(TEXT("binding_id"))
		: FString();

	// A float track gives a simple channel for a deliberately unaligned tick key.
	TSharedPtr<FJsonObject> Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> TrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	TrackParams->SetStringField(TEXT("binding"), BindingId);
	TrackParams->SetStringField(TEXT("track_type"), TEXT("float"));
	TrackParams->SetStringField(TEXT("property"), TEXT("CustomTimeDilation"));
	FCortexCommandResult TrackResult = Run(Handler, TEXT("add_track"), TrackParams);
	const int32 TrackIndex = static_cast<int32>(TrackResult.Data->GetNumberField(TEXT("track_index")));

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> SectionParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	SectionParams->SetStringField(TEXT("binding"), BindingId);
	SectionParams->SetNumberField(TEXT("track"), TrackIndex);
	SectionParams->SetNumberField(TEXT("start"), 0);
	SectionParams->SetNumberField(TEXT("end"), 1000);
	SectionParams->SetStringField(TEXT("time_unit"), TEXT("tick"));
	FCortexCommandResult SectionResult = Run(Handler, TEXT("add_section"), SectionParams);
	const int32 SectionIndex = static_cast<int32>(SectionResult.Data->GetNumberField(TEXT("section_index")));

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TArray<TSharedPtr<FJsonValue>> KeyValues;
	KeyValues.Add(MakeShared<FJsonValueObject>(MakeKey(1, 2.5)));
	TSharedPtr<FJsonObject> KeysParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	KeysParams->SetStringField(TEXT("binding"), BindingId);
	KeysParams->SetNumberField(TEXT("track"), TrackIndex);
	KeysParams->SetNumberField(TEXT("section"), SectionIndex);
	KeysParams->SetStringField(TEXT("time_unit"), TEXT("tick"));
	KeysParams->SetArrayField(TEXT("keys"), KeyValues);
	FCortexCommandResult KeysResult = Run(Handler, TEXT("set_keys"), KeysParams);
	TestTrue(TEXT("unaligned tick key is written"), KeysResult.bSuccess);

	FCortexCommandResult ValidateResult = Run(Handler, TEXT("validate"), ParamsWithPath(AssetPath));
	if (TestTrue(TEXT("validation succeeds"), ValidateResult.bSuccess))
	{
		TestTrue(TEXT("a sub-frame key is a warning, not an error"), ValidateResult.Data->GetBoolField(TEXT("valid")));
		TestTrue(TEXT("the sub-frame key is reported"), HasFinding(ValidateResult.Data, TEXT("warnings"), TEXT("SUB_FRAME_KEY")));
	}

	DeleteSequence(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerValidateCameraCutTest,
	"Cortex.Sequencer.Validate.CameraCut",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerValidateCameraCutTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_ValidateCamera"));
	if (!TestNotNull(TEXT("sequence is created"), Created.Get()))
	{
		return false;
	}
	FString AssetPath;
	Created->TryGetStringField(TEXT("asset_path"), AssetPath);

	TSharedPtr<FJsonObject> Fingerprint = FingerprintOf(Created);
	TSharedPtr<FJsonObject> TrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	TrackParams->SetStringField(TEXT("track_type"), TEXT("camera_cut"));
	FCortexCommandResult TrackResult = Run(Handler, TEXT("add_track"), TrackParams);
	TestTrue(TEXT("camera_cut track succeeds"), TrackResult.bSuccess);

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> SectionParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	SectionParams->SetNumberField(TEXT("track"), 0);
	SectionParams->SetNumberField(TEXT("start"), 0);
	SectionParams->SetNumberField(TEXT("end"), 48);
	SectionParams->SetStringField(TEXT("time_unit"), TEXT("display"));
	FCortexCommandResult SectionResult = Run(Handler, TEXT("add_section"), SectionParams);
	TestTrue(TEXT("camera_cut section without a binding is written"), SectionResult.bSuccess);

	FCortexCommandResult ValidateResult = Run(Handler, TEXT("validate"), ParamsWithPath(AssetPath));
	if (TestTrue(TEXT("validation succeeds"), ValidateResult.bSuccess))
	{
		TestFalse(TEXT("validation reports the camera-cut binding as invalid"), ValidateResult.Data->GetBoolField(TEXT("valid")));
		TestTrue(TEXT("the invalid camera binding is reported"), HasFinding(ValidateResult.Data, TEXT("errors"), TEXT("CAMERA_CUT_BINDING_INVALID")));
	}

	DeleteSequence(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexSequencerValidateDuplicateEventTest,
	"Cortex.Sequencer.Validate.DuplicateEvent",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexSequencerValidateDuplicateEventTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexSequencerCommandHandler Handler;
	const TSharedPtr<FJsonObject> Created = CreateSequence(*this, Handler, TEXT("LS_ValidateDuplicate"));
	if (!TestNotNull(TEXT("sequence is created"), Created.Get()))
	{
		return false;
	}
	FString AssetPath;
	Created->TryGetStringField(TEXT("asset_path"), AssetPath);
	AddCameraBinding(*this, Handler, AssetPath);
	const TSharedPtr<FJsonObject> Model = ReadModel(Handler, AssetPath);
	const TArray<TSharedPtr<FJsonValue>>* Bindings = nullptr;
	Model->TryGetArrayField(TEXT("bindings"), Bindings);
	FString BindingId = Bindings != nullptr && Bindings->Num() > 0
		? (*Bindings)[0]->AsObject()->GetStringField(TEXT("binding_id"))
		: FString();

	TSharedPtr<FJsonObject> Fingerprint = FingerprintOf(Model);
	TSharedPtr<FJsonObject> TrackParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	TrackParams->SetStringField(TEXT("binding"), BindingId);
	TrackParams->SetStringField(TEXT("track_type"), TEXT("event"));
	FCortexCommandResult TrackResult = Run(Handler, TEXT("add_track"), TrackParams);
	const int32 TrackIndex = static_cast<int32>(TrackResult.Data->GetNumberField(TEXT("track_index")));

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> SectionParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	SectionParams->SetStringField(TEXT("binding"), BindingId);
	SectionParams->SetNumberField(TEXT("track"), TrackIndex);
	SectionParams->SetNumberField(TEXT("start"), 0);
	SectionParams->SetNumberField(TEXT("end"), 100);
	SectionParams->SetStringField(TEXT("time_unit"), TEXT("tick"));
	FCortexCommandResult SectionResult = Run(Handler, TEXT("add_section"), SectionParams);
	const int32 SectionIndex = static_cast<int32>(SectionResult.Data->GetNumberField(TEXT("section_index")));

	Fingerprint = FingerprintOf(ReadModel(Handler, AssetPath));
	TSharedPtr<FJsonObject> EventParams = WithFingerprint(ParamsWithPath(AssetPath), Fingerprint);
	EventParams->SetStringField(TEXT("binding"), BindingId);
	EventParams->SetNumberField(TEXT("track"), TrackIndex);
	EventParams->SetNumberField(TEXT("section"), SectionIndex);
	EventParams->SetNumberField(TEXT("time"), 50);
	EventParams->SetStringField(TEXT("time_unit"), TEXT("tick"));
	EventParams->SetStringField(TEXT("function"), TEXT("K2_DestroyActor"));
	FCortexCommandResult EventResult = Run(Handler, TEXT("add_event_key"), EventParams);
	if (!TestTrue(*FString::Printf(TEXT("event key succeeds: %s"), *EventResult.ErrorMessage), EventResult.bSuccess))
	{
		DeleteSequence(AssetPath);
		return false;
	}

	// Insert a second key at the same time directly; the command refuses duplicates.
	ULevelSequence* Sequence = LoadObject<ULevelSequence>(nullptr, *AssetPath);
	if (TestNotNull(TEXT("sequence loads for the duplicate injection"), Sequence))
	{
		UMovieScene* MovieScene = Sequence->GetMovieScene();
		FGuid BindingGuid;
		FGuid::Parse(BindingId, BindingGuid);
		const FMovieSceneBinding* Binding = MovieScene->FindBinding(BindingGuid);
		if (TestNotNull(TEXT("event binding is found"), Binding)
			&& TestTrue(TEXT("event track exists"), Binding->GetTracks().IsValidIndex(TrackIndex)))
		{
			UMovieSceneEventTrack* EventTrack = Cast<UMovieSceneEventTrack>(Binding->GetTracks()[TrackIndex]);
			if (TestNotNull(TEXT("event track type is correct"), EventTrack)
				&& TestTrue(TEXT("event section exists"), EventTrack->GetAllSections().IsValidIndex(SectionIndex)))
			{
				UMovieSceneEventTriggerSection* EventSection = Cast<UMovieSceneEventTriggerSection>(EventTrack->GetAllSections()[SectionIndex]);
				if (TestNotNull(TEXT("event section type is correct"), EventSection))
				{
					FMovieSceneEvent Duplicate;
					EventSection->EventChannel.GetData().AddKey(FFrameNumber(50), Duplicate);
				}
			}
		}
	}

	FCortexCommandResult ValidateResult = Run(Handler, TEXT("validate"), ParamsWithPath(AssetPath));
	if (TestTrue(TEXT("validation succeeds"), ValidateResult.bSuccess))
	{
		TestFalse(TEXT("validation reports the duplicate as invalid"), ValidateResult.Data->GetBoolField(TEXT("valid")));
		TestTrue(TEXT("the duplicate key is reported"), HasFinding(ValidateResult.Data, TEXT("errors"), TEXT("DUPLICATE_KEY")));
	}

	DeleteSequence(AssetPath);
	return true;
}
