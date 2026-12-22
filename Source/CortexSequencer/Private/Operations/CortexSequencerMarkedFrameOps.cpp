#include "Operations/CortexSequencerMarkedFrameOps.h"

#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "LevelSequence.h"
#include "MovieScene.h"
#include "MovieSceneMarkedFrame.h"
#include "Operations/CortexSequencerMutation.h"
#include "Operations/CortexSequencerTypes.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"

namespace
{
bool CheckMarkedFramesUnlocked(const UMovieScene* MovieScene, FCortexCommandResult& OutError)
{
	if (MovieScene->AreMarkedFramesLocked())
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation, TEXT("Marked frames are locked on this sequence"));
		return false;
	}
	return true;
}

bool TryReadMarkTime(
	const TSharedPtr<FJsonObject>& Params,
	const UMovieScene* MovieScene,
	FFrameNumber& OutTick,
	FCortexCommandResult& OutError)
{
	FString TimeUnit;
	return FCortexSequencerTime::TryReadTimeUnit(Params, TimeUnit, OutError)
		&& FCortexSequencerTime::TryReadFrame(
			Params, TEXT("time"), true, TimeUnit,
			MovieScene->GetDisplayRate(), MovieScene->GetTickResolution(), OutTick, OutError);
}

TSharedPtr<FJsonObject> MarkedFrameData(const FCortexSequencerResolvedAsset& Asset, const FMovieSceneMarkedFrame& Frame)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Asset.AssetPath);
	Data->SetStringField(TEXT("label"), Frame.Label);
	FCortexSequencerTime::WriteFrame(
		Data, TEXT("time"), TOptional<FFrameNumber>(GetMarkStartFrame(Frame)),
		Asset.MovieScene->GetDisplayRate(), Asset.MovieScene->GetTickResolution());
	Data->SetNumberField(TEXT("marked_frame_count"), Asset.MovieScene->GetMarkedFrames().Num());
	return Data;
}
} // namespace

FCortexCommandResult FCortexSequencerMarkedFrameOps::Add(const TSharedPtr<FJsonObject>& Params)
{
	FCortexSequencerResolvedAsset Asset;
	bool bSave = false;
	FCortexCommandResult Error;
	FFrameNumber Tick;
	FString Label;
	FString Comment;
	if (!FCortexSequencerMutation::Prepare(Params, Asset, bSave, Error)
		|| !CheckMarkedFramesUnlocked(Asset.MovieScene, Error)
		|| !TryReadMarkTime(Params, Asset.MovieScene, Tick, Error)
		|| !FCortexSequencerJson::TryReadString(Params, TEXT("label"), false, Label, Error)
		|| !FCortexSequencerJson::TryReadString(Params, TEXT("comment"), false, Comment, Error))
	{
		return Error;
	}
	for (const FMovieSceneMarkedFrame& Existing : Asset.MovieScene->GetMarkedFrames())
	{
		if (GetMarkStartFrame(Existing) == Tick)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidValue,
				FString::Printf(TEXT("Marked frame '%s' already exists at this time"), *Existing.Label));
		}
		if (!Label.IsEmpty() && Existing.Label == Label)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::NameCollision,
				FString::Printf(TEXT("A marked frame labelled '%s' already exists"), *Label));
		}
	}

	FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: Add Marked Frame")));
	Asset.MovieScene->Modify();
	FMovieSceneMarkedFrame Frame(Tick);
	Frame.Label = Label;
#if WITH_EDITORONLY_DATA
	Frame.Comment = Comment;
#endif
	const int32 Index = Asset.MovieScene->AddMarkedFrame(Frame);
	Asset.Sequence->GetPackage()->MarkPackageDirty();

	// The engine assigns a label when none was given; report the stored one.
	return FCortexSequencerMutation::Finish(
		Asset.Sequence, bSave, MarkedFrameData(Asset, Asset.MovieScene->GetMarkedFrames()[Index]));
}

FCortexCommandResult FCortexSequencerMarkedFrameOps::Remove(const TSharedPtr<FJsonObject>& Params)
{
	FCortexSequencerResolvedAsset Asset;
	bool bSave = false;
	FCortexCommandResult Error;
	if (!FCortexSequencerMutation::Prepare(Params, Asset, bSave, Error)
		|| !CheckMarkedFramesUnlocked(Asset.MovieScene, Error))
	{
		return Error;
	}
	const bool bByLabel = Params->HasField(TEXT("label"));
	if (bByLabel == Params->HasField(TEXT("time")))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("remove_marked_frame accepts exactly one of label or time"));
	}

	FString Label;
	FFrameNumber Tick;
	if (bByLabel
		? !FCortexSequencerJson::TryReadString(Params, TEXT("label"), true, Label, Error)
		: !TryReadMarkTime(Params, Asset.MovieScene, Tick, Error))
	{
		return Error;
	}

	int32 Found = INDEX_NONE;
	const TArray<FMovieSceneMarkedFrame>& Frames = Asset.MovieScene->GetMarkedFrames();
	for (int32 Index = 0; Index < Frames.Num(); ++Index)
	{
		if (bByLabel ? Frames[Index].Label == Label : GetMarkStartFrame(Frames[Index]) == Tick)
		{
			if (Found != INDEX_NONE)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidOperation,
					TEXT("Several marked frames match; select by the other of label or time"));
			}
			Found = Index;
		}
	}
	if (Found == INDEX_NONE)
	{
		return FCortexCommandRouter::Error(CortexSequencerErrorCodes::MarkedFrameNotFound, TEXT("No marked frame matches"));
	}

	const FMovieSceneMarkedFrame Removed = Frames[Found];
	FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: Remove Marked Frame")));
	Asset.MovieScene->Modify();
	Asset.MovieScene->DeleteMarkedFrame(Found);
	Asset.Sequence->GetPackage()->MarkPackageDirty();

	return FCortexSequencerMutation::Finish(Asset.Sequence, bSave, MarkedFrameData(Asset, Removed));
}
