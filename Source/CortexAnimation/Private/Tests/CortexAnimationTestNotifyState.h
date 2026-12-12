#pragma once

#include "CoreMinimal.h"

#include "Animation/AnimNotifies/AnimNotifyState.h"
#include "CortexAnimationTestNotifyState.generated.h"

/**
 * Test-only concrete UAnimNotifyState used as an arbitrary notify-state fixture.
 *
 * The authoring tests previously used UAnimNotifyState_TimedParticleEffect, which UE 5.9 moved from Engine into the
 * Cascade plugin (CascadeRuntime), so referencing it from this module either failed to compile or forced an FX plugin
 * dependency on CortexAnimation. This class lives in Engine via its base only and is placeable on any AnimSequence
 * (UAnimNotifyState::CanBePlaced default), so the fixtures work on every supported engine version.
 *
 * NotPlaceable keeps the fixture out of the editor's notify class picker.
 */
UCLASS(NotPlaceable)
class UCortexAnimTestNotifyState : public UAnimNotifyState
{
	GENERATED_BODY()
};
