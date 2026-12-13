#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

/** qa.start_sound_recording / qa.stop_sound_recording: observe sound starts reported by the audio device. */
class FCortexQASoundOps
{
public:
	static FCortexCommandResult StartSoundRecording(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult StopSoundRecording(const TSharedPtr<FJsonObject>& Params);
};
