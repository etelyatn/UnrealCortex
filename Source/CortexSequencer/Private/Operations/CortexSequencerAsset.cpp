#include "Operations/CortexSequencerAsset.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Channels/MovieSceneBoolChannel.h"
#include "Channels/MovieSceneDoubleChannel.h"
#include "Channels/MovieSceneEventChannel.h"
#include "Channels/MovieSceneFloatChannel.h"
#include "CortexAssetFingerprint.h"
#include "CortexBatchMutation.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonValue.h"
#include "LevelSequence.h"
#include "HAL/FileManager.h"
#include "Misc/Crc.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"
#include "MovieScene.h"
#include "MovieSceneBinding.h"
#include "MovieSceneBindingReferences.h"
#include "MovieSceneObjectBindingID.h"
#include "MovieScenePossessable.h"
#include "MovieSceneSpawnable.h"
#include "MovieSceneTrack.h"
#include "Operations/CortexSequencerEventEndpoint.h"
#include "Operations/CortexSequencerTypes.h"
#include "Sections/MovieScene3DTransformSection.h"
#include "Sections/MovieSceneAudioSection.h"
#include "Sections/MovieSceneBoolSection.h"
#include "Sections/MovieSceneCameraCutSection.h"
#include "Sections/MovieSceneDoubleSection.h"
#include "Sections/MovieSceneEventTriggerSection.h"
#include "Sections/MovieSceneFloatSection.h"
#include "Sound/SoundBase.h"
#include "Tracks/MovieSceneCameraCutTrack.h"
#include "Tracks/MovieScenePropertyTrack.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/SavePackage.h"

namespace
{
FCortexCommandResult SequencerAssetInvalidField(const FString& Message)
{
	return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
}

FCortexCommandResult SequencerAssetInvalidValue(const FString& Message)
{
	return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue, Message);
}

const TCHAR* InterpToString(ERichCurveInterpMode InterpMode)
{
	switch (InterpMode)
	{
	case RCIM_Linear:
		return TEXT("linear");
	case RCIM_Constant:
		return TEXT("constant");
	case RCIM_Cubic:
		return TEXT("cubic");
	default:
		return TEXT("unknown");
	}
}

void WriteKeyTime(
	const TSharedPtr<FJsonObject>& Key,
	FFrameNumber Time,
	const FFrameRate& DisplayRate,
	const FFrameRate& TickRate)
{
	FCortexSequencerTime::WriteFrame(Key, TEXT("time"), TOptional<FFrameNumber>(Time), DisplayRate, TickRate);
}

TSharedPtr<FJsonObject> MakeChannelJson(const TCHAR* Name)
{
	TSharedPtr<FJsonObject> Channel = MakeShared<FJsonObject>();
	Channel->SetStringField(TEXT("name"), Name);
	Channel->SetNumberField(TEXT("key_count"), 0);
	Channel->SetBoolField(TEXT("truncated"), false);
	Channel->SetArrayField(TEXT("keys"), TArray<TSharedPtr<FJsonValue>>());
	return Channel;
}

void AddDoubleChannel(
	TArray<TSharedPtr<FJsonValue>>& Channels,
	FMovieSceneDoubleChannel* Channel,
	const TCHAR* Name,
	int32 KeyLimit,
	const FFrameRate& DisplayRate,
	const FFrameRate& TickRate)
{
	if (Channel == nullptr)
	{
		return;
	}

	const auto Data = Channel->GetData();
	const auto Times = Data.GetTimes();
	const auto Values = Data.GetValues();
	if (Times.Num() == 0)
	{
		return;
	}

	TSharedPtr<FJsonObject> ChannelJson = MakeChannelJson(Name);
	ChannelJson->SetNumberField(TEXT("key_count"), Times.Num());
	ChannelJson->SetBoolField(TEXT("truncated"), Times.Num() > KeyLimit);

	TArray<TSharedPtr<FJsonValue>> Keys;
	const int32 Count = FMath::Min(Times.Num(), KeyLimit);
	Keys.Reserve(Count);
	for (int32 Index = 0; Index < Count; ++Index)
	{
		TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
		WriteKeyTime(Key, Times[Index], DisplayRate, TickRate);
		Key->SetNumberField(TEXT("value"), Values[Index].Value);
		Key->SetStringField(TEXT("interp"), InterpToString(Values[Index].InterpMode));
		Keys.Add(MakeShared<FJsonValueObject>(Key));
	}
	ChannelJson->SetArrayField(TEXT("keys"), Keys);
	Channels.Add(MakeShared<FJsonValueObject>(ChannelJson));
}

