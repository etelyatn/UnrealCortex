#include "Misc/AutomationTest.h"

#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Animation/SkeletalMeshActor.h"
#include "Channels/MovieSceneChannelProxy.h"
#include "Channels/MovieSceneFloatChannel.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "EngineUtils.h"
#include "EdGraphSchema_K2.h"
#include "K2Node_Knot.h"
#include "Operations/CortexSequencerEventEndpoint.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "MovieSceneSpawnableAnnotation.h"
#include "Sections/MovieSceneEventTriggerSection.h"
#include "Tracks/MovieSceneMaterialTrack.h"
#include "Components/AudioComponent.h"
#include "Components/DecalComponent.h"
#include "Engine/DecalActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "CortexSequencerCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "LevelSequence.h"
#include "LevelSequenceActor.h"
#include "LevelSequencePlayer.h"
#include "Misc/EngineVersionComparison.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "MovieScene.h"
#include "PackageTools.h"
#include "Sections/MovieSceneSubSection.h"
#include "Variants/MovieSceneTimeWarpVariantPayloads.h"
#include "Sound/SoundAttenuation.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "Tests/CortexSequencerTestUtils.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "CortexTestRetire.h"

namespace
{
using namespace CortexSequencerTest;

/** One authored sequence; every guarded write reads the current fingerprint first. */
struct FDepthFixture
{
	FAutomationTestBase& Test;
	FCortexSequencerCommandHandler Handler;
	FString AssetPath;

	FDepthFixture(FAutomationTestBase& InTest, const TCHAR* Name, int32 DisplayNumerator = 24, int32 DisplayDenominator = 1)
		: Test(InTest)
	{
		const TSharedPtr<FJsonObject> Created =
			CreateSequence(Test, Handler, Name, DisplayNumerator, DisplayDenominator);
		if (Created.IsValid())
		{
			Created->TryGetStringField(TEXT("asset_path"), AssetPath);
		}
	}

	~FDepthFixture()
	{
		ULevelSequence* Sequence = LoadSequence();
		if (Sequence != nullptr && GEditor != nullptr)
		{
			GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->CloseAllEditorsForAsset(Sequence);
		}
		const FString Filename = FPackageName::LongPackageNameToFilename(
			FPackageName::ObjectPathToPackageName(AssetPath), FPackageName::GetAssetPackageExtension());
		if (Sequence != nullptr && IFileManager::Get().FileExists(*Filename))
		{
			// Only the persistence test saves. Unloading releases the loader's hold on the file.
			FAssetRegistryModule::AssetDeleted(Sequence);
			UPackageTools::UnloadPackages({Sequence->GetPackage()});
			Test.TestTrue(TEXT("saved test asset is removed"), IFileManager::Get().Delete(*Filename, false, false, true));
			return;
		}
		DeleteSequence(AssetPath);
	}

	ULevelSequence* LoadSequence() const
	{
		return AssetPath.IsEmpty() ? nullptr : LoadObject<ULevelSequence>(nullptr, *AssetPath);
	}

	TSharedPtr<FJsonObject> Model()
	{
		return ReadModel(Handler, AssetPath);
	}

	FString Crc()
	{
		const TSharedPtr<FJsonObject> Fingerprint = FingerprintOf(Model());
		return Fingerprint.IsValid()
			? FString::Printf(TEXT("%.0f"), Fingerprint->GetNumberField(TEXT("compiled_signature_crc")))
			: FString();
	}

	TSharedPtr<FJsonObject> Args() const
	{
		return ParamsWithPath(AssetPath);
	}

	FCortexCommandResult Write(const TCHAR* Command, const TSharedPtr<FJsonObject>& Params)
	{
		return Run(Handler, Command, WithFingerprint(Params, FingerprintOf(Model())));
	}

	bool Ok(const TCHAR* Command, const TSharedPtr<FJsonObject>& Params, FCortexCommandResult* OutResult = nullptr)
	{
		const FCortexCommandResult Result = Write(Command, Params);
		if (OutResult != nullptr)
		{
			*OutResult = Result;
		}
		return Test.TestTrue(*FString::Printf(TEXT("%s succeeds: %s"), Command, *Result.ErrorMessage), Result.bSuccess);
	}

	void Refused(const TCHAR* What, const TCHAR* Command, const TSharedPtr<FJsonObject>& Params, const TCHAR* Code)
	{
		const FString Before = Crc();
		const FCortexCommandResult Result = Write(Command, Params);
		Test.TestFalse(*FString::Printf(TEXT("%s is refused"), What), Result.bSuccess);
		Test.TestEqual(*FString::Printf(TEXT("%s error code"), What), Result.ErrorCode, FString(Code));
		Test.TestEqual(*FString::Printf(TEXT("%s leaves content unchanged"), What), Crc(), Before);
	}

	int32 AddTrack(const TCHAR* Type, const FString& Binding = FString())
	{
		TSharedPtr<FJsonObject> Params = Args();
		Params->SetStringField(TEXT("track_type"), Type);
		if (!Binding.IsEmpty())
		{
			Params->SetStringField(TEXT("binding"), Binding);
		}
		FCortexCommandResult Result;
		return Ok(TEXT("add_track"), Params, &Result)
			? static_cast<int32>(Result.Data->GetNumberField(TEXT("track_index")))
			: INDEX_NONE;
	}

	/** Section params over display frames [Start, End). */
	TSharedPtr<FJsonObject> Section(int32 Track, int32 Start, int32 End, const FString& Binding = FString()) const
	{
		TSharedPtr<FJsonObject> Params = Args();
		Params->SetNumberField(TEXT("track"), Track);
		Params->SetNumberField(TEXT("start"), Start);
		Params->SetNumberField(TEXT("end"), End);
		Params->SetStringField(TEXT("time_unit"), TEXT("display"));
		if (!Binding.IsEmpty())
		{
			Params->SetStringField(TEXT("binding"), Binding);
		}
		return Params;
	}

	FString Bind(const TCHAR* Field, const FString& Value, const FString& Component = FString())
	{
		TSharedPtr<FJsonObject> Params = Args();
		Params->SetStringField(Field, Value);
		if (!Component.IsEmpty())
		{
			Params->SetStringField(TEXT("component"), Component);
		}
		FCortexCommandResult Result;
		return Ok(TEXT("add_binding"), Params, &Result) ? Result.Data->GetStringField(TEXT("binding_id")) : FString();
	}

	TSharedPtr<FJsonObject> FindSection(const TCHAR* TrackType)
	{
		const TSharedPtr<FJsonObject> Current = Model();
		for (const TSharedPtr<FJsonValue>& Value : Current->GetArrayField(TEXT("sections")))
		{
			if (Value->AsObject()->GetStringField(TEXT("track_type")) == TrackType)
			{
				return Value->AsObject();
			}
		}
		return nullptr;
	}

