#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Curves/RealCurve.h"
#include "Operations/CortexSequencerTypes.h"

class ISequencer;
class ULevelSequence;

/** Shared guarded-write and lookup steps of the sequencer operations. */
struct FCortexSequencerMutation
{
	/** Resolve the asset, require a current fingerprint and read the save flag. */
	static bool Prepare(
		const TSharedPtr<FJsonObject>& Params,
		FCortexSequencerResolvedAsset& OutAsset,
		bool& bOutSave,
		FCortexCommandResult& OutError);

	/** Optional key interpolation: linear (default), constant or cubic. */
	static bool TryReadInterp(
		const TSharedPtr<FJsonObject>& KeyObject,
		ERichCurveInterpMode& OutInterp,
		FCortexCommandResult& OutError);

	/** Refresh an open Sequencer, save when requested and attach the new fingerprint. */
	static FCortexCommandResult Finish(
		ULevelSequence* Sequence,
		bool bSave,
		const TSharedPtr<FJsonObject>& Data);

	/** The Sequencer editing this asset, or null when it has no open editor. */
	static TSharedPtr<ISequencer> FindSequencer(ULevelSequence* Sequence);

	/** Load an asset by path without SkipPackage warnings; ASSET_NOT_FOUND otherwise. */
	static bool LoadAsset(const FString& Path, UObject*& OutObject, FCortexCommandResult& OutError);

	/** The object a binding resolves to in the editor world, else its spawnable template, else null. */
	static UObject* ResolveBoundObject(ULevelSequence* Sequence, const FGuid& BindingId);
};
