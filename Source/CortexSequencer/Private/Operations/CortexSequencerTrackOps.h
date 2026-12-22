#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Operations/CortexSequencerTypes.h"
#include "Tracks/MovieSceneMaterialTrack.h"

class FJsonObject;
class FJsonValue;
class UAnimSequence;
class UMovieSceneSection;
class UMovieSceneSequence;
class UMovieSceneTrack;
class USoundAttenuation;

/** Fields add_section accepts beyond the range; parsed and validated before any write. */
struct FCortexSequencerSectionFields
{
	UMovieSceneSequence* SubSequence = nullptr;
	TOptional<FFrameNumber> StartOffset;
	TOptional<double> TimeScale;
	TOptional<bool> bLoop;
	TOptional<int32> HierarchicalBias;

	TOptional<float> Volume;
	TOptional<FFrameNumber> FadeIn;
	TOptional<FFrameNumber> FadeOut;
	USoundAttenuation* Attenuation = nullptr;

	UAnimSequence* Animation = nullptr;
	TOptional<double> PlayRate;
};

/** Track kinds whose binding, section or key rules differ from the plain channel tracks. */
struct FCortexSequencerTrackOps
{
	/** Check the bound class of a material, particle or animation track; fill the material slot. */
	static bool CheckBindingTrack(
		ECortexSequencerTrackType Type,
		const TSharedPtr<FJsonObject>& Params,
		const FCortexSequencerResolvedAsset& Asset,
		const FGuid& BindingId,
		FComponentMaterialInfo& OutMaterial,
		FCortexCommandResult& OutError);

	static bool ReadSectionFields(
		const TSharedPtr<FJsonObject>& Params,
		const FCortexSequencerResolvedAsset& Asset,
		const UMovieSceneTrack* Track,
		const FGuid& BindingId,
		const FString& TimeUnit,
		FFrameNumber Start,
		FFrameNumber End,
		FCortexSequencerSectionFields& OutFields,
		FCortexCommandResult& OutError);

	/** Create the section on the track, apply the range and fields. Call inside a transaction. */
	static UMovieSceneSection* CreateSection(
		UMovieSceneTrack* Track,
		const FCortexSequencerSectionFields& Fields,
		FFrameNumber Start,
		FFrameNumber End);

	/** Replace one material parameter's keys. BeginWrite runs after all input is validated. */
	static bool SetMaterialKeys(
		const TSharedPtr<FJsonObject>& Params,
		const FCortexSequencerResolvedAsset& Asset,
		const FGuid& BindingId,
		const UMovieSceneTrack* Track,
		UMovieSceneSection* Section,
		const TArray<TSharedPtr<FJsonValue>>& Keys,
		const FString& TimeUnit,
		TFunctionRef<void()> BeginWrite,
		int32& OutChannels,
		FCortexCommandResult& OutError);

	static bool SetParticleKeys(
		const FCortexSequencerResolvedAsset& Asset,
		UMovieSceneSection* Section,
		const TArray<TSharedPtr<FJsonValue>>& Keys,
		const FString& TimeUnit,
		TFunctionRef<void()> BeginWrite,
		FCortexCommandResult& OutError);

	static const TCHAR* ParticleKeyToString(uint8 Value);

	/** True when From is Target or plays it through any chain of sub-sequence sections. */
	static bool SequenceReaches(const UMovieSceneSequence* From, const UMovieSceneSequence* Target);
};
