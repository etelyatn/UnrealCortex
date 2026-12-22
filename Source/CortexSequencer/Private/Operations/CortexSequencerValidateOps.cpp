#include "Operations/CortexSequencerValidateOps.h"

#include "CortexCommandRouter.h"
#include "LevelSequence.h"
#include "Dom/JsonValue.h"
#include "MovieScene.h"
#include "MovieSceneSequence.h"
#include "Operations/CortexSequencerAsset.h"
#include "Operations/CortexSequencerEventEndpoint.h"
#include "Operations/CortexSequencerTrackOps.h"
#include "Operations/CortexSequencerTypes.h"
#include "UObject/UnrealType.h"

namespace
{
constexpr int32 DefaultFindingLimit = 200;
constexpr int32 MaxFindingLimit = 1000;

/** The path comes from a section that already references the object, so it is loaded. */
bool SubSequenceReachesOwner(const FString& SubSequencePath, const UMovieSceneSequence* Owner)
{
	return FCortexSequencerTrackOps::SequenceReaches(
		FindObject<UMovieSceneSequence>(nullptr, *SubSequencePath), Owner);
}

struct FSequencerFinding
{
	FString Code;
	FString Severity;
	FString Message;
	FString BindingId;
	int32 TrackIndex = INDEX_NONE;
	int32 SectionIndex = INDEX_NONE;
	FString Channel;
	TOptional<int32> TimeTick;
};

struct FSequencerFindingSink
{
	TArray<FSequencerFinding> Findings;
	int32 Limit = DefaultFindingLimit;
	bool bTruncated = false;