void AddFloatChannel(
	TArray<TSharedPtr<FJsonValue>>& Channels,
	FMovieSceneFloatChannel* Channel,
	const TCHAR* Name,
	int32 KeyLimit,
	const FFrameRate& DisplayRate,
	const FFrameRate& TickRate)
{
	if (Channel == nullptr)
	{
		return;
	}

	const auto Data = Channel->GetData();
	const auto Times = Data.GetTimes();
	const auto Values = Data.GetValues();
	if (Times.Num() == 0)
	{
		return;
	}

	TSharedPtr<FJsonObject> ChannelJson = MakeChannelJson(Name);
	ChannelJson->SetNumberField(TEXT("key_count"), Times.Num());
	ChannelJson->SetBoolField(TEXT("truncated"), Times.Num() > KeyLimit);

	TArray<TSharedPtr<FJsonValue>> Keys;
	const int32 Count = FMath::Min(Times.Num(), KeyLimit);
	Keys.Reserve(Count);
	for (int32 Index = 0; Index < Count; ++Index)
	{
		TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
		WriteKeyTime(Key, Times[Index], DisplayRate, TickRate);
		Key->SetNumberField(TEXT("value"), Values[Index].Value);
		Key->SetStringField(TEXT("interp"), InterpToString(Values[Index].InterpMode));
		Keys.Add(MakeShared<FJsonValueObject>(Key));
	}
	ChannelJson->SetArrayField(TEXT("keys"), Keys);
	Channels.Add(MakeShared<FJsonValueObject>(ChannelJson));
}

void AddBoolChannel(
	TArray<TSharedPtr<FJsonValue>>& Channels,
	FMovieSceneBoolChannel* Channel,
	const TCHAR* Name,
	int32 KeyLimit,
	const FFrameRate& DisplayRate,
	const FFrameRate& TickRate)
{
	if (Channel == nullptr)
	{
		return;
	}

	const auto Data = Channel->GetData();
	const auto Times = Data.GetTimes();
	const auto Values = Data.GetValues();
	if (Times.Num() == 0)
	{
		return;
	}

	TSharedPtr<FJsonObject> ChannelJson = MakeChannelJson(Name);
	ChannelJson->SetNumberField(TEXT("key_count"), Times.Num());
	ChannelJson->SetBoolField(TEXT("truncated"), Times.Num() > KeyLimit);

	TArray<TSharedPtr<FJsonValue>> Keys;
	const int32 Count = FMath::Min(Times.Num(), KeyLimit);
	Keys.Reserve(Count);
	for (int32 Index = 0; Index < Count; ++Index)
	{
		TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
		WriteKeyTime(Key, Times[Index], DisplayRate, TickRate);
		Key->SetBoolField(TEXT("value"), Values[Index]);
		Keys.Add(MakeShared<FJsonValueObject>(Key));
	}
	ChannelJson->SetArrayField(TEXT("keys"), Keys);
	Channels.Add(MakeShared<FJsonValueObject>(ChannelJson));
}

void AddEventChannel(
	TArray<TSharedPtr<FJsonValue>>& Channels,
	UMovieSceneEventTriggerSection* Section,
	int32 KeyLimit,
	const FFrameRate& DisplayRate,
	const FFrameRate& TickRate)
{
	if (Section == nullptr)
	{
		return;
	}

	const auto Data = Section->EventChannel.GetData();
	const auto Times = Data.GetTimes();
	const auto Values = Data.GetValues();
	if (Times.Num() == 0)
	{
		return;
	}

	TSharedPtr<FJsonObject> ChannelJson = MakeChannelJson(TEXT("event"));
	ChannelJson->SetNumberField(TEXT("key_count"), Times.Num());
	ChannelJson->SetBoolField(TEXT("truncated"), Times.Num() > KeyLimit);

	TArray<TSharedPtr<FJsonValue>> Keys;
	const int32 Count = FMath::Min(Times.Num(), KeyLimit);
	Keys.Reserve(Count);
	for (int32 Index = 0; Index < Count; ++Index)
	{
		FString Function;
		FString DirectorFunction;
		bool bValid = false;
		FCortexSequencerEventEndpoint::ReadEvent(Values[Index], Function, DirectorFunction, bValid);

		TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
		WriteKeyTime(Key, Times[Index], DisplayRate, TickRate);
		Key->SetStringField(TEXT("function"), Function);
		Key->SetStringField(TEXT("director_function"), DirectorFunction);
		Key->SetBoolField(TEXT("valid"), bValid);
		Keys.Add(MakeShared<FJsonValueObject>(Key));
	}
	ChannelJson->SetArrayField(TEXT("keys"), Keys);
	Channels.Add(MakeShared<FJsonValueObject>(ChannelJson));
}

