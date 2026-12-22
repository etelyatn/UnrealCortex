#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

/** Editor playback of a Level Sequence. Never mutates the asset. */
struct FCortexSequencerPlaybackOps
{
	static FCortexCommandResult Open(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult Play(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult Pause(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SetPlaybackTime(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult GetPlaybackState(const TSharedPtr<FJsonObject>& Params);
};
