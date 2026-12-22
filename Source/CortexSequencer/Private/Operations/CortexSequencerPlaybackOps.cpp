#include "Operations/CortexSequencerPlaybackOps.h"

#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "ISequencer.h"
#include "LevelSequence.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "MovieScene.h"
#include "Operations/CortexSequencerAsset.h"
#include "Operations/CortexSequencerMutation.h"
#include "Operations/CortexSequencerTypes.h"
#include "Subsystems/AssetEditorSubsystem.h"

namespace
{
struct FPlaybackTarget
{
	ULevelSequence* Sequence = nullptr;
	TSharedPtr<ISequencer> Sequencer;
};

/** asset_path selects the sequence; without it the current Level Sequencer is used. */
bool ResolvePlaybackTarget(
	const TSharedPtr<FJsonObject>& Params,
	FPlaybackTarget& OutTarget,
	FCortexCommandResult& OutError)
{
	if (Params.IsValid() && Params->HasField(TEXT("asset_path")))
	{
		FCortexSequencerResolvedAsset Asset;
		if (!FCortexSequencerAsset::Resolve(Params, Asset, OutError))
		{
			return false;
		}
		OutTarget.Sequence = Asset.Sequence;
	}
	else
	{
		OutTarget.Sequence = ULevelSequenceEditorBlueprintLibrary::GetCurrentLevelSequence();
	}
	OutTarget.Sequencer = FCortexSequencerMutation::FindSequencer(OutTarget.Sequence);
	return true;
}

bool RequireOpen(
	const TSharedPtr<FJsonObject>& Params,
	FPlaybackTarget& OutTarget,
	FCortexCommandResult& OutError)
{
	if (!ResolvePlaybackTarget(Params, OutTarget, OutError))
	{
		return false;
	}
	if (!OutTarget.Sequencer.IsValid())
	{
		OutError = FCortexCommandRouter::Error(
			CortexSequencerErrorCodes::SequenceNotOpen,
			TEXT("No Sequencer editor is open for this sequence; call sequencer.open first"));
		return false;
	}
	return true;
}

FCortexCommandResult PlaybackStateResult(const FPlaybackTarget& Target)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("sequence"), Target.Sequence != nullptr ? Target.Sequence->GetPathName() : FString());
	Data->SetBoolField(TEXT("is_open"), Target.Sequencer.IsValid());
	Data->SetBoolField(
		TEXT("is_playing"),
		Target.Sequencer.IsValid() && Target.Sequencer->GetPlaybackStatus() == EMovieScenePlayerStatus::Playing);

	UMovieScene* MovieScene = Target.Sequence != nullptr ? Target.Sequence->GetMovieScene() : nullptr;
	if (MovieScene == nullptr)
	{
		return FCortexCommandRouter::Success(Data);
	}
	const FFrameRate DisplayRate = MovieScene->GetDisplayRate();
	const FFrameRate TickRate = MovieScene->GetTickResolution();

	const TRange<FFrameNumber> Range = MovieScene->GetPlaybackRange();
	TSharedPtr<FJsonObject> RangeJson = MakeShared<FJsonObject>();
	FCortexSequencerTime::WriteFrame(
		RangeJson,
		TEXT("start"),
		Range.GetLowerBound().IsOpen()
			? TOptional<FFrameNumber>()
			: TOptional<FFrameNumber>(UE::MovieScene::DiscreteInclusiveLower(Range)),
		DisplayRate,
		TickRate);
	FCortexSequencerTime::WriteFrame(
		RangeJson,
		TEXT("end"),
		Range.GetUpperBound().IsOpen()
			? TOptional<FFrameNumber>()
			: TOptional<FFrameNumber>(UE::MovieScene::DiscreteExclusiveUpper(Range)),
		DisplayRate,
		TickRate);
	Data->SetObjectField(TEXT("playback_range"), RangeJson);

	if (Target.Sequencer.IsValid())
	{
		const FQualifiedFrameTime Global = Target.Sequencer->GetGlobalTime();
		const FFrameTime Time = ConvertFrameTime(Global.Time, Global.Rate, TickRate);
		FCortexSequencerTime::WriteFrame(
			Data, TEXT("current"), TOptional<FFrameNumber>(Time.FrameNumber), DisplayRate, TickRate);
		Data->SetNumberField(TEXT("current_subframe"), Time.GetSubFrame());
		if (Time.GetSubFrame() > 0.0f)
		{
			Data->SetNumberField(TEXT("current_display"), ConvertFrameTime(Time, TickRate, DisplayRate).AsDecimal());
			Data->SetBoolField(TEXT("current_exact"), false);
		}
		Data->SetNumberField(TEXT("playback_speed"), Target.Sequencer->GetPlaybackSpeed());
	}
	return FCortexCommandRouter::Success(Data);
}
} // namespace