TSharedPtr<FJsonObject> MakeTrackSummary(UMovieSceneTrack* Track, int32 TrackIndex)
{
	TSharedPtr<FJsonObject> Summary = MakeShared<FJsonObject>();
	Summary->SetNumberField(TEXT("track_index"), TrackIndex);
	Summary->SetStringField(TEXT("track_type"), FCortexSequencerTrack::ToString(FCortexSequencerTrack::FromTrack(Track)));
	Summary->SetNumberField(TEXT("section_count"), Track != nullptr ? Track->GetAllSections().Num() : 0);

	FString PropertyName;
	FString PropertyPath;
	if (const UMovieScenePropertyTrack* PropertyTrack = Cast<UMovieScenePropertyTrack>(Track))
	{
		PropertyName = PropertyTrack->GetPropertyName().ToString();
		PropertyPath = PropertyTrack->GetPropertyPath().ToString();
	}
	Summary->SetStringField(TEXT("property_name"), PropertyName);
	Summary->SetStringField(TEXT("property_path"), PropertyPath);
	return Summary;
}

void AddTrackSections(
	TArray<TSharedPtr<FJsonValue>>& Sections,
	UMovieSceneTrack* Track,
	const FString& BindingId,
	int32 TrackIndex,
	ECortexSequencerTrackType TrackType,
	int32 KeyLimit,
	const FFrameRate& DisplayRate,
	const FFrameRate& TickRate)
{
	if (Track == nullptr)
	{
		return;
	}

	const TArray<UMovieSceneSection*>& TrackSections = Track->GetAllSections();
	for (int32 SectionIndex = 0; SectionIndex < TrackSections.Num(); ++SectionIndex)
	{
		UMovieSceneSection* Section = TrackSections[SectionIndex];
		if (Section == nullptr)
		{
			continue;
		}

		TSharedPtr<FJsonObject> SectionJson = MakeShared<FJsonObject>();
		SectionJson->SetStringField(TEXT("binding_id"), BindingId);
		SectionJson->SetNumberField(TEXT("track_index"), TrackIndex);
		SectionJson->SetStringField(TEXT("track_type"), FCortexSequencerTrack::ToString(TrackType));
		SectionJson->SetNumberField(TEXT("section_index"), SectionIndex);

		const TOptional<FFrameNumber> StartTick = FCortexSequencerSection::GetStartTick(Section);
		const TOptional<FFrameNumber> EndTick = FCortexSequencerSection::GetEndTick(Section);
		FCortexSequencerTime::WriteFrame(SectionJson, TEXT("start"), StartTick, DisplayRate, TickRate);
		FCortexSequencerTime::WriteFrame(SectionJson, TEXT("end"), EndTick, DisplayRate, TickRate);

		TArray<TSharedPtr<FJsonValue>> Channels;
		if (TrackType == ECortexSequencerTrackType::Transform)
		{
			static const TCHAR* Names[] = {
				TEXT("Location.X"), TEXT("Location.Y"), TEXT("Location.Z"),
				TEXT("Rotation.X"), TEXT("Rotation.Y"), TEXT("Rotation.Z"),
				TEXT("Scale.X"), TEXT("Scale.Y"), TEXT("Scale.Z")
			};
			for (const TCHAR* Name : Names)
			{
				const auto Handle = Section->GetChannelProxy().GetChannelByName<FMovieSceneDoubleChannel>(FName(Name));
				AddDoubleChannel(Channels, Handle.Get(), Name, KeyLimit, DisplayRate, TickRate);
			}
		}
		else if (UMovieSceneFloatSection* FloatSection = Cast<UMovieSceneFloatSection>(Section))
		{
			AddFloatChannel(Channels, &FloatSection->GetChannel(), TEXT("value"), KeyLimit, DisplayRate, TickRate);
		}
		else if (UMovieSceneDoubleSection* DoubleSection = Cast<UMovieSceneDoubleSection>(Section))
		{
			AddDoubleChannel(Channels, &DoubleSection->GetChannel(), TEXT("value"), KeyLimit, DisplayRate, TickRate);
		}
		else if (UMovieSceneBoolSection* BoolSection = Cast<UMovieSceneBoolSection>(Section))
		{
			AddBoolChannel(Channels, &BoolSection->GetChannel(), TEXT("value"), KeyLimit, DisplayRate, TickRate);
		}
		else if (UMovieSceneEventTriggerSection* EventSection = Cast<UMovieSceneEventTriggerSection>(Section))
		{
			AddEventChannel(Channels, EventSection, KeyLimit, DisplayRate, TickRate);
		}
		else if (UMovieSceneAudioSection* AudioSection = Cast<UMovieSceneAudioSection>(Section))
		{
			if (USoundBase* Sound = AudioSection->GetSound())
			{
				SectionJson->SetStringField(TEXT("sound_asset"), Sound->GetPathName());
			}
		}
		else if (UMovieSceneCameraCutSection* CameraSection = Cast<UMovieSceneCameraCutSection>(Section))
		{
			const FGuid CameraGuid = CameraSection->GetCameraBindingID().GetGuid();
			if (CameraGuid.IsValid())
			{
				SectionJson->SetStringField(TEXT("camera_binding_id"), CameraGuid.ToString(EGuidFormats::DigitsWithHyphens));
				if (Track != nullptr)
				{
					if (UMovieScene* MovieScene = Track->GetTypedOuter<UMovieScene>())
					{
						SectionJson->SetStringField(
							TEXT("camera_binding_name"),
							FCortexSequencerBinding::GetName(MovieScene, CameraGuid));
					}
				}
			}
		}

		SectionJson->SetArrayField(TEXT("channels"), Channels);
		Sections.Add(MakeShared<FJsonValueObject>(SectionJson));
	}
}