	static TArray<TSharedPtr<FJsonValue>> Keys(const TSharedPtr<FJsonObject>& SectionJson, const TCHAR* Channel)
	{
		if (SectionJson.IsValid())
		{
			for (const TSharedPtr<FJsonValue>& Value : SectionJson->GetArrayField(TEXT("channels")))
			{
				if (Value->AsObject()->GetStringField(TEXT("name")) == Channel)
				{
					return Value->AsObject()->GetArrayField(TEXT("keys"));
				}
			}
		}
		return {};
	}
};

TSharedPtr<FJsonValue> ObjectValue(const TSharedPtr<FJsonObject>& Object)
{
	return MakeShared<FJsonValueObject>(Object);
}

TSharedPtr<FJsonObject> ValueKey(int32 Time, const TSharedPtr<FJsonValue>& Value)
{
	TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
	Key->SetNumberField(TEXT("time"), Time);
	Key->SetField(TEXT("value"), Value);
	return Key;
}

TSharedPtr<FJsonValue> ColorValue(double R, double G, double B, double A)
{
	TArray<TSharedPtr<FJsonValue>> Values;
	for (const double Component : {R, G, B, A})
	{
		Values.Add(MakeShared<FJsonValueNumber>(Component));
	}
	return MakeShared<FJsonValueArray>(Values);
}

TSharedPtr<FJsonObject> KeyParams(const FDepthFixture& Fixture, int32 Track, const FString& Binding, const TArray<TSharedPtr<FJsonValue>>& Keys)
{
	TSharedPtr<FJsonObject> Params = Fixture.Args();
	Params->SetNumberField(TEXT("track"), Track);
	Params->SetNumberField(TEXT("section"), 0);
	Params->SetStringField(TEXT("binding"), Binding);
	Params->SetStringField(TEXT("time_unit"), TEXT("display"));
	Params->SetArrayField(TEXT("keys"), Keys);
	return Params;
}

UWorld* EditorWorld()
{
	return GEditor != nullptr ? GEditor->GetEditorWorldContext().World() : nullptr;
}

/** Actor in the editor world, destroyed on scope exit. */
struct FScopedEditorActor
{
	AActor* Actor = nullptr;

	explicit FScopedEditorActor(UClass* Class)
	{
		if (UWorld* World = EditorWorld())
		{
			Actor = World->SpawnActor<AActor>(Class, FTransform::Identity);
		}
	}

	~FScopedEditorActor()
	{
		if (Actor != nullptr && EditorWorld() != nullptr)
		{
			EditorWorld()->DestroyActor(Actor);
		}
	}
};

bool OpenAndSetTime(FDepthFixture& Fixture, int32 DisplayFrame)
{
	const FCortexCommandResult Opened = Run(Fixture.Handler, TEXT("open"), Fixture.Args());
	if (!Fixture.Test.TestTrue(*FString::Printf(TEXT("open succeeds: %s"), *Opened.ErrorMessage), Opened.bSuccess))
	{
		return false;
	}
	TSharedPtr<FJsonObject> Params = Fixture.Args();
	Params->SetNumberField(TEXT("time"), DisplayFrame);
	Params->SetStringField(TEXT("time_unit"), TEXT("display"));
	const FCortexCommandResult Set = Run(Fixture.Handler, TEXT("set_playback_time"), Params);
	return Fixture.Test.TestTrue(*FString::Printf(TEXT("set_playback_time succeeds: %s"), *Set.ErrorMessage), Set.bSuccess);
}

constexpr EAutomationTestFlags DepthFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexSequencerMarkedFramesTest, "Cortex.Sequencer.Depth.MarkedFrames", DepthFlags)

