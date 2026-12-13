#include "Audio/CortexQASoundRecorderSubsystem.h"
#include "Audio/CortexQASoundRecorder.h"

void UCortexQASoundRecorderSubsystem::NotifyActiveSoundCreated(FActiveSound& ActiveSound)
{
	FCortexQASoundRecorder::Get().OnSoundStarted(ActiveSound);
}