void AppendFrameForCrc(FString& Out, const TCHAR* Label, const TOptional<FFrameNumber>& Frame)
{
	if (Frame.IsSet())
	{
		Out.Appendf(TEXT("%s:%d|"), Label, Frame.GetValue().Value);
	}
	else
	{
		Out.Appendf(TEXT("%s:open|"), Label);
	}
}

void AppendChannelCrc(
	FString& Out,
	const TCHAR* Name,
	const TArrayView<const FFrameNumber>& Times,
	int32 ValueCount,
	TFunctionRef<void(int32)> AppendValue)
{
	Out.Appendf(TEXT("channel:%s:%d|"), Name, Times.Num());
	for (int32 Index = 0; Index < Times.Num(); ++Index)
	{
		Out.Appendf(TEXT("%d,"), Times[Index].Value);
		if (ValueCount > 0)
		{
			AppendValue(Index);
		}
	}
	Out.Append(TEXT("|"));
}

void AppendSequenceContentForCrc(FString& Out, UMovieSceneSequence* Sequence)
{
	UMovieScene* MovieScene = Sequence != nullptr ? Sequence->GetMovieScene() : nullptr;
	if (MovieScene == nullptr)
	{
		return;
	}

	const FFrameRate DisplayRate = MovieScene->GetDisplayRate();
	const FFrameRate TickRate = MovieScene->GetTickResolution();
	Out.Appendf(TEXT("rate:%d/%d:%d/%d|"), DisplayRate.Numerator, DisplayRate.Denominator, TickRate.Numerator, TickRate.Denominator);

	const TRange<FFrameNumber> PlaybackRange = MovieScene->GetPlaybackRange();
	AppendFrameForCrc(
		Out,
		TEXT("play_start"),
		PlaybackRange.GetLowerBound().IsOpen()
			? TOptional<FFrameNumber>()
			: TOptional<FFrameNumber>(UE::MovieScene::DiscreteInclusiveLower(PlaybackRange)));
	AppendFrameForCrc(
		Out,
		TEXT("play_end"),
		PlaybackRange.GetUpperBound().IsOpen()
			? TOptional<FFrameNumber>()
			: TOptional<FFrameNumber>(UE::MovieScene::DiscreteExclusiveUpper(PlaybackRange)));

	auto AppendTrack = [&Out](UMovieSceneTrack* Track)
	{
		if (Track == nullptr)
		{
			return;
		}

		const ECortexSequencerTrackType TrackType = FCortexSequencerTrack::FromTrack(Track);
		FString PropertyName;
		FString PropertyPath;
		if (const UMovieScenePropertyTrack* PropertyTrack = Cast<UMovieScenePropertyTrack>(Track))
		{
			PropertyName = PropertyTrack->GetPropertyName().ToString();
			PropertyPath = PropertyTrack->GetPropertyPath().ToString();
		}
		Out.Appendf(TEXT("track:%s:%s:%s|"), FCortexSequencerTrack::ToString(TrackType), *PropertyName, *PropertyPath);

		for (UMovieSceneSection* Section : Track->GetAllSections())
		{
			if (Section == nullptr)
			{
				continue;
			}
			AppendFrameForCrc(Out, TEXT("sec_start"), FCortexSequencerSection::GetStartTick(Section));
			AppendFrameForCrc(Out, TEXT("sec_end"), FCortexSequencerSection::GetEndTick(Section));

			if (TrackType == ECortexSequencerTrackType::Transform)
			{
				static const TCHAR* Names[] = {
					TEXT("Location.X"), TEXT("Location.Y"), TEXT("Location.Z"),
					TEXT("Rotation.X"), TEXT("Rotation.Y"), TEXT("Rotation.Z"),
					TEXT("Scale.X"), TEXT("Scale.Y"), TEXT("Scale.Z")
				};
				for (const TCHAR* Name : Names)
				{
					const auto Handle = Section->GetChannelProxy().GetChannelByName<FMovieSceneDoubleChannel>(FName(Name));
					if (FMovieSceneDoubleChannel* Channel = Handle.Get())
					{
						const auto Data = Channel->GetData();
						const auto Values = Data.GetValues();
						AppendChannelCrc(Out, Name, Data.GetTimes(), Values.Num(), [&Values, &Out](int32 Index)
						{
							Out.Appendf(TEXT("%.17g:%d,"), Values[Index].Value, static_cast<int32>(Values[Index].InterpMode.GetValue()));
						});
					}
				}
			}
			else if (UMovieSceneFloatSection* FloatSection = Cast<UMovieSceneFloatSection>(Section))
			{
				const auto Data = FloatSection->GetChannel().GetData();
				const auto Values = Data.GetValues();
				AppendChannelCrc(Out, TEXT("float"), Data.GetTimes(), Values.Num(), [&Values, &Out](int32 Index)
				{
					Out.Appendf(TEXT("%.9g:%d,"), Values[Index].Value, static_cast<int32>(Values[Index].InterpMode.GetValue()));
				});
			}
			else if (UMovieSceneDoubleSection* DoubleSection = Cast<UMovieSceneDoubleSection>(Section))
			{
				const auto Data = DoubleSection->GetChannel().GetData();
				const auto Values = Data.GetValues();
				AppendChannelCrc(Out, TEXT("double"), Data.GetTimes(), Values.Num(), [&Values, &Out](int32 Index)
				{
					Out.Appendf(TEXT("%.17g:%d,"), Values[Index].Value, static_cast<int32>(Values[Index].InterpMode.GetValue()));
				});
			}
			else if (UMovieSceneBoolSection* BoolSection = Cast<UMovieSceneBoolSection>(Section))
			{
				const auto Data = BoolSection->GetChannel().GetData();
				const auto Values = Data.GetValues();
				AppendChannelCrc(Out, TEXT("bool"), Data.GetTimes(), Values.Num(), [&Values, &Out](int32 Index)
				{
					Out.Appendf(TEXT("%d,"), Values[Index] ? 1 : 0);
				});
			}
			else if (UMovieSceneEventTriggerSection* EventSection = Cast<UMovieSceneEventTriggerSection>(Section))
			{
				const auto Data = EventSection->EventChannel.GetData();
				const auto Values = Data.GetValues();
				AppendChannelCrc(Out, TEXT("event"), Data.GetTimes(), Values.Num(), [&Values, &Out](int32 Index)
				{
					FString Function;
					FString DirectorFunction;
					bool bValid = false;
					FCortexSequencerEventEndpoint::ReadEvent(Values[Index], Function, DirectorFunction, bValid);
					Out.Appendf(TEXT("%s:%d,"), *Function, bValid ? 1 : 0);
				});
			}
			else if (UMovieSceneAudioSection* AudioSection = Cast<UMovieSceneAudioSection>(Section))
			{
				const USoundBase* Sound = AudioSection->GetSound();
				Out.Appendf(TEXT("sound:%s|"), Sound != nullptr ? *Sound->GetPathName() : TEXT(""));
			}
			else if (UMovieSceneCameraCutSection* CameraSection = Cast<UMovieSceneCameraCutSection>(Section))
			{
				Out.Appendf(TEXT("camera:%s|"), *CameraSection->GetCameraBindingID().GetGuid().ToString(EGuidFormats::DigitsWithHyphens));
			}
		}
	};

	const UMovieScene* ConstMovieScene = MovieScene;
	for (const FMovieSceneBinding& Binding : ConstMovieScene->GetBindings())
	{
		const FGuid BindingId = Binding.GetObjectGuid();
		Out.Appendf(
			TEXT("binding:%s:%s:%s:%s|"),
			*BindingId.ToString(EGuidFormats::DigitsWithHyphens),
			*FCortexSequencerBinding::GetName(MovieScene, BindingId),
			*FCortexSequencerBinding::GetObjectPath(MovieScene, BindingId),
			FCortexSequencerBinding::ResolveClass(MovieScene, BindingId) != nullptr
				? *FCortexSequencerBinding::ResolveClass(MovieScene, BindingId)->GetPathName()
				: TEXT(""));
		for (UMovieSceneTrack* Track : Binding.GetTracks())
		{
			AppendTrack(Track);
		}
	}

	AppendTrack(MovieScene->GetCameraCutTrack());
	for (UMovieSceneTrack* Track : MovieScene->GetTracks())
	{
		AppendTrack(Track);
	}
}

