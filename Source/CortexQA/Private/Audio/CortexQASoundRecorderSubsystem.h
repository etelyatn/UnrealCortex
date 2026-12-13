#pragma once

#include "CoreMinimal.h"
#include "ActiveSoundUpdateInterface.h"
#include "Subsystems/AudioEngineSubsystem.h"
#include "CortexQASoundRecorderSubsystem.generated.h"

/**
 * Audio-device subsystem that reports every sound start to FCortexQASoundRecorder. The device announces starts
 * (including 2D one-shots, which create no audio component) from the audio thread, so nothing is sampled.
 */
UCLASS()
class UCortexQASoundRecorderSubsystem : public UAudioEngineSubsystem, public IActiveSoundUpdateInterface
{
	GENERATED_BODY()

public:
	//~ Begin IActiveSoundUpdateInterface
	virtual void NotifyActiveSoundCreated(FActiveSound& ActiveSound) override;
	//~ End IActiveSoundUpdateInterface
};
