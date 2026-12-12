#include "Operations/CortexSequencerReadOps.h"

#include "CortexCommandRouter.h"
#include "LevelSequence.h"
#include "Operations/CortexSequencerAsset.h"
#include "Operations/CortexSequencerTypes.h"

FCortexCommandResult FCortexSequencerReadOps::Get(const TSharedPtr<FJsonObject>& Params)
{
	FCortexSequencerResolvedAsset Asset;
	FCortexCommandResult Error;
	if (!FCortexSequencerAsset::Resolve(Params, Asset, Error))
	{
		return Error;
	}

	int32 KeyLimit = FCortexSequencerAsset::DefaultKeyLimit;
	if (!FCortexSequencerJson::TryReadInt32(Params, TEXT("key_limit"), false, KeyLimit, KeyLimit, Error))
	{
		return Error;
	}
	if (KeyLimit < 1 || KeyLimit > FCortexSequencerAsset::MaxKeyLimit)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidValue,
			FString::Printf(TEXT("key_limit must be between 1 and %d"), FCortexSequencerAsset::MaxKeyLimit));
	}

	return FCortexCommandRouter::Success(FCortexSequencerAsset::BuildModel(Asset.Sequence, KeyLimit));
}