uint32 ComputeCrc(UMovieSceneSequence* Sequence)
{
	FString Canonical;
	AppendSequenceContentForCrc(Canonical, Sequence);
	return FCrc::StrCrc32(*Canonical);
}
} // namespace

bool FCortexSequencerAsset::Resolve(
	const TSharedPtr<FJsonObject>& Params,
	FCortexSequencerResolvedAsset& OutAsset,
	FCortexCommandResult& OutError)
{
	if (!FCortexSequencerJson::TryReadString(Params, TEXT("asset_path"), true, OutAsset.RequestedPath, OutError))
	{
		return false;
	}
	if (OutAsset.RequestedPath.IsEmpty())
	{
		OutError = SequencerAssetInvalidField(TEXT("asset_path cannot be empty"));
		return false;
	}

	OutAsset.PackageName = FPackageName::ObjectPathToPackageName(OutAsset.RequestedPath);
	if (OutAsset.PackageName.IsEmpty())
	{
		OutError = SequencerAssetInvalidField(TEXT("asset_path must name a LevelSequence object or package"));
		return false;
	}

	if (FindPackage(nullptr, *OutAsset.PackageName) == nullptr && !FPackageName::DoesPackageExist(OutAsset.PackageName))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("LevelSequence not found: %s"), *OutAsset.RequestedPath));
		return false;
	}

	OutAsset.Sequence = LoadObject<ULevelSequence>(nullptr, *OutAsset.RequestedPath);
	if (OutAsset.Sequence == nullptr)
	{
		const FString AssetName = FPackageName::GetShortName(OutAsset.PackageName);
		OutAsset.Sequence = LoadObject<ULevelSequence>(
			nullptr,
			*FString::Printf(TEXT("%s.%s"), *OutAsset.PackageName, *AssetName));
	}
	if (OutAsset.Sequence == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("Asset is not a ULevelSequence: %s"), *OutAsset.RequestedPath));
		return false;
	}

	OutAsset.MovieScene = OutAsset.Sequence->GetMovieScene();
	if (OutAsset.MovieScene == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("LevelSequence has no movie scene: %s"), *OutAsset.RequestedPath));
		return false;
	}

	OutAsset.AssetPath = OutAsset.Sequence->GetPathName();
	return true;
}