bool FCortexSequencerMarkedFramesTest::RunTest(const FString& Parameters)
{
	FDepthFixture Fixture(*this, TEXT("LS_Marks"));
	auto Mark = [&Fixture](int32 Frame, const TCHAR* Label)
	{
		TSharedPtr<FJsonObject> Params = Fixture.Args();
		Params->SetNumberField(TEXT("time"), Frame);
		Params->SetStringField(TEXT("time_unit"), TEXT("display"));
		if (Label != nullptr)
		{
			Params->SetStringField(TEXT("label"), Label);
		}
		return Params;
	};

	const TSharedPtr<FJsonObject> Stale = FingerprintOf(Fixture.Model());
	TSharedPtr<FJsonObject> Second = Mark(20, TEXT("Cut"));
	Second->SetStringField(TEXT("comment"), TEXT("review"));
	Fixture.Ok(TEXT("add_marked_frame"), Second);
	Fixture.Ok(TEXT("add_marked_frame"), Mark(10, TEXT("Start")));

	TArray<TSharedPtr<FJsonValue>> Frames = Fixture.Model()->GetArrayField(TEXT("marked_frames"));
	if (!TestEqual(TEXT("two marked frames"), Frames.Num(), 2))
	{
		return false;
	}
	TestEqual(TEXT("sorted by time"), Frames[0]->AsObject()->GetStringField(TEXT("label")), FString(TEXT("Start")));
	TestEqual(TEXT("display time"), Frames[1]->AsObject()->GetNumberField(TEXT("time_display")), 20.0);
	TestEqual(TEXT("tick time"), Frames[1]->AsObject()->GetNumberField(TEXT("time_tick")), 20000.0);
	TestEqual(TEXT("comment"), Frames[1]->AsObject()->GetStringField(TEXT("comment")), FString(TEXT("review")));

	Fixture.Refused(TEXT("duplicate time"), TEXT("add_marked_frame"), Mark(10, TEXT("Other")), TEXT("INVALID_VALUE"));
	Fixture.Refused(TEXT("duplicate label"), TEXT("add_marked_frame"), Mark(30, TEXT("Cut")), TEXT("NAME_COLLISION"));
	Fixture.Refused(TEXT("no frame at time"), TEXT("remove_marked_frame"), Mark(99, nullptr), TEXT("MARKED_FRAME_NOT_FOUND"));

	const FCortexCommandResult StaleResult =
		Run(Fixture.Handler, TEXT("add_marked_frame"), WithFingerprint(Mark(40, nullptr), Stale));
	TestEqual(TEXT("stale fingerprint"), StaleResult.ErrorCode, FString(TEXT("STALE_PRECONDITION")));

#if !UE_VERSION_OLDER_THAN(5, 9, 0)
	// Stretching a mark's range moves only its end, which must still change the fingerprint.
	const TSharedPtr<FJsonObject> BeforeStretch = FingerprintOf(Fixture.Model());
	UMovieScene* Scene = Fixture.LoadSequence()->GetMovieScene();
	const FFrameNumber MarkStart = Scene->GetMarkedFrames()[0].GetStartFrame();
	Scene->SetMarkedFrame(0, MarkStart, MarkStart + 500);
	const FCortexCommandResult Stretched =
		Run(Fixture.Handler, TEXT("add_marked_frame"), WithFingerprint(Mark(40, nullptr), BeforeStretch));
	TestEqual(TEXT("fingerprint covers the range end"), Stretched.ErrorCode, FString(TEXT("STALE_PRECONDITION")));
#endif

	TSharedPtr<FJsonObject> Remove = Fixture.Args();
	Remove->SetStringField(TEXT("label"), TEXT("Start"));
	Fixture.Ok(TEXT("remove_marked_frame"), Remove);
	Frames = Fixture.Model()->GetArrayField(TEXT("marked_frames"));
	TestEqual(TEXT("one remains"), Frames.Num(), 1);
	Fixture.Ok(TEXT("remove_marked_frame"), Mark(20, nullptr));
	TestEqual(TEXT("removed by time"), Fixture.Model()->GetArrayField(TEXT("marked_frames")).Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexSequencerSubSequenceTest, "Cortex.Sequencer.Depth.SubSequence", DepthFlags)

bool FCortexSequencerSubSequenceTest::RunTest(const FString& Parameters)
{
	FDepthFixture Outer(*this, TEXT("LS_Outer"));
	FDepthFixture Inner(*this, TEXT("LS_Inner"));

	const int32 Track = Outer.AddTrack(TEXT("subsequence"));
	TSharedPtr<FJsonObject> Section = Outer.Section(Track, 0, 48);
	Section->SetStringField(TEXT("sub_sequence"), Inner.AssetPath);
	Section->SetNumberField(TEXT("start_offset"), 4);
	Section->SetNumberField(TEXT("time_scale"), 2.0);
	Section->SetBoolField(TEXT("loop"), true);
	Section->SetNumberField(TEXT("hierarchical_bias"), 150);
	Outer.Ok(TEXT("add_section"), Section);

	const TSharedPtr<FJsonObject> Read = Outer.FindSection(TEXT("subsequence"));
	if (!TestNotNull(TEXT("sub-sequence section"), Read.Get()))
	{
		return false;
	}
	TestEqual(TEXT("inner sequence"), Read->GetStringField(TEXT("sub_sequence")), Inner.AssetPath);
	TestEqual(TEXT("offset in inner ticks"), Read->GetNumberField(TEXT("start_offset_tick")), 4000.0);
	TestEqual(TEXT("time scale"), Read->GetNumberField(TEXT("time_scale")), 2.0);
	TestTrue(TEXT("loop"), Read->GetBoolField(TEXT("loop")));
	TestEqual(TEXT("bias"), Read->GetNumberField(TEXT("hierarchical_bias")), 150.0);

	const FCortexCommandResult Valid = Run(Outer.Handler, TEXT("validate"), Outer.Args());
	TestTrue(TEXT("validate accepts the sub-sequence"), Valid.bSuccess && Valid.Data->GetBoolField(TEXT("valid")));

	// A time warp that is not a constant rate must be reported, not asserted on.
	for (UMovieSceneSection* Authored : Outer.LoadSequence()->GetMovieScene()->GetAllSections())
	{
		if (UMovieSceneSubSection* SubSection = Cast<UMovieSceneSubSection>(Authored))
		{
			const FString Before = Outer.Crc();
			SubSection->Parameters.TimeScale = FMovieSceneTimeWarpVariant(FMovieSceneTimeWarpFixedFrame());
			const TSharedPtr<FJsonObject> Warped = Outer.FindSection(TEXT("subsequence"));
			TestTrue(TEXT("non-constant time warp has no time_scale"),
				Warped.IsValid() && Warped->TryGetField(TEXT("time_scale")).IsValid()
				&& Warped->TryGetField(TEXT("time_scale"))->IsNull());
			TestTrue(TEXT("time warp is part of the fingerprint"), Outer.Crc() != Before);
		}
	}

	const int32 BackTrack = Inner.AddTrack(TEXT("shot"));
	TSharedPtr<FJsonObject> Cycle = Inner.Section(BackTrack, 0, 24);
	Cycle->SetStringField(TEXT("sub_sequence"), Outer.AssetPath);
	Inner.Refused(TEXT("recursive sub-sequence"), TEXT("add_section"), Cycle, TEXT("INVALID_VALUE"));
	TSharedPtr<FJsonObject> Self = Inner.Section(BackTrack, 0, 24);
	Self->SetStringField(TEXT("sub_sequence"), Inner.AssetPath);
	Inner.Refused(TEXT("self sub-sequence"), TEXT("add_section"), Self, TEXT("INVALID_VALUE"));
	Inner.Refused(TEXT("missing sub_sequence"), TEXT("add_section"), Inner.Section(BackTrack, 0, 24), TEXT("INVALID_FIELD"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexSequencerAudioFieldsTest, "Cortex.Sequencer.Depth.AudioFields", DepthFlags)

bool FCortexSequencerAudioFieldsTest::RunTest(const FString& Parameters)
{
	FDepthFixture Fixture(*this, TEXT("LS_Audio"));
	const FString AttenuationPackage = MakeAssetPath(TEXT("SA_Test"));
	USoundAttenuation* Attenuation = NewObject<USoundAttenuation>(
		CreatePackage(*AttenuationPackage), TEXT("SA_Test"), RF_Public | RF_Standalone);
	const int32 Track = Fixture.AddTrack(TEXT("audio"));

	auto Audio = [&Fixture, Track]()
	{
		TSharedPtr<FJsonObject> Params = Fixture.Section(Track, 0, 48);
		Params->SetStringField(TEXT("sound_asset"), TEXT("/Engine/EditorSounds/Notifications/CompileSuccess.CompileSuccess"));
		return Params;
	};

	TSharedPtr<FJsonObject> TooLong = Audio();
	TooLong->SetNumberField(TEXT("fade_in"), 40);
	TooLong->SetNumberField(TEXT("fade_out"), 10);
	Fixture.Refused(TEXT("fades longer than the section"), TEXT("add_section"), TooLong, TEXT("INVALID_VALUE"));
	TSharedPtr<FJsonObject> Negative = Audio();
	Negative->SetNumberField(TEXT("volume"), -1.0);
	Fixture.Refused(TEXT("negative volume"), TEXT("add_section"), Negative, TEXT("INVALID_VALUE"));

	TSharedPtr<FJsonObject> Section = Audio();
	Section->SetNumberField(TEXT("volume"), 0.5);
	Section->SetNumberField(TEXT("fade_in"), 6);
	Section->SetNumberField(TEXT("fade_out"), 12);
	Section->SetStringField(TEXT("attenuation"), Attenuation->GetPathName());
	Fixture.Ok(TEXT("add_section"), Section);

	const TSharedPtr<FJsonObject> Read = Fixture.FindSection(TEXT("audio"));
	if (TestNotNull(TEXT("audio section"), Read.Get()))
	{
		TestEqual(TEXT("volume"), Read->GetNumberField(TEXT("volume")), 0.5);
		TestEqual(TEXT("fade in"), Read->GetNumberField(TEXT("fade_in_tick")), 6000.0);
		TestEqual(TEXT("fade out"), Read->GetNumberField(TEXT("fade_out_tick")), 12000.0);
		TestEqual(TEXT("attenuation"), Read->GetStringField(TEXT("attenuation_asset")), Attenuation->GetPathName());
	}

	// A user-authored volume curve: an interpolation-only edit must change the fingerprint.
	for (UMovieSceneSection* Authored : Fixture.LoadSequence()->GetMovieScene()->GetAllSections())
	{
		if (FMovieSceneFloatChannel* Volume =
			Authored->GetChannelProxy().GetChannelByName<FMovieSceneFloatChannel>(FName(TEXT("Volume"))).Get())
		{
			Volume->AddLinearKey(FFrameNumber(0), 1.0f);
			const FString Linear = Fixture.Crc();
			Volume->GetData().GetValues()[0].InterpMode = RCIM_Constant;
			TestTrue(TEXT("volume interpolation is part of the fingerprint"), Fixture.Crc() != Linear);
		}
	}
	Attenuation->MarkAsGarbage();
	CortexTest::Retire(Attenuation->GetPackage());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexSequencerMaterialTrackTest, "Cortex.Sequencer.Depth.MaterialTrack", DepthFlags)

bool FCortexSequencerMaterialTrackTest::RunTest(const FString& Parameters)
{
	FScopedEditorActor Scoped(AStaticMeshActor::StaticClass());
	AStaticMeshActor* Actor = Cast<AStaticMeshActor>(Scoped.Actor);
	if (!TestNotNull(TEXT("editor actor"), Actor))
	{
		return false;
	}
	UStaticMeshComponent* Component = Actor->GetStaticMeshComponent();
	Component->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane")));
	Component->SetMaterial(0, LoadObject<UMaterialInterface>(
		nullptr, TEXT("/Engine/EngineMaterials/Widget3DPassThrough_Translucent.Widget3DPassThrough_Translucent")));

	FDepthFixture Fixture(*this, TEXT("LS_Material"));
	const FString Binding = Fixture.Bind(TEXT("actor"), Actor->GetPathName(), Component->GetName());
	const FString Again = Fixture.Bind(TEXT("actor"), Actor->GetPathName(), Component->GetName());
	TestEqual(TEXT("component binding is reused"), Again, Binding);
	TestEqual(TEXT("actor and component bindings"), Fixture.Model()->GetArrayField(TEXT("bindings")).Num(), 2);

	TSharedPtr<FJsonObject> BadSlot = Fixture.Args();
	BadSlot->SetStringField(TEXT("binding"), Binding);
	BadSlot->SetStringField(TEXT("track_type"), TEXT("material"));
	BadSlot->SetNumberField(TEXT("material_slot"), 5);
	Fixture.Refused(TEXT("material slot out of range"), TEXT("add_track"), BadSlot, TEXT("INVALID_VALUE"));

	const int32 Track = Fixture.AddTrack(TEXT("material"), Binding);
	Fixture.Ok(TEXT("add_section"), Fixture.Section(Track, 0, 48, Binding));

	auto MaterialKeys = [&](const TCHAR* Parameter, const TArray<TSharedPtr<FJsonValue>>& Keys)
	{
		TSharedPtr<FJsonObject> Params = KeyParams(Fixture, Track, Binding, Keys);
		Params->SetStringField(TEXT("parameter"), Parameter);
		return Params;
	};
	Fixture.Refused(
		TEXT("unknown material parameter"),
		TEXT("set_keys"),
		MaterialKeys(TEXT("NoSuchParameter"), {ObjectValue(ValueKey(0, MakeShared<FJsonValueNumber>(1.0)))}),
		TEXT("PROPERTY_NOT_FOUND"));
	Fixture.Ok(TEXT("set_keys"), MaterialKeys(TEXT("OpacityFromTexture"), {
		ObjectValue(ValueKey(0, MakeShared<FJsonValueNumber>(0.25))),
		ObjectValue(ValueKey(24, MakeShared<FJsonValueNumber>(0.75)))}));
	Fixture.Ok(TEXT("set_keys"), MaterialKeys(TEXT("TintColorAndOpacity"), {
		ObjectValue(ValueKey(0, ColorValue(1.0, 0.5, 0.25, 1.0))),
		ObjectValue(ValueKey(96, ColorValue(0.0, 0.0, 0.0, 1.0)))}));
	if (const TSharedPtr<FJsonObject> Ranged = Fixture.FindSection(TEXT("material")); TestNotNull(TEXT("material section"), Ranged.Get()))
	{
		TestEqual(TEXT("an out-of-range material key does not resize the section"),
			Ranged->GetNumberField(TEXT("end_tick")), 48000.0);
	}
	Fixture.Ok(TEXT("set_keys"), MaterialKeys(TEXT("TintColorAndOpacity"), {
		ObjectValue(ValueKey(0, ColorValue(1.0, 0.5, 0.25, 1.0)))}));

	const TSharedPtr<FJsonObject> Read = Fixture.FindSection(TEXT("material"));
	const TArray<TSharedPtr<FJsonValue>> Scalar = FDepthFixture::Keys(Read, TEXT("OpacityFromTexture"));
	if (TestEqual(TEXT("scalar keys"), Scalar.Num(), 2))
	{
		TestEqual(TEXT("scalar value"), Scalar[1]->AsObject()->GetNumberField(TEXT("value")), 0.75);
	}
	const TArray<TSharedPtr<FJsonValue>> Green = FDepthFixture::Keys(Read, TEXT("TintColorAndOpacity.G"));
	if (TestEqual(TEXT("color keys"), Green.Num(), 1))
	{
		TestEqual(TEXT("green value"), Green[0]->AsObject()->GetNumberField(TEXT("value")), 0.5);
	}

	FScopedEditorActor DecalScoped(ADecalActor::StaticClass());
	const ADecalActor* Decal = Cast<ADecalActor>(DecalScoped.Actor);
	if (TestNotNull(TEXT("decal actor"), Decal))
	{
		const FString DecalBinding =
			Fixture.Bind(TEXT("actor"), Decal->GetPathName(), Decal->GetDecal()->GetName());
		TSharedPtr<FJsonObject> DecalSlot = Fixture.Args();
		DecalSlot->SetStringField(TEXT("binding"), DecalBinding);
		DecalSlot->SetStringField(TEXT("track_type"), TEXT("material"));
		DecalSlot->SetNumberField(TEXT("material_slot"), 1);
		Fixture.Refused(TEXT("decal has a single material"), TEXT("add_track"), DecalSlot, TEXT("INVALID_VALUE"));
		const int32 DecalTrack = Fixture.AddTrack(TEXT("material"), DecalBinding);
		Fixture.Ok(TEXT("add_section"), Fixture.Section(DecalTrack, 0, 48, DecalBinding));
	}

	if (OpenAndSetTime(Fixture, 24))
	{
		float Opacity = 0.0f;
		UMaterialInterface* Applied = Component->GetMaterial(0);
		TestTrue(
			TEXT("sequencer evaluation drives the component material parameter"),
			Applied != nullptr
				&& Applied->GetScalarParameterValue(FName(TEXT("OpacityFromTexture")), Opacity)
				&& FMath::IsNearlyEqual(Opacity, 0.75f));
	}

	// A user-authored overlay track animates the overlay material, so parameters are checked there.
	GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->CloseAllEditorsForAsset(Fixture.LoadSequence());
	Component->SetOverlayMaterial(LoadObject<UMaterialInterface>(
		nullptr, TEXT("/Engine/EngineMaterials/Widget3DPassThrough_Translucent.Widget3DPassThrough_Translucent")));
	Component->SetMaterial(0, LoadObject<UMaterialInterface>(
		nullptr, TEXT("/Engine/EngineMaterials/DefaultMaterial.DefaultMaterial")));
	for (const FMovieSceneBinding& Bound : const_cast<const UMovieScene*>(Fixture.LoadSequence()->GetMovieScene())->GetBindings())
	{
		for (UMovieSceneTrack* Authored : Bound.GetTracks())
		{
			UMovieSceneComponentMaterialTrack* MaterialTrack = Cast<UMovieSceneComponentMaterialTrack>(Authored);
			if (MaterialTrack != nullptr && Bound.GetObjectGuid().ToString(EGuidFormats::DigitsWithHyphens) == Binding)
			{
				FComponentMaterialInfo Overlay;
				Overlay.MaterialType = EComponentMaterialType::OverlayMaterial;
				MaterialTrack->SetMaterialInfo(Overlay);
			}
		}
	}
	Fixture.Ok(TEXT("set_keys"), MaterialKeys(TEXT("OpacityFromTexture"), {
		ObjectValue(ValueKey(0, MakeShared<FJsonValueNumber>(0.5)))}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexSequencerParticleTrackTest, "Cortex.Sequencer.Depth.ParticleTrack", DepthFlags)

bool FCortexSequencerParticleTrackTest::RunTest(const FString& Parameters)
{
	FDepthFixture Fixture(*this, TEXT("LS_Particle"));
	const FString Emitter = Fixture.Bind(TEXT("spawnable"), TEXT("/Script/Engine.Emitter"));
	const FString Plain = Fixture.Bind(TEXT("spawnable"), TEXT("/Script/Engine.StaticMeshActor"));

	TSharedPtr<FJsonObject> Wrong = Fixture.Args();
	Wrong->SetStringField(TEXT("binding"), Plain);
	Wrong->SetStringField(TEXT("track_type"), TEXT("particle"));
	Fixture.Refused(TEXT("particle track on a mesh actor"), TEXT("add_track"), Wrong, TEXT("TYPE_MISMATCH"));

	TSharedPtr<FJsonObject> Collision = Fixture.Args();
	Collision->SetStringField(TEXT("spawnable"), TEXT("/Script/Engine.Emitter"));
	Collision->SetStringField(TEXT("name"), TEXT("Taken"));
	Fixture.Ok(TEXT("add_binding"), Collision);
	const int32 BindingCount = Fixture.Model()->GetArrayField(TEXT("bindings")).Num();
	Fixture.Refused(TEXT("binding name collision"), TEXT("add_binding"), Collision, TEXT("NAME_COLLISION"));
	TestEqual(TEXT("refused binding is not left behind"),
		Fixture.Model()->GetArrayField(TEXT("bindings")).Num(), BindingCount);

	// 5.9's particle track drives Cascade only; before 5.9 it drives any FX component.
	if (UClass* NiagaraActorClass = FindObject<UClass>(nullptr, TEXT("/Script/Niagara.NiagaraActor")))
	{
		FScopedEditorActor Niagara(NiagaraActorClass);
		if (TestNotNull(TEXT("Niagara actor"), Niagara.Actor))
		{
			const FString Component = Fixture.Bind(
				TEXT("actor"), Niagara.Actor->GetPathName(), Niagara.Actor->GetRootComponent()->GetName());
			TSharedPtr<FJsonObject> OnNiagara = Fixture.Args();
			OnNiagara->SetStringField(TEXT("binding"), Component);
			OnNiagara->SetStringField(TEXT("track_type"), TEXT("particle"));
#if UE_VERSION_OLDER_THAN(5, 9, 0)
			Fixture.Ok(TEXT("add_track"), OnNiagara);
#else
			Fixture.Refused(TEXT("particle track on a Niagara component"), TEXT("add_track"), OnNiagara, TEXT("TYPE_MISMATCH"));
#endif
		}
	}
	else
	{
		AddInfo(TEXT("skipped: Niagara is not loaded, the particle track is not checked against a Niagara component"));
	}

	const int32 Track = Fixture.AddTrack(TEXT("particle"), Emitter);
	Fixture.Ok(TEXT("add_section"), Fixture.Section(Track, 0, 48, Emitter));
	Fixture.Refused(
		TEXT("unknown particle action"),
		TEXT("set_keys"),
		KeyParams(Fixture, Track, Emitter, {ObjectValue(ValueKey(0, MakeShared<FJsonValueString>(TEXT("explode"))))}),
		TEXT("INVALID_VALUE"));
	Fixture.Ok(TEXT("set_keys"), KeyParams(Fixture, Track, Emitter, {
		ObjectValue(ValueKey(0, MakeShared<FJsonValueString>(TEXT("activate")))),
		ObjectValue(ValueKey(12, MakeShared<FJsonValueString>(TEXT("trigger")))),
		ObjectValue(ValueKey(24, MakeShared<FJsonValueString>(TEXT("deactivate"))))}));

	const TArray<TSharedPtr<FJsonValue>> Keys = FDepthFixture::Keys(Fixture.FindSection(TEXT("particle")), TEXT("particle"));
	if (TestEqual(TEXT("particle keys"), Keys.Num(), 3))
	{
		TestEqual(TEXT("trigger"), Keys[1]->AsObject()->GetStringField(TEXT("value")), FString(TEXT("trigger")));
		TestEqual(TEXT("deactivate"), Keys[2]->AsObject()->GetStringField(TEXT("value")), FString(TEXT("deactivate")));
	}

	// Channel evaluation needs ascending times, so keys given out of order are stored sorted.
	Fixture.Ok(TEXT("set_keys"), KeyParams(Fixture, Track, Emitter, {
		ObjectValue(ValueKey(24, MakeShared<FJsonValueString>(TEXT("deactivate")))),
		ObjectValue(ValueKey(0, MakeShared<FJsonValueString>(TEXT("activate"))))}));
	const TArray<TSharedPtr<FJsonValue>> Sorted = FDepthFixture::Keys(Fixture.FindSection(TEXT("particle")), TEXT("particle"));
	if (TestEqual(TEXT("sorted keys"), Sorted.Num(), 2))
	{
		TestEqual(TEXT("earliest first"), Sorted[0]->AsObject()->GetStringField(TEXT("value")), FString(TEXT("activate")));
	}

	// A sequence locked in the Sequencer UI silently ignores engine setters, so writes are refused.
	UMovieScene* MovieScene = Fixture.LoadSequence()->GetMovieScene();
	MovieScene->SetReadOnly(true);
	TSharedPtr<FJsonObject> Locked = Fixture.Args();
	Locked->SetStringField(TEXT("track_type"), TEXT("audio"));
	Fixture.Refused(TEXT("write to a locked sequence"), TEXT("add_track"), Locked, TEXT("INVALID_OPERATION"));
	MovieScene->SetReadOnly(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexSequencerAnimationTrackTest, "Cortex.Sequencer.Depth.AnimationTrack", DepthFlags)

bool FCortexSequencerAnimationTrackTest::RunTest(const FString& Parameters)
{
	FScopedEditorActor Scoped(ASkeletalMeshActor::StaticClass());
	ASkeletalMeshActor* Actor = Cast<ASkeletalMeshActor>(Scoped.Actor);
	USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(
		nullptr, TEXT("/Engine/Tutorial/SubEditors/TutorialAssets/Character/TutorialTPP.TutorialTPP"));
	UAnimSequence* Walk = LoadObject<UAnimSequence>(
		nullptr, TEXT("/Engine/Tutorial/SubEditors/TutorialAssets/Character/Tutorial_Walk_Fwd.Tutorial_Walk_Fwd"));
	if (!TestNotNull(TEXT("editor actor"), Actor) || !TestNotNull(TEXT("mesh"), Mesh) || !TestNotNull(TEXT("anim"), Walk))
	{
		return false;
	}
	USkeletalMeshComponent* Component = Actor->GetSkeletalMeshComponent();
	Component->SetSkeletalMeshAsset(Mesh);

	FDepthFixture Fixture(*this, TEXT("LS_Anim"));
	const FString Binding = Fixture.Bind(TEXT("actor"), Actor->GetPathName());
	const int32 Track = Fixture.AddTrack(TEXT("animation"), Binding);

	const FString ForeignPackage = MakeAssetPath(TEXT("A_Foreign"));
	UPackage* Package = CreatePackage(*ForeignPackage);
	USkeleton* Skeleton = NewObject<USkeleton>(Package, TEXT("SK_Foreign"), RF_Public | RF_Standalone);
	UAnimSequence* Foreign = NewObject<UAnimSequence>(Package, TEXT("A_Foreign"), RF_Public | RF_Standalone);
	Foreign->SetSkeleton(Skeleton);
	TSharedPtr<FJsonObject> Mismatch = Fixture.Section(Track, 0, 24, Binding);
	Mismatch->SetStringField(TEXT("animation"), Foreign->GetPathName());
	Fixture.Refused(TEXT("foreign skeleton"), TEXT("add_section"), Mismatch, TEXT("INVALID_VALUE"));
	Foreign->MarkAsGarbage();
	Skeleton->MarkAsGarbage();
	CortexTest::Retire(Package);

	TSharedPtr<FJsonObject> Section = Fixture.Section(Track, 0, 24, Binding);
	Section->SetStringField(TEXT("animation"), Walk->GetPathName());
	Section->SetNumberField(TEXT("play_rate"), 1.0);
	Fixture.Ok(TEXT("add_section"), Section);
	const TSharedPtr<FJsonObject> Read = Fixture.FindSection(TEXT("animation"));
	if (TestNotNull(TEXT("animation section"), Read.Get()))
	{
		TestEqual(TEXT("animation"), Read->GetStringField(TEXT("animation_asset")), Walk->GetPathName());
		TestEqual(TEXT("play rate"), Read->GetNumberField(TEXT("play_rate")), 1.0);
	}

	auto PoseAt = [&](int32 Frame) -> TArray<FTransform>
	{
		if (!OpenAndSetTime(Fixture, Frame))
		{
			return {};
		}
		Component->TickAnimation(0.0f, false);
		Component->RefreshBoneTransforms();
		return Component->GetComponentSpaceTransforms();
	};
	const TArray<FTransform> Start = PoseAt(0);
	const TArray<FTransform> Later = PoseAt(12);
	bool bPoseChanged = false;
	for (int32 Index = 0; Index < FMath::Min(Start.Num(), Later.Num()); ++Index)
	{
		bPoseChanged |= !Start[Index].Equals(Later[Index], 0.1);
	}
	TestTrue(TEXT("sequencer evaluation poses the skeletal mesh from the linked animation"), bPoseChanged);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexSequencerEventPayloadTest, "Cortex.Sequencer.Depth.EventPayload", DepthFlags)

bool FCortexSequencerEventPayloadTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	AActor* Actor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity);
	World->BeginPlay();
	ON_SCOPE_EXIT
	{
		World->BeginTearingDown();
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	};

	FDepthFixture Fixture(*this, TEXT("LS_Payload"));
	ULevelSequence* Sequence = Fixture.LoadSequence();
	// The binding takes the label, so the director's bound-object pin collides with the parameter name.
	Actor->SetActorLabel(TEXT("InLifespan"));
	UAudioComponent* Audio = NewObject<UAudioComponent>(Actor, TEXT("PayloadAudio"));
	Audio->RegisterComponent();
	const FString Binding = static_cast<UMovieSceneSequence*>(Sequence)->CreatePossessable(Actor)
		.ToString(EGuidFormats::DigitsWithHyphens);
	const FString AudioBinding = static_cast<UMovieSceneSequence*>(Sequence)->CreatePossessable(Audio)
		.ToString(EGuidFormats::DigitsWithHyphens);
	const int32 Track = Fixture.AddTrack(TEXT("event"), Binding);
	Fixture.Ok(TEXT("add_section"), Fixture.Section(Track, 0, 48, Binding));
	const int32 AudioTrack = Fixture.AddTrack(TEXT("event"), AudioBinding);
	Fixture.Ok(TEXT("add_section"), Fixture.Section(AudioTrack, 0, 48, AudioBinding));
	TSharedPtr<FJsonObject> Range = Fixture.Args();
	Range->SetNumberField(TEXT("start"), 0);
	Range->SetNumberField(TEXT("end"), 48);
	Range->SetStringField(TEXT("time_unit"), TEXT("display"));
	Fixture.Ok(TEXT("set_range"), Range);

	auto Event = [&](int32 Frame, const TCHAR* Function, const TCHAR* ParamName, const TSharedPtr<FJsonValue>& Value)
	{
		TSharedPtr<FJsonObject> Params = Fixture.Args();
		Params->SetStringField(TEXT("binding"), Binding);
		Params->SetNumberField(TEXT("track"), Track);
		Params->SetNumberField(TEXT("section"), 0);
		Params->SetNumberField(TEXT("time"), Frame);
		Params->SetStringField(TEXT("time_unit"), TEXT("display"));
		Params->SetStringField(TEXT("function"), Function);
		if (ParamName != nullptr)
		{
			TSharedPtr<FJsonObject> Payload = MakeShared<FJsonObject>();
			Payload->SetField(ParamName, Value);
			Params->SetObjectField(TEXT("payload"), Payload);
		}
		return Params;
	};

	Fixture.Refused(TEXT("missing payload"), TEXT("add_event_key"),
		Event(10, TEXT("SetLifeSpan"), nullptr, nullptr), TEXT("INVALID_FIELD"));
	Fixture.Refused(TEXT("unknown parameter"), TEXT("add_event_key"),
		Event(10, TEXT("SetLifeSpan"), TEXT("Nope"), MakeShared<FJsonValueNumber>(1.0)), TEXT("INVALID_FIELD"));
	Fixture.Refused(TEXT("wrong value type"), TEXT("add_event_key"),
		Event(10, TEXT("SetActorHiddenInGame"), TEXT("bNewHidden"), MakeShared<FJsonValueString>(TEXT("yes"))), TEXT("TYPE_MISMATCH"));
	Fixture.Refused(TEXT("function with a return value"), TEXT("add_event_key"),
		Event(10, TEXT("GetLifeSpan"), nullptr, nullptr), TEXT("INVALID_VALUE"));

	Fixture.Ok(TEXT("add_event_key"), Event(10, TEXT("SetActorHiddenInGame"), TEXT("bNewHidden"), MakeShared<FJsonValueBoolean>(true)));
	Fixture.Ok(TEXT("add_event_key"), Event(20, TEXT("SetLifeSpan"), TEXT("InLifespan"), MakeShared<FJsonValueNumber>(100.0)));

	// Small numbers must survive the trip to pin-default text.
	TSharedPtr<FJsonObject> Precise =
		Event(5, TEXT("SetNetCullDistanceSquared"), TEXT("NewNetCullDistanceSquared"), MakeShared<FJsonValueNumber>(0.0000001));
	Precise->SetStringField(TEXT("binding"), AudioBinding);
	Precise->SetNumberField(TEXT("track"), AudioTrack);
	Precise->SetStringField(TEXT("function"), TEXT("SetVolumeMultiplier"));
	Precise->GetObjectField(TEXT("payload"))->RemoveField(TEXT("NewNetCullDistanceSquared"));
	Precise->GetObjectField(TEXT("payload"))->SetNumberField(TEXT("NewVolumeMultiplier"), 0.0000001);
	Fixture.Ok(TEXT("add_event_key"), Precise);
	const TSharedPtr<FJsonObject> PreciseModel = Fixture.Model();
	for (const TSharedPtr<FJsonValue>& SectionValue : PreciseModel->GetArrayField(TEXT("sections")))
	{
		if (SectionValue->AsObject()->GetStringField(TEXT("binding_id")) == AudioBinding)
		{
			const TArray<TSharedPtr<FJsonValue>> Keys = FDepthFixture::Keys(SectionValue->AsObject(), TEXT("event"));
			const TSharedPtr<FJsonObject>* Payload = nullptr;
			if (TestEqual(TEXT("audio event keys"), Keys.Num(), 1)
				&& TestTrue(TEXT("audio payload"), Keys[0]->AsObject()->TryGetObjectField(TEXT("payload"), Payload)))
			{
				TestTrue(TEXT("small number keeps its value"), FMath::IsNearlyEqual(
					FCString::Atod(*(*Payload)->GetStringField(TEXT("NewVolumeMultiplier"))), 0.0000001, 1e-12));
			}
		}
	}

	// A user may reroute the payload wire; readback must still name the parameter.
	for (UMovieSceneSection* Authored : Sequence->GetMovieScene()->GetAllSections())
	{
		UMovieSceneEventTriggerSection* Trigger = Cast<UMovieSceneEventTriggerSection>(Authored);
		if (Trigger == nullptr)
		{
			continue;
		}
		for (const FMovieSceneEvent& Key : Trigger->EventChannel.GetData().GetValues())
		{
			UK2Node* Endpoint = Cast<UK2Node>(Key.WeakEndpoint.Get());
			for (const TPair<FName, FMovieSceneEventPayloadVariable>& Variable : Key.PayloadVariables)
			{
				UEdGraphPin* Source = Endpoint != nullptr ? Endpoint->FindPin(Variable.Key, EGPD_Output) : nullptr;
				if (Source == nullptr || Source->LinkedTo.Num() != 1)
				{
					continue;
				}
				UEdGraphPin* Target = Source->LinkedTo[0];
				UK2Node_Knot* Knot = NewObject<UK2Node_Knot>(Endpoint->GetGraph());
				Knot->CreateNewGuid();
				Knot->PostPlacedNewNode();
				Knot->AllocateDefaultPins();
				Endpoint->GetGraph()->AddNode(Knot, false, false);
				Source->BreakLinkTo(Target);
				Source->MakeLinkTo(Knot->GetInputPin());
				Knot->GetOutputPin()->MakeLinkTo(Target);
			}
		}
	}
	// One hand-wired pin may feed two inputs; both parameters must be reported.
	for (UMovieSceneSection* Authored : Sequence->GetMovieScene()->GetAllSections())
	{
		UMovieSceneEventTriggerSection* Trigger = Cast<UMovieSceneEventTriggerSection>(Authored);
		if (Trigger == nullptr)
		{
			continue;
		}
		for (const FMovieSceneEvent& Key : Trigger->EventChannel.GetData().GetValues())
		{
			UK2Node* Endpoint = Cast<UK2Node>(Key.WeakEndpoint.Get());
			UEdGraphPin* Source = Endpoint != nullptr ? Endpoint->FindPin(TEXT("NewVolumeMultiplier"), EGPD_Output) : nullptr;
			if (Source == nullptr || Source->LinkedTo.Num() != 1)
			{
				continue;
			}
			UEdGraphPin* KnotInput = Source->LinkedTo[0];
			UEdGraphPin* CallInput = CastChecked<UK2Node_Knot>(KnotInput->GetOwningNode())->GetOutputPin()->LinkedTo[0];
			UEdGraphPin* Second = CallInput->GetOwningNode()->FindPin(UEdGraphSchema_K2::PN_Self, EGPD_Input);
			const FName SecondName = Second->PinName;
			Source->MakeLinkTo(Second);
			const TMap<FString, FString> Payload = FCortexSequencerEventEndpoint::ReadPayload(Key);
			TestTrue(TEXT("every fed input is reported"),
				Payload.Contains(TEXT("NewVolumeMultiplier")) && Payload.Contains(SecondName.ToString()));
			Source->BreakLinkTo(Second);
		}
	}

	Fixture.Refused(TEXT("occupied time"), TEXT("add_event_key"),
		Event(10, TEXT("SetLifeSpan"), TEXT("InLifespan"), MakeShared<FJsonValueNumber>(1.0)), TEXT("INVALID_VALUE"));
	Fixture.Refused(TEXT("unknown enum name"), TEXT("add_event_key"),
		Event(30, TEXT("SetTickGroup"), TEXT("NewTickGroup"), MakeShared<FJsonValueString>(TEXT("TG_Nope"))), TEXT("INVALID_VALUE"));
	Fixture.Refused(TEXT("malformed vector"), TEXT("add_event_key"),
		Event(30, TEXT("SetActorScale3D"), TEXT("NewScale3D"), MakeShared<FJsonValueString>(TEXT("abc"))), TEXT("INVALID_VALUE"));
	TSharedPtr<FJsonObject> BadStruct =
		Event(30, TEXT("AdjustAttenuation"), TEXT("InAttenuationSettings"), MakeShared<FJsonValueString>(TEXT("(garbage")));
	BadStruct->SetStringField(TEXT("binding"), AudioBinding);
	BadStruct->SetNumberField(TEXT("track"), AudioTrack);
	Fixture.Refused(TEXT("malformed struct"), TEXT("add_event_key"), BadStruct, TEXT("INVALID_VALUE"));

	auto CheckReadback = [&]()
	{
		const TSharedPtr<FJsonObject> Model = Fixture.Model();
		TArray<TSharedPtr<FJsonValue>> Keys;
		for (const TSharedPtr<FJsonValue>& SectionValue : Model->GetArrayField(TEXT("sections")))
		{
			if (SectionValue->AsObject()->GetStringField(TEXT("binding_id")) == Binding)
			{
				Keys = FDepthFixture::Keys(SectionValue->AsObject(), TEXT("event"));
			}
		}
		if (TestEqual(TEXT("event keys"), Keys.Num(), 2))
		{
			const TSharedPtr<FJsonObject>* Payload = nullptr;
			TestTrue(TEXT("hidden key is compiled"), Keys[0]->AsObject()->GetBoolField(TEXT("valid")));
			TestTrue(TEXT("payload reported"),
				Keys[0]->AsObject()->TryGetObjectField(TEXT("payload"), Payload)
				&& (*Payload)->GetStringField(TEXT("bNewHidden")) == TEXT("true"));
		}
		const FCortexCommandResult Valid = Run(Fixture.Handler, TEXT("validate"), Fixture.Args());
		TestTrue(TEXT("validate accepts parameterized endpoints"), Valid.bSuccess && Valid.Data->GetBoolField(TEXT("valid")));
	};
	CheckReadback();

	ALevelSequenceActor* PlayerActor = nullptr;
	ULevelSequencePlayer* Player = ULevelSequencePlayer::CreateLevelSequencePlayer(
		World, Sequence, FMovieSceneSequencePlaybackSettings(), PlayerActor);
	if (TestNotNull(TEXT("player"), Player))
	{
		Player->Play();
		World->Tick(ELevelTick::LEVELTICK_All, 0.016f);
		TestFalse(TEXT("not hidden before the event"), Actor->IsHidden());
		Player->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(FFrameTime(30), EUpdatePositionMethod::Play));
		World->Tick(ELevelTick::LEVELTICK_All, 0.016f);
		TestTrue(TEXT("bool payload reaches the function"), Actor->IsHidden());
		TestTrue(TEXT("float payload reaches the function"), Actor->GetLifeSpan() > 90.0f);
		Player->Stop();
		World->DestroyActor(PlayerActor);
	}

	// Persistence: save through a guarded write, reload from disk, compare content.
	Range->SetBoolField(TEXT("save"), true);
	Fixture.Ok(TEXT("set_range"), Range);
	const FString SavedCrc = Fixture.Crc();
	TestTrue(TEXT("package unloads"), UPackageTools::UnloadPackages({Sequence->GetPackage()}));
	TestEqual(TEXT("payload content survives save and reload"), Fixture.Crc(), SavedCrc);
	CheckReadback();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexSequencerSpawnedBindingTest, "Cortex.Sequencer.Depth.SpawnedBinding", DepthFlags)

bool FCortexSequencerSpawnedBindingTest::RunTest(const FString& Parameters)
{
	// A Blueprint whose skeletal mesh exists only as a construction-script component template.
	const FString BlueprintPackage = MakeAssetPath(TEXT("BP_Npc"));
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(), CreatePackage(*BlueprintPackage), TEXT("BP_Npc"), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	USCS_Node* Node = Blueprint->SimpleConstructionScript->CreateNode(USkeletalMeshComponent::StaticClass(), TEXT("Body"));
	Blueprint->SimpleConstructionScript->AddNode(Node);
	CastChecked<USkeletalMeshComponent>(Node->ComponentTemplate)->SetSkeletalMeshAsset(LoadObject<USkeletalMesh>(
		nullptr, TEXT("/Engine/Tutorial/SubEditors/TutorialAssets/Character/TutorialTPP.TutorialTPP")));
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	FDepthFixture Fixture(*this, TEXT("LS_Spawned"));
	const FString Npc = Fixture.Bind(TEXT("spawnable"), Blueprint->GeneratedClass->GetPathName());
	const int32 Track = Fixture.AddTrack(TEXT("animation"), Npc);
	TSharedPtr<FJsonObject> Section = Fixture.Section(Track, 0, 24, Npc);
	Section->SetStringField(TEXT("animation"),
		TEXT("/Engine/Tutorial/SubEditors/TutorialAssets/Character/Tutorial_Walk_Fwd.Tutorial_Walk_Fwd"));
	Fixture.Ok(TEXT("add_section"), Section);

	// The instance Sequencer spawned is that binding, not a new object to possess.
	TSharedPtr<FJsonObject> Range = Fixture.Args();
	Range->SetNumberField(TEXT("start"), 0);
	Range->SetNumberField(TEXT("end"), 24);
	Range->SetStringField(TEXT("time_unit"), TEXT("display"));
	Fixture.Ok(TEXT("set_range"), Range);
	if (OpenAndSetTime(Fixture, 1))
	{
		AActor* Spawned = nullptr;
		for (TActorIterator<AActor> It(EditorWorld()); It; ++It)
		{
			const TOptional<FMovieSceneSpawnableAnnotation> Annotation = FMovieSceneSpawnableAnnotation::Find(*It);
			if (Annotation.IsSet() && Annotation->OriginatingSequence.Get() == Fixture.LoadSequence())
			{
				Spawned = *It;
			}
		}
		if (TestNotNull(TEXT("sequencer spawned the actor"), Spawned))
		{
			TSharedPtr<FJsonObject> Rename = Fixture.Args();
			Rename->SetStringField(TEXT("actor"), Spawned->GetPathName());
			Rename->SetStringField(TEXT("name"), TEXT("Renamed"));
			Fixture.Refused(TEXT("renaming through a spawned instance"), TEXT("add_binding"), Rename, TEXT("NAME_COLLISION"));
			TSharedPtr<FJsonObject> Child = Fixture.Args();
			Child->SetStringField(TEXT("actor"), Spawned->GetPathName());
			Child->SetStringField(TEXT("component"), TEXT("Body"));
			Fixture.Refused(TEXT("component of a spawned instance"), TEXT("add_binding"), Child, TEXT("INVALID_OPERATION"));
		}
	}
	CortexTest::Retire(Blueprint);
	CortexTest::Retire(Blueprint->GetPackage());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexSequencerPlaybackControlTest, "Cortex.Sequencer.Depth.PlaybackControl", DepthFlags)

namespace
{
TSharedPtr<FJsonObject> PlaybackState(FDepthFixture& Fixture)
{
	const FCortexCommandResult Result = Run(Fixture.Handler, TEXT("get_playback_state"), Fixture.Args());
	Fixture.Test.TestTrue(*FString::Printf(TEXT("get_playback_state succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
	return Result.Data.IsValid() ? Result.Data : MakeShared<FJsonObject>();
}
} // namespace

bool FCortexSequencerPlaybackControlTest::RunTest(const FString& Parameters)
{
	TSharedRef<FDepthFixture> Fixture = MakeShared<FDepthFixture>(*this, TEXT("LS_Play"), 30000, 1001);

	TSharedPtr<FJsonObject> Range = Fixture->Args();
	Range->SetNumberField(TEXT("start"), 0);
	Range->SetNumberField(TEXT("end"), 3000);
	Range->SetStringField(TEXT("time_unit"), TEXT("display"));
	Fixture->Ok(TEXT("set_range"), Range);

	TestFalse(TEXT("not open yet"), PlaybackState(*Fixture)->GetBoolField(TEXT("is_open")));
	TestEqual(TEXT("play before open"), Run(Fixture->Handler, TEXT("play"), Fixture->Args()).ErrorCode, FString(TEXT("SEQUENCE_NOT_OPEN")));

	if (!OpenAndSetTime(*Fixture, 30))
	{
		return false;
	}
	const FString Crc = Fixture->Crc();
	TSharedPtr<FJsonObject> State = PlaybackState(*Fixture);
	TestEqual(TEXT("frame 30"), State->GetNumberField(TEXT("current_display")), 30.0);
	TestEqual(TEXT("exact tick"), State->GetNumberField(TEXT("current_tick")), 24024.0);
	TestTrue(TEXT("exact"), State->GetBoolField(TEXT("current_exact")));

	TSharedPtr<FJsonObject> Inexact = Fixture->Args();
	Inexact->SetNumberField(TEXT("time"), 1);
	Inexact->SetStringField(TEXT("time_unit"), TEXT("display"));
	TestEqual(TEXT("fractional tick"),
		Run(Fixture->Handler, TEXT("set_playback_time"), Inexact).ErrorCode,
		FString(TEXT("TIME_NOT_REPRESENTABLE")));
	TSharedPtr<FJsonObject> Zero = Fixture->Args();
	Zero->SetNumberField(TEXT("speed"), 0);
	TestEqual(TEXT("zero speed"), Run(Fixture->Handler, TEXT("play"), Zero).ErrorCode, FString(TEXT("INVALID_VALUE")));

	TSharedPtr<FJsonObject> Play = Fixture->Args();
	Play->SetNumberField(TEXT("speed"), 2.0);
	const FCortexCommandResult Played = Run(Fixture->Handler, TEXT("play"), Play);
	TestTrue(*FString::Printf(TEXT("play succeeds: %s"), *Played.ErrorMessage), Played.bSuccess);
	TestTrue(TEXT("playing"), PlaybackState(*Fixture)->GetBoolField(TEXT("is_playing")));

	AddCommand(new FDelayedFunctionLatentCommand([this, Fixture, Crc]()
	{
		const FCortexCommandResult Paused = Run(Fixture->Handler, TEXT("pause"), Fixture->Args());
		TestTrue(*FString::Printf(TEXT("pause succeeds: %s"), *Paused.ErrorMessage), Paused.bSuccess);
		const TSharedPtr<FJsonObject> After = PlaybackState(*Fixture);
		TestFalse(TEXT("paused"), After->GetBoolField(TEXT("is_playing")));
		TestEqual(TEXT("speed"), After->GetNumberField(TEXT("playback_speed")), 2.0);
		const double Tick = After->GetNumberField(TEXT("current_tick"));
		const TSharedPtr<FJsonObject> PlayRange = After->GetObjectField(TEXT("playback_range"));
		TestTrue(TEXT("playback advanced from frame 30"), Tick > 24024.0);
		TestTrue(TEXT("playback stayed in range"), Tick < PlayRange->GetNumberField(TEXT("end_tick")));
		TestEqual(TEXT("playback never edits the asset"), Fixture->Crc(), Crc);

		// A jump while playing must hold: the player clock restarts from the new time.
		TestTrue(TEXT("play again"), Run(Fixture->Handler, TEXT("play"), Fixture->Args()).bSuccess);
		TSharedPtr<FJsonObject> Jump = Fixture->Args();
		Jump->SetNumberField(TEXT("time"), 1500);
		Jump->SetStringField(TEXT("time_unit"), TEXT("display"));
		TestTrue(TEXT("jump while playing"), Run(Fixture->Handler, TEXT("set_playback_time"), Jump).bSuccess);
	}, 0.75f));
	AddCommand(new FDelayedFunctionLatentCommand([this, Fixture]()
	{
		const TSharedPtr<FJsonObject> State = PlaybackState(*Fixture);
		TestTrue(TEXT("still playing after the jump"), State->GetBoolField(TEXT("is_playing")));
		TestTrue(TEXT("playback continues from the new time"), State->GetNumberField(TEXT("current_display")) >= 1500.0);
		TestTrue(TEXT("pause"), Run(Fixture->Handler, TEXT("pause"), Fixture->Args()).bSuccess);
	}, 0.5f));
	return true;
}