	void Add(FSequencerFinding&& Finding)
	{
		if (Findings.Num() >= Limit)
		{
			bTruncated = true;
			return;
		}
		Findings.Add(MoveTemp(Finding));
	}
};

bool TryGetInt(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, int32& OutValue)
{
	return Object.IsValid() && Object->TryGetNumberField(Field, OutValue);
}

bool TryGetOptionalInt(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, TOptional<int32>& OutValue)
{
	OutValue.Reset();
	if (!Object.IsValid() || !Object->HasField(Field))
	{
		return true;
	}
	const TSharedPtr<FJsonValue> Value = Object->TryGetField(Field);
	if (!Value.IsValid() || Value->Type == EJson::Null)
	{
		return true;
	}
	if (Value->Type != EJson::Number)
	{
		return false;
	}
	OutValue = FMath::RoundToInt(Value->AsNumber());
	return true;
}

FSequencerFinding MakeFinding(
	const TCHAR* Code,
	const TCHAR* Severity,
	const FString& Message,
	const TSharedPtr<FJsonObject>& Section,
	const TCHAR* Channel = nullptr,
	TOptional<int32> TimeTick = TOptional<int32>())
{
	FSequencerFinding Finding;
	Finding.Code = Code;
	Finding.Severity = Severity;
	Finding.Message = Message;
	if (Section.IsValid())
	{
		Section->TryGetStringField(TEXT("binding_id"), Finding.BindingId);
		TryGetInt(Section, TEXT("track_index"), Finding.TrackIndex);
		TryGetInt(Section, TEXT("section_index"), Finding.SectionIndex);
	}
	if (Channel != nullptr)
	{
		Finding.Channel = Channel;
	}
	Finding.TimeTick = TimeTick;
	return Finding;
}

void CheckChannels(
	FSequencerFindingSink& Sink,
	const TSharedPtr<FJsonObject>& Section,
	const TOptional<int32>& StartTick,
	const TOptional<int32>& EndTick)
{
	const TArray<TSharedPtr<FJsonValue>>* Channels = nullptr;
	if (!Section->TryGetArrayField(TEXT("channels"), Channels) || Channels == nullptr)
	{
		return;
	}

	for (const TSharedPtr<FJsonValue>& ChannelValue : *Channels)
	{
		const TSharedPtr<FJsonObject> Channel = ChannelValue.IsValid() ? ChannelValue->AsObject() : nullptr;
		if (!Channel.IsValid())
		{
			continue;
		}

		FString ChannelName;
		Channel->TryGetStringField(TEXT("name"), ChannelName);

		bool bTruncated = false;
		Channel->TryGetBoolField(TEXT("truncated"), bTruncated);
		if (bTruncated)
		{
			Sink.Add(MakeFinding(
				TEXT("VALIDATION_TRUNCATED"),
				TEXT("warning"),
				FString::Printf(TEXT("Channel '%s' exceeds the validation key window; deep checks were skipped"), *ChannelName),
				Section,
				*ChannelName));
			continue;
		}

		const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
		if (!Channel->TryGetArrayField(TEXT("keys"), Keys) || Keys == nullptr)
		{
			continue;
		}

		TOptional<int32> PreviousTime;
		for (const TSharedPtr<FJsonValue>& KeyValue : *Keys)
		{
			const TSharedPtr<FJsonObject> Key = KeyValue.IsValid() ? KeyValue->AsObject() : nullptr;
			if (!Key.IsValid())
			{
				continue;
			}

			int32 TimeTick = 0;
			TryGetInt(Key, TEXT("time_tick"), TimeTick);
			const TOptional<int32> Time(TimeTick);

			if (PreviousTime.IsSet() && PreviousTime.GetValue() == TimeTick)
			{
				Sink.Add(MakeFinding(
					TEXT("DUPLICATE_KEY"),
					TEXT("error"),
					FString::Printf(TEXT("Channel '%s' has duplicate keys at tick %d"), *ChannelName, TimeTick),
					Section,
					*ChannelName,
					Time));
			}
			PreviousTime = Time;

			bool bExact = true;
			Key->TryGetBoolField(TEXT("time_exact"), bExact);
			if (!bExact)
			{
				Sink.Add(MakeFinding(
					TEXT("SUB_FRAME_KEY"),
					TEXT("warning"),
					FString::Printf(TEXT("Channel '%s' key at tick %d is not an exact display frame"), *ChannelName, TimeTick),
					Section,
					*ChannelName,
					Time));
			}

			if (StartTick.IsSet() && TimeTick < StartTick.GetValue())
			{
				Sink.Add(MakeFinding(
					TEXT("KEY_OUTSIDE_SECTION"),
					TEXT("error"),
					FString::Printf(TEXT("Channel '%s' key at tick %d is before the section start %d"), *ChannelName, TimeTick, StartTick.GetValue()),
					Section,
					*ChannelName,
					Time));
			}
			if (EndTick.IsSet() && TimeTick >= EndTick.GetValue())
			{
				Sink.Add(MakeFinding(
					TEXT("KEY_OUTSIDE_SECTION"),
					TEXT("error"),
					FString::Printf(TEXT("Channel '%s' key at tick %d is at or after the exclusive section end %d"), *ChannelName, TimeTick, EndTick.GetValue()),
					Section,
					*ChannelName,
					Time));
			}

			if (ChannelName == TEXT("event"))
			{
				FString Function;
				Key->TryGetStringField(TEXT("function"), Function);
				bool bValid = false;
				Key->TryGetBoolField(TEXT("valid"), bValid);
				if (Function.IsEmpty())
				{
					Sink.Add(MakeFinding(
						TEXT("EVENT_MISSING_ENDPOINT"),
						TEXT("error"),
						TEXT("Event key has no target call endpoint"),
						Section,
						*ChannelName,
						Time));
				}
				else if (!bValid)
				{
					Sink.Add(MakeFinding(
						TEXT("EVENT_MISSING_FUNCTION"),
						TEXT("error"),
						FString::Printf(TEXT("Event key target '%s' has no compiled runtime function"), *Function),
						Section,
						*ChannelName,
						Time));
				}
			}
		}
	}
}

void CheckEventTargets(
	FSequencerFindingSink& Sink,
	const TSharedPtr<FJsonObject>& Section,
	UMovieSceneSequence* Sequence)
{
	UMovieScene* MovieScene = Sequence != nullptr ? Sequence->GetMovieScene() : nullptr;
	if (MovieScene == nullptr)
	{
		return;
	}

	FString BindingIdText;
	Section->TryGetStringField(TEXT("binding_id"), BindingIdText);
	FGuid BindingId;
	FGuid::ParseExact(BindingIdText, EGuidFormats::DigitsWithHyphens, BindingId);
	if (!BindingId.IsValid())
	{
		return;
	}
	UClass* BoundClass = FCortexSequencerBinding::ResolveClass(MovieScene, BindingId);

	const TArray<TSharedPtr<FJsonValue>>* Channels = nullptr;
	if (!Section->TryGetArrayField(TEXT("channels"), Channels) || Channels == nullptr)
	{
		return;
	}
	for (const TSharedPtr<FJsonValue>& ChannelValue : *Channels)
	{
		const TSharedPtr<FJsonObject> Channel = ChannelValue.IsValid() ? ChannelValue->AsObject() : nullptr;
		if (!Channel.IsValid())
		{
			continue;
		}
		FString ChannelName;
		Channel->TryGetStringField(TEXT("name"), ChannelName);
		if (ChannelName != TEXT("event"))
		{
			continue;
		}

		const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
		if (!Channel->TryGetArrayField(TEXT("keys"), Keys) || Keys == nullptr)
		{
			continue;
		}
		for (const TSharedPtr<FJsonValue>& KeyValue : *Keys)
		{
			const TSharedPtr<FJsonObject> Key = KeyValue.IsValid() ? KeyValue->AsObject() : nullptr;
			if (!Key.IsValid())
			{
				continue;
			}
			FString FunctionName;
			Key->TryGetStringField(TEXT("function"), FunctionName);
			if (FunctionName.IsEmpty() || BoundClass == nullptr)
			{
				continue;
			}
			UFunction* Function = BoundClass->FindFunctionByName(FName(*FunctionName));
			if (Function == nullptr)
			{
				Sink.Add(MakeFinding(
					TEXT("EVENT_FUNCTION_CLASS_MISMATCH"),
					TEXT("error"),
					FString::Printf(TEXT("Event target '%s' is not a function on %s"), *FunctionName, *BoundClass->GetPathName()),
					Section,
					TEXT("event")));
				continue;
			}
			if (!FCortexSequencerEventEndpoint::IsCallableTarget(Function))
			{
				Sink.Add(MakeFinding(
					TEXT("EVENT_FUNCTION_INVALID"),
					TEXT("error"),
					FString::Printf(TEXT("Event target '%s' must have no return value or out parameters"), *FunctionName),
					Section,
					TEXT("event")));
				continue;
			}
			const TSharedPtr<FJsonObject>* Payload = nullptr;
			Key->TryGetObjectField(TEXT("payload"), Payload);
			for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
			{
				if (Payload == nullptr || !(*Payload)->HasField(It->GetName()))
				{
					Sink.Add(MakeFinding(
						TEXT("EVENT_PAYLOAD_INVALID"),
						TEXT("error"),
						FString::Printf(TEXT("Event target '%s' has no payload for parameter '%s'"), *FunctionName, *It->GetName()),
						Section,
						TEXT("event")));
				}
			}
		}
	}
}
} // namespace