FCortexCommandResult FCortexSequencerAsset::Create(const TSharedPtr<FJsonObject>& Params)
{
	FString RequestedPath;
	FCortexCommandResult ReadError;
	if (!FCortexSequencerJson::TryReadString(Params, TEXT("asset_path"), true, RequestedPath, ReadError))
	{
		return ReadError;
	}
	if (RequestedPath.IsEmpty())
	{
		return SequencerAssetInvalidField(TEXT("asset_path cannot be empty"));
	}

	FFrameRate DisplayRate;
	FFrameRate TickRate;
	bool bHasDisplayRate = false;
	bool bHasTickRate = false;
	if (Params->HasField(TEXT("display_rate")))
	{
		if (!FCortexSequencerRate::TryRead(Params, TEXT("display_rate"), false, DisplayRate, ReadError))
		{
			return ReadError;
		}
		bHasDisplayRate = true;
	}
	if (Params->HasField(TEXT("tick_resolution")))
	{
		if (!FCortexSequencerRate::TryRead(Params, TEXT("tick_resolution"), false, TickRate, ReadError))
		{
			return ReadError;
		}
		bHasTickRate = true;
	}

	bool bSave = true;
	if (!FCortexSequencerJson::TryReadBool(Params, TEXT("save"), true, bSave, ReadError))
	{
		return ReadError;
	}

	const FString PackagePath = FPackageName::ObjectPathToPackageName(RequestedPath);
	const FString AssetName = FPackageName::GetShortName(PackagePath);
	if (!FPackageName::IsValidLongPackageName(PackagePath) || AssetName.IsEmpty())
	{
		return SequencerAssetInvalidField(FString::Printf(TEXT("Invalid new asset package path: %s"), *RequestedPath));
	}

	if (FindPackage(nullptr, *PackagePath) != nullptr || FPackageName::DoesPackageExist(PackagePath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::AssetAlreadyExists,
			FString::Printf(TEXT("Asset already exists: %s"), *PackagePath));
	}

	const FString PackageFilename = FPackageName::LongPackageNameToFilename(PackagePath, FPackageName::GetAssetPackageExtension());
	const FString Directory = FPaths::GetPath(PackageFilename);
	if (!Directory.IsEmpty() && !FPaths::DirectoryExists(Directory))
	{
		IFileManager::Get().MakeDirectory(*Directory, true);
	}

	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Create LevelSequence %s"), *AssetName)));

	UPackage* Package = CreatePackage(*PackagePath);
	ULevelSequence* Sequence = NewObject<ULevelSequence>(
		Package,
		FName(*AssetName),
		RF_Public | RF_Standalone);
	if (Sequence == nullptr)
	{
		Package->MarkAsGarbage();
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Failed to create LevelSequence: %s"), *RequestedPath));
	}

	Sequence->Initialize();
	UMovieScene* MovieScene = Sequence->GetMovieScene();
	if (MovieScene == nullptr)
	{
		Sequence->MarkAsGarbage();
		Package->MarkAsGarbage();
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			TEXT("ULevelSequence::Initialize produced no movie scene"));
	}

	if (bHasDisplayRate)
	{
		MovieScene->SetDisplayRate(DisplayRate);
	}
	if (bHasTickRate)
	{
		MovieScene->SetTickResolutionDirectly(TickRate);
	}

	Package->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Sequence);

	if (bSave && !SaveIfRequested(Sequence, true, ReadError))
	{
		Sequence->MarkAsGarbage();
		Package->MarkAsGarbage();
		return ReadError;
	}

	TSharedPtr<FJsonObject> Model = BuildModel(Sequence, DefaultKeyLimit);
	Model->SetBoolField(TEXT("created"), true);
	return FCortexCommandRouter::Success(Model);
}

