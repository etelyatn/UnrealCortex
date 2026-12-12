#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Operations/CortexSequencerTypes.h"

class ULevelSequence;
class UMovieSceneSequence;

struct FCortexSequencerAsset
{
	/** Load a LevelSequence by asset_path and return its movie scene. */
	static bool Resolve(
		const TSharedPtr<FJsonObject>& Params,
		FCortexSequencerResolvedAsset& OutAsset,
		FCortexCommandResult& OutError);

	/** Create a new LevelSequence from create params. */
	static FCortexCommandResult Create(const TSharedPtr<FJsonObject>& Params);

	/** Save the sequence package when requested. */
	static bool SaveIfRequested(ULevelSequence* Sequence, bool bSave, FCortexCommandResult& OutError);

	/** Current fingerprint object: package fields plus a content CRC in compiled_signature_crc. */
	static TSharedPtr<FJsonObject> MakeFingerprint(UMovieSceneSequence* Sequence);

	/** Require the fingerprint object from a read and reject stale or partial fingerprints. */
	static bool CheckFingerprint(
		const TSharedPtr<FJsonObject>& Params,
		UMovieSceneSequence* Sequence,
		FCortexCommandResult& OutError);

	/** Case-sensitive CRC over stored sequence content only (no world-resolved values). */
	static uint32 ComputeContentCrc(UMovieSceneSequence* Sequence);

	/** Complete canonical read model; key_limit bounds keys per channel. */
	static TSharedPtr<FJsonObject> BuildModel(UMovieSceneSequence* Sequence, int32 KeyLimit);

	static constexpr int32 DefaultKeyLimit = 200;
	static constexpr int32 MaxKeyLimit = 2000;
};