FCortexCommandResult FCortexSequencerValidateOps::Validate(const TSharedPtr<FJsonObject>& Params)
{
	FCortexSequencerResolvedAsset Asset;
	FCortexCommandResult Error;
	if (!FCortexSequencerAsset::Resolve(Params, Asset, Error))
	{
		return Error;
	}

	int32 FindingLimit = DefaultFindingLimit;
	if (!FCortexSequencerJson::TryReadInt32(Params, TEXT("finding_limit"), false, FindingLimit, FindingLimit, Error))
	{
		return Error;
	}
	if (FindingLimit < 1 || FindingLimit > MaxFindingLimit)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidValue,
			FString::Printf(TEXT("finding_limit must be between 1 and %d"), MaxFindingLimit));
	}

	FSequencerFindingSink Sink;
	Sink.Limit = FindingLimit;

	const TSharedPtr<FJsonObject> Model = FCortexSequencerAsset::BuildModel(
		Asset.Sequence,
		FCortexSequencerAsset::MaxKeyLimit);

	TOptional<int32> PlaybackStart;
	TOptional<int32> PlaybackEnd;
	const TSharedPtr<FJsonObject>* PlaybackRange = nullptr;
	if (Model->TryGetObjectField(TEXT("playback_range"), PlaybackRange) && PlaybackRange != nullptr && (*PlaybackRange).IsValid())
	{
		TryGetOptionalInt(*PlaybackRange, TEXT("start_tick"), PlaybackStart);
		TryGetOptionalInt(*PlaybackRange, TEXT("end_tick"), PlaybackEnd);
	}

	int32 SectionCount = 0;
	int32 TrackCount = 0;
	int32 KeyCount = 0;

	TSet<FString> BindingIds;
	const TArray<TSharedPtr<FJsonValue>>* Bindings = nullptr;
	if (Model->TryGetArrayField(TEXT("bindings"), Bindings) && Bindings != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& BindingValue : *Bindings)
		{
			const TSharedPtr<FJsonObject> Binding = BindingValue.IsValid() ? BindingValue->AsObject() : nullptr;
			if (!Binding.IsValid())
			{
				continue;
			}
			FString BindingId;
			Binding->TryGetStringField(TEXT("binding_id"), BindingId);
			if (!BindingId.IsEmpty())
			{
				BindingIds.Add(BindingId);
			}

			const TArray<TSharedPtr<FJsonValue>>* BindingTracks = nullptr;
			if (Binding->TryGetArrayField(TEXT("tracks"), BindingTracks) && BindingTracks != nullptr)
			{
				TrackCount += BindingTracks->Num();
				for (const TSharedPtr<FJsonValue>& TrackValue : *BindingTracks)
				{
					const TSharedPtr<FJsonObject> Track = TrackValue.IsValid() ? TrackValue->AsObject() : nullptr;
					int32 SectionCountForTrack = 0;
					if (Track.IsValid()
						&& Track->TryGetNumberField(TEXT("section_count"), SectionCountForTrack)
						&& SectionCountForTrack == 0)
					{
						Sink.Add(MakeFinding(
							TEXT("EMPTY_TRACK"),
							TEXT("warning"),
							TEXT("A track has no sections"),
							nullptr));
					}
				}
			}
		}
	}

	const TArray<TSharedPtr<FJsonValue>>* Tracks = nullptr;
	if (Model->TryGetArrayField(TEXT("tracks"), Tracks) && Tracks != nullptr)
	{
		TrackCount += Tracks->Num();
		for (const TSharedPtr<FJsonValue>& TrackValue : *Tracks)
		{
			const TSharedPtr<FJsonObject> Track = TrackValue.IsValid() ? TrackValue->AsObject() : nullptr;
			int32 SectionCountForTrack = 0;
			if (Track.IsValid() && Track->TryGetNumberField(TEXT("section_count"), SectionCountForTrack) && SectionCountForTrack == 0)
			{
				Sink.Add(MakeFinding(
					TEXT("EMPTY_TRACK"),
					TEXT("warning"),
					TEXT("A master track has no sections"),
					nullptr));
			}
		}
	}

	const TArray<TSharedPtr<FJsonValue>>* Sections = nullptr;
	if (Model->TryGetArrayField(TEXT("sections"), Sections) && Sections != nullptr)
	{
		SectionCount = Sections->Num();
		for (const TSharedPtr<FJsonValue>& SectionValue : *Sections)
		{
			const TSharedPtr<FJsonObject> Section = SectionValue.IsValid() ? SectionValue->AsObject() : nullptr;
			if (!Section.IsValid())
			{
				continue;
			}

			TOptional<int32> StartTick;
			TOptional<int32> EndTick;
			TryGetOptionalInt(Section, TEXT("start_tick"), StartTick);
			TryGetOptionalInt(Section, TEXT("end_tick"), EndTick);

			if (StartTick.IsSet() && EndTick.IsSet() && StartTick.GetValue() >= EndTick.GetValue())
			{
				Sink.Add(MakeFinding(
					TEXT("SECTION_RANGE_INVALID"),
					TEXT("error"),
					FString::Printf(
						TEXT("Section range [%d, %d) is empty or inverted"),
						StartTick.GetValue(),
						EndTick.GetValue()),
					Section));
			}

			if (StartTick.IsSet() && PlaybackStart.IsSet() && StartTick.GetValue() < PlaybackStart.GetValue())
			{
				Sink.Add(MakeFinding(
					TEXT("SECTION_OUTSIDE_PLAYBACK"),
					TEXT("warning"),
					FString::Printf(TEXT("Section start %d is before the playback start %d"), StartTick.GetValue(), PlaybackStart.GetValue()),
					Section));
			}
			if (EndTick.IsSet() && PlaybackEnd.IsSet() && EndTick.GetValue() > PlaybackEnd.GetValue())
			{
				Sink.Add(MakeFinding(
					TEXT("SECTION_OUTSIDE_PLAYBACK"),
					TEXT("warning"),
					FString::Printf(TEXT("Section end %d is after the playback end %d"), EndTick.GetValue(), PlaybackEnd.GetValue()),
					Section));
			}

			FString TrackType;
			Section->TryGetStringField(TEXT("track_type"), TrackType);
			if (TrackType == TEXT("subsequence") || TrackType == TEXT("shot"))
			{
				FString SubSequence;
				Section->TryGetStringField(TEXT("sub_sequence"), SubSequence);
				if (SubSequence.IsEmpty())
				{
					Sink.Add(MakeFinding(
						TEXT("SUBSEQUENCE_MISSING"),
						TEXT("error"),
						TEXT("Sub-sequence section references no sequence"),
						Section));
				}
				else if (SubSequenceReachesOwner(SubSequence, Asset.Sequence))
				{
					Sink.Add(MakeFinding(
						TEXT("SUBSEQUENCE_CYCLE"),
						TEXT("error"),
						TEXT("Sub-sequence section plays this sequence inside itself"),
						Section));
				}
			}
			else if (TrackType == TEXT("animation"))
			{
				FString Animation;
				Section->TryGetStringField(TEXT("animation_asset"), Animation);
				if (Animation.IsEmpty())
				{
					Sink.Add(MakeFinding(
						TEXT("ANIMATION_MISSING"),
						TEXT("error"),
						TEXT("Animation section has no animation assigned"),
						Section));
				}
			}
			else if (TrackType == TEXT("audio"))
			{
				FString SoundAsset;
				Section->TryGetStringField(TEXT("sound_asset"), SoundAsset);
				if (SoundAsset.IsEmpty())
				{
					Sink.Add(MakeFinding(
						TEXT("AUDIO_SECTION_NO_SOUND"),
						TEXT("warning"),
						TEXT("Audio section has no sound assigned"),
						Section));
				}
			}
			else if (TrackType == TEXT("camera_cut"))
			{
				FString CameraBindingId;
				Section->TryGetStringField(TEXT("camera_binding_id"), CameraBindingId);
				if (CameraBindingId.IsEmpty() || !BindingIds.Contains(CameraBindingId))
				{
					Sink.Add(MakeFinding(
						TEXT("CAMERA_CUT_BINDING_INVALID"),
						TEXT("error"),
						TEXT("Camera-cut section names a binding that does not exist"),
						Section));
				}
			}

			const TArray<TSharedPtr<FJsonValue>>* Channels = nullptr;
			if (Section->TryGetArrayField(TEXT("channels"), Channels) && Channels != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& ChannelValue : *Channels)
				{
					const TSharedPtr<FJsonObject> Channel = ChannelValue.IsValid() ? ChannelValue->AsObject() : nullptr;
					int32 Count = 0;
					if (Channel.IsValid() && Channel->TryGetNumberField(TEXT("key_count"), Count))
					{
						KeyCount += Count;
					}
				}
			}

			CheckChannels(Sink, Section, StartTick, EndTick);
			CheckEventTargets(Sink, Section, Asset.Sequence);
		}
	}

	TArray<TSharedPtr<FJsonValue>> ErrorValues;
	TArray<TSharedPtr<FJsonValue>> WarningValues;
	for (const FSequencerFinding& Finding : Sink.Findings)
	{
		TSharedPtr<FJsonObject> FindingJson = MakeShared<FJsonObject>();
		FindingJson->SetStringField(TEXT("code"), Finding.Code);
		FindingJson->SetStringField(TEXT("severity"), Finding.Severity);
		FindingJson->SetStringField(TEXT("message"), Finding.Message);
		if (!Finding.BindingId.IsEmpty())
		{
			FindingJson->SetStringField(TEXT("binding_id"), Finding.BindingId);
		}
		if (Finding.TrackIndex != INDEX_NONE)
		{
			FindingJson->SetNumberField(TEXT("track_index"), Finding.TrackIndex);
		}
		if (Finding.SectionIndex != INDEX_NONE)
		{
			FindingJson->SetNumberField(TEXT("section_index"), Finding.SectionIndex);
		}
		if (!Finding.Channel.IsEmpty())
		{
			FindingJson->SetStringField(TEXT("channel"), Finding.Channel);
		}
		if (Finding.TimeTick.IsSet())
		{
			FindingJson->SetNumberField(TEXT("time_tick"), Finding.TimeTick.GetValue());
		}

		if (Finding.Severity == TEXT("error"))
		{
			ErrorValues.Add(MakeShared<FJsonValueObject>(FindingJson));
		}
		else
		{
			WarningValues.Add(MakeShared<FJsonValueObject>(FindingJson));
		}
	}

	TSharedPtr<FJsonObject> Checked = MakeShared<FJsonObject>();
	Checked->SetNumberField(TEXT("bindings"), BindingIds.Num());
	Checked->SetNumberField(TEXT("tracks"), TrackCount);
	Checked->SetNumberField(TEXT("sections"), SectionCount);
	Checked->SetNumberField(TEXT("keys"), KeyCount);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Asset.AssetPath);
	Data->SetBoolField(TEXT("valid"), ErrorValues.Num() == 0);
	Data->SetArrayField(TEXT("errors"), ErrorValues);
	Data->SetArrayField(TEXT("warnings"), WarningValues);
	Data->SetBoolField(TEXT("truncated"), Sink.bTruncated);
	Data->SetObjectField(TEXT("checked"), Checked);
	return FCortexCommandRouter::Success(Data);
}