bool FCortexSequencerAsset::SaveIfRequested(ULevelSequence* Sequence, bool bSave, FCortexCommandResult& OutError)
{
	if (!bSave)
	{
		return true;
	}
	if (Sequence == nullptr || Sequence->GetPackage() == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("Cannot save a LevelSequence without a package"));
		return false;
	}

	UPackage* Package = Sequence->GetPackage();
	const FString PackageName = Package->GetName();
	FString PackageFilename;
	if (!FPackageName::DoesPackageExist(PackageName, &PackageFilename))
	{
		PackageFilename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
	}

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	if (!UPackage::SavePackage(Package, Sequence, *PackageFilename, SaveArgs))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::SaveFailed,
			FString::Printf(TEXT("Failed to save LevelSequence package: %s"), *PackageName));
		return false;
	}
	return true;
}

TSharedPtr<FJsonObject> FCortexSequencerAsset::MakeFingerprint(UMovieSceneSequence* Sequence)
{
	const uint32 ContentCrc = Sequence != nullptr ? ComputeContentCrc(Sequence) : 0;
	return MakeObjectAssetFingerprint(Sequence, ContentCrc).ToJson();
}

bool FCortexSequencerAsset::CheckFingerprint(
	const TSharedPtr<FJsonObject>& Params,
	UMovieSceneSequence* Sequence,
	FCortexCommandResult& OutError)
{
	TSharedPtr<FJsonObject> Expected;
	if (!FCortexSequencerJson::TryReadObject(Params, TEXT("expected_fingerprint"), true, Expected, OutError))
	{
		return false;
	}

	static const TCHAR* RequiredFields[] = {
		TEXT("package_saved_hash"),
		TEXT("is_dirty"),
		TEXT("dirty_epoch"),
		TEXT("not_ready"),
		TEXT("compiled_signature_crc"),
	};
	for (const TCHAR* Field : RequiredFields)
	{
		if (!Expected->HasField(Field))
		{
			OutError = SequencerAssetInvalidField(FString::Printf(
				TEXT("expected_fingerprint is missing '%s'; pass the fingerprint object from sequencer.get"),
				Field));
			return false;
		}
	}

	const TSharedPtr<FJsonObject> Current = MakeFingerprint(Sequence);
	if (!FCortexBatchMutation::FingerprintsMatch(Current, Expected))
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetObjectField(TEXT("current_fingerprint"), Current);
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::StalePrecondition,
			TEXT("Expected fingerprint does not match the current sequence content"),
			Details);
		return false;
	}
	return true;
}

uint32 FCortexSequencerAsset::ComputeContentCrc(UMovieSceneSequence* Sequence)
{
	return ComputeCrc(Sequence);
}

