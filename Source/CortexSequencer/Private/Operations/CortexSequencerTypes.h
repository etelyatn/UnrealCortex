#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/EngineVersionComparison.h"
#include "MovieSceneMarkedFrame.h"
#include "MovieSceneTimeHelpers.h"

class ULevelSequence;
class UMovieScene;
class UMovieSceneSection;
class UMovieSceneTrack;

/** First frame of a mark. UE 5.9 turned marks into ranges and no longer drives them from FrameNumber. */
inline FFrameNumber GetMarkStartFrame(const FMovieSceneMarkedFrame& Mark)
{
#if UE_VERSION_OLDER_THAN(5, 9, 0)
	return Mark.FrameNumber;
#else
	return Mark.GetStartFrame();
#endif
}

namespace CortexSequencerErrorCodes
{
	static const FString BindingNotFound = TEXT("BINDING_NOT_FOUND");
	static const FString BindingAmbiguous = TEXT("BINDING_AMBIGUOUS");
	static const FString SectionNotFound = TEXT("SECTION_NOT_FOUND");
	static const FString TimeNotRepresentable = TEXT("TIME_NOT_REPRESENTABLE");
	static const FString EventFunctionNotFound = TEXT("EVENT_FUNCTION_NOT_FOUND");
	static const FString EventEndpointCompileFailed = TEXT("EVENT_ENDPOINT_COMPILE_FAILED");
	static const FString SequenceNotOpen = TEXT("SEQUENCE_NOT_OPEN");
	static const FString MarkedFrameNotFound = TEXT("MARKED_FRAME_NOT_FOUND");
}

enum class ECortexSequencerTrackType : uint8
{
	Transform,
	Float,
	Bool,
	Event,
	Audio,
	Spawn,
	CameraCut,
	SubSequence,
	Shot,
	Material,
	Particle,
	Animation,
	Other
};

struct FCortexSequencerResolvedAsset
{
	FString RequestedPath;
	FString AssetPath;
	FString PackageName;
	ULevelSequence* Sequence = nullptr;
	UMovieScene* MovieScene = nullptr;
};

struct FCortexSequencerRate
{
	FFrameRate Rate;

	static bool TryRead(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* FieldName,
		bool bRequired,
		FFrameRate& OutRate,
		FCortexCommandResult& OutError);

	static TSharedPtr<FJsonObject> ToJson(const FFrameRate& Rate);
};

struct FCortexSequencerTime
{
	/** Converts an integer frame in the requested unit to a tick frame. Refuses inexact or overflowing conversions. */
	static bool TryReadFrame(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* FieldName,
		bool bRequired,
		const FString& TimeUnit,
		const FFrameRate& DisplayRate,
		const FFrameRate& TickRate,
		FFrameNumber& OutTick,
		FCortexCommandResult& OutError);

	static bool TryReadTimeUnit(
		const TSharedPtr<FJsonObject>& Params,
		FString& OutUnit,
		FCortexCommandResult& OutError);

	/** Writes prefix_tick / prefix_display / prefix_exact / prefix_bounded into the object. */
	static void WriteFrame(
		const TSharedPtr<FJsonObject>& Object,
		const FString& Prefix,
		const TOptional<FFrameNumber>& Tick,
		const FFrameRate& DisplayRate,
		const FFrameRate& TickRate);

	/** Half-open display-to-tick conversion; false when the result is not an exact int32 tick. */
	static bool DisplayToTick(
		int32 DisplayFrame,
		const FFrameRate& DisplayRate,
		const FFrameRate& TickRate,
		FFrameNumber& OutTick);

	/** Tick-to-display value; exact is false when the display value is not an integer frame. */
	static double TickToDisplay(
		FFrameNumber Tick,
		const FFrameRate& DisplayRate,
		const FFrameRate& TickRate,
		bool& bOutExact);
};

struct FCortexSequencerJson
{
	static bool TryReadString(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* FieldName,
		bool bRequired,
		FString& OutValue,
		FCortexCommandResult& OutError);

	static bool TryReadBool(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* FieldName,
		bool bDefault,
		bool& OutValue,
		FCortexCommandResult& OutError);

	static bool TryReadInt32(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* FieldName,
		bool bRequired,
		int32 DefaultValue,
		int32& OutValue,
		FCortexCommandResult& OutError);

	static bool TryReadNumber(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* FieldName,
		bool bRequired,
		double& OutValue,
		FCortexCommandResult& OutError);

	static bool TryReadObject(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* FieldName,
		bool bRequired,
		TSharedPtr<FJsonObject>& OutObject,
		FCortexCommandResult& OutError);

	static bool TryReadArray(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* FieldName,
		bool bRequired,
		const TArray<TSharedPtr<FJsonValue>>*& OutArray,
		FCortexCommandResult& OutError);
};

struct FCortexSequencerBinding
{
	static FString GetName(UMovieScene* MovieScene, const FGuid& BindingId);
	static UClass* ResolveClass(UMovieScene* MovieScene, const FGuid& BindingId);
	static FString GetObjectPath(UMovieScene* MovieScene, const FGuid& BindingId);
	static bool IsSpawnable(UMovieScene* MovieScene, const FGuid& BindingId);
	static bool TryResolve(
		UMovieScene* MovieScene,
		const FString& Selector,
		FGuid& OutBindingId,
		FCortexCommandResult& OutError);
};

struct FCortexSequencerTrack
{
	static ECortexSequencerTrackType FromTrack(const UMovieSceneTrack* Track);
	static const TCHAR* ToString(ECortexSequencerTrackType Type);
	static bool IsBindingType(ECortexSequencerTrackType Type);
	static bool IsMasterType(ECortexSequencerTrackType Type);
	static bool TryParse(
		const FString& Value,
		ECortexSequencerTrackType& OutType,
		FCortexCommandResult& OutError);

	/** Master-track lookup: virtual camera-cut index 0, then UMovieScene::GetTracks(). */
	static UMovieSceneTrack* GetMasterTrack(UMovieScene* MovieScene, int32 Index);
	static int32 GetMasterTrackCount(UMovieScene* MovieScene);
	static int32 GetMasterTrackIndex(UMovieScene* MovieScene, const UMovieSceneTrack* Track);
};

struct FCortexSequencerSection
{
	static UMovieSceneSection* GetTrackSection(UMovieSceneTrack* Track, int32 SectionIndex);
	static TOptional<FFrameNumber> GetStartTick(const UMovieSceneSection* Section);
	static TOptional<FFrameNumber> GetEndTick(const UMovieSceneSection* Section);
};