FCortexCommandResult FCortexSequencerPlaybackOps::Open(const TSharedPtr<FJsonObject>& Params)
{
	FCortexSequencerResolvedAsset Asset;
	FCortexCommandResult Error;
	if (!FCortexSequencerAsset::Resolve(Params, Asset, Error))
	{
		return Error;
	}
	UAssetEditorSubsystem* Editors = GEditor != nullptr ? GEditor->GetEditorSubsystem<UAssetEditorSubsystem>() : nullptr;
	if (Editors == nullptr || !Editors->OpenEditorForAsset(Asset.Sequence))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotAvailable,
			FString::Printf(TEXT("The Sequencer editor could not be opened for %s"), *Asset.AssetPath));
	}
	FPlaybackTarget Target;
	Target.Sequence = Asset.Sequence;
	Target.Sequencer = FCortexSequencerMutation::FindSequencer(Asset.Sequence);
	if (!Target.Sequencer.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotAvailable,
			TEXT("The asset editor opened without a Sequencer"));
	}
	return PlaybackStateResult(Target);
}

FCortexCommandResult FCortexSequencerPlaybackOps::Play(const TSharedPtr<FJsonObject>& Params)
{
	FPlaybackTarget Target;
	FCortexCommandResult Error;
	double Speed = 0.0;
	const bool bHasSpeed = Params.IsValid() && Params->HasField(TEXT("speed"));
	if (bHasSpeed)
	{
		if (!FCortexSequencerJson::TryReadNumber(Params, TEXT("speed"), true, Speed, Error))
		{
			return Error;
		}
		if (!FMath::IsFinite(Speed) || FMath::IsNearlyZero(Speed))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidValue, TEXT("speed must be a finite non-zero number; use pause to stop"));
		}
	}
	if (!RequireOpen(Params, Target, Error))
	{
		return Error;
	}
	if (bHasSpeed)
	{
		Target.Sequencer->SetPlaybackSpeed(static_cast<float>(Speed));
	}
	Target.Sequencer->OnPlay(false);
	return PlaybackStateResult(Target);
}

FCortexCommandResult FCortexSequencerPlaybackOps::Pause(const TSharedPtr<FJsonObject>& Params)
{
	FPlaybackTarget Target;
	FCortexCommandResult Error;
	if (!RequireOpen(Params, Target, Error))
	{
		return Error;
	}
	Target.Sequencer->Pause();
	return PlaybackStateResult(Target);
}

FCortexCommandResult FCortexSequencerPlaybackOps::SetPlaybackTime(const TSharedPtr<FJsonObject>& Params)
{
	FPlaybackTarget Target;
	FCortexCommandResult Error;
	FString TimeUnit;
	if (!FCortexSequencerTime::TryReadTimeUnit(Params, TimeUnit, Error)
		|| !RequireOpen(Params, Target, Error))
	{
		return Error;
	}
	UMovieScene* MovieScene = Target.Sequence->GetMovieScene();
	FFrameNumber Tick;
	if (!FCortexSequencerTime::TryReadFrame(
		Params, TEXT("time"), true, TimeUnit,
		MovieScene->GetDisplayRate(), MovieScene->GetTickResolution(), Tick, Error))
	{
		return Error;
	}

	const FQualifiedFrameTime Global = Target.Sequencer->GetGlobalTime();
	const FFrameTime Requested = ConvertFrameTime(FFrameTime(Tick), MovieScene->GetTickResolution(), Global.Rate);
	Target.Sequencer->SetGlobalTime(Requested, true);
	// The player clock keeps its own start time and would undo the jump on the next tick.
	if (Target.Sequencer->GetPlaybackStatus() == EMovieScenePlayerStatus::Playing)
	{
		Target.Sequencer->ResetTimeController();
	}
	// SetGlobalTime skips evaluation when the time does not change.
	Target.Sequencer->ForceEvaluate();
	return PlaybackStateResult(Target);
}

FCortexCommandResult FCortexSequencerPlaybackOps::GetPlaybackState(const TSharedPtr<FJsonObject>& Params)
{
	FPlaybackTarget Target;
	FCortexCommandResult Error;
	if (!ResolvePlaybackTarget(Params, Target, Error))
	{
		return Error;
	}
	return PlaybackStateResult(Target);
}