TSharedPtr<FJsonObject> FCortexSequencerAsset::BuildModel(UMovieSceneSequence* Sequence, int32 KeyLimit)
{
	TSharedPtr<FJsonObject> Model = MakeShared<FJsonObject>();
	if (Sequence == nullptr)
	{
		return Model;
	}

	UMovieScene* MovieScene = Sequence->GetMovieScene();
	if (MovieScene == nullptr)
	{
		return Model;
	}

	KeyLimit = FMath::Clamp(KeyLimit, 1, MaxKeyLimit);
	const FFrameRate DisplayRate = MovieScene->GetDisplayRate();
	const FFrameRate TickRate = MovieScene->GetTickResolution();

	Model->SetStringField(TEXT("asset_path"), Sequence->GetPathName());
	Model->SetStringField(TEXT("asset_class"), Sequence->GetClass()->GetName());
	Model->SetObjectField(TEXT("display_rate"), FCortexSequencerRate::ToJson(DisplayRate));
	Model->SetObjectField(TEXT("tick_resolution"), FCortexSequencerRate::ToJson(TickRate));

	TSharedPtr<FJsonObject> PlaybackRange = MakeShared<FJsonObject>();
	const TRange<FFrameNumber> Range = MovieScene->GetPlaybackRange();
	FCortexSequencerTime::WriteFrame(
		PlaybackRange,
		TEXT("start"),
		Range.GetLowerBound().IsOpen()
			? TOptional<FFrameNumber>()
			: TOptional<FFrameNumber>(UE::MovieScene::DiscreteInclusiveLower(Range)),
		DisplayRate,
		TickRate);
	FCortexSequencerTime::WriteFrame(
		PlaybackRange,
		TEXT("end"),
		Range.GetUpperBound().IsOpen()
			? TOptional<FFrameNumber>()
			: TOptional<FFrameNumber>(UE::MovieScene::DiscreteExclusiveUpper(Range)),
		DisplayRate,
		TickRate);
	Model->SetObjectField(TEXT("playback_range"), PlaybackRange);

	TArray<TSharedPtr<FJsonValue>> Bindings;
	TArray<TSharedPtr<FJsonValue>> MasterTracks;
	TArray<TSharedPtr<FJsonValue>> Sections;

	const UMovieScene* ConstMovieScene = MovieScene;
	for (const FMovieSceneBinding& Binding : ConstMovieScene->GetBindings())
	{
		const FGuid BindingId = Binding.GetObjectGuid();
		const FString BindingIdString = BindingId.ToString(EGuidFormats::DigitsWithHyphens);
		const bool bSpawnable = FCortexSequencerBinding::IsSpawnable(MovieScene, BindingId);

		TArray<TSharedPtr<FJsonValue>> TrackSummaries;
		for (int32 TrackIndex = 0; TrackIndex < Binding.GetTracks().Num(); ++TrackIndex)
		{
			UMovieSceneTrack* Track = Binding.GetTracks()[TrackIndex];
			TrackSummaries.Add(MakeShared<FJsonValueObject>(MakeTrackSummary(Track, TrackIndex)));
			AddTrackSections(
				Sections,
				Track,
				BindingIdString,
				TrackIndex,
				FCortexSequencerTrack::FromTrack(Track),
				KeyLimit,
				DisplayRate,
				TickRate);
		}

		TSharedPtr<FJsonObject> BindingJson = MakeShared<FJsonObject>();
		BindingJson->SetStringField(TEXT("binding_id"), BindingIdString);
		BindingJson->SetStringField(TEXT("name"), FCortexSequencerBinding::GetName(MovieScene, BindingId));
		BindingJson->SetStringField(TEXT("kind"), bSpawnable ? TEXT("spawnable") : TEXT("possessable"));
		BindingJson->SetStringField(TEXT("bound_object_path"), FCortexSequencerBinding::GetObjectPath(MovieScene, BindingId));
		const UClass* BindingClass = FCortexSequencerBinding::ResolveClass(MovieScene, BindingId);
		BindingJson->SetStringField(TEXT("class_path"), BindingClass != nullptr ? BindingClass->GetPathName() : FString());
		BindingJson->SetArrayField(TEXT("tracks"), TrackSummaries);
		Bindings.Add(MakeShared<FJsonValueObject>(BindingJson));
	}

	// Virtual master list: camera-cut slot first, then UMovieScene::GetTracks().
	if (UMovieSceneTrack* CameraCutTrack = MovieScene->GetCameraCutTrack())
	{
		MasterTracks.Add(MakeShared<FJsonValueObject>(MakeTrackSummary(CameraCutTrack, 0)));
		AddTrackSections(
			Sections,
			CameraCutTrack,
			FString(),
			0,
			ECortexSequencerTrackType::CameraCut,
			KeyLimit,
			DisplayRate,
			TickRate);
	}

	const int32 MasterOffset = MovieScene->GetCameraCutTrack() != nullptr ? 1 : 0;
	for (int32 TrackIndex = 0; TrackIndex < MovieScene->GetTracks().Num(); ++TrackIndex)
	{
		UMovieSceneTrack* Track = MovieScene->GetTracks()[TrackIndex];
		MasterTracks.Add(MakeShared<FJsonValueObject>(MakeTrackSummary(Track, TrackIndex + MasterOffset)));
		AddTrackSections(
			Sections,
			Track,
			FString(),
			TrackIndex + MasterOffset,
			FCortexSequencerTrack::FromTrack(Track),
			KeyLimit,
			DisplayRate,
			TickRate);
	}

	Model->SetArrayField(TEXT("bindings"), Bindings);
	Model->SetArrayField(TEXT("tracks"), MasterTracks);
	Model->SetArrayField(TEXT("sections"), Sections);
	Model->SetObjectField(TEXT("fingerprint"), MakeFingerprint(Sequence));
	return Model;
}
