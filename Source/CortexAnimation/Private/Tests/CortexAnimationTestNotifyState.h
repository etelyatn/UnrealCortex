#pragma once

#include "CoreMinimal.h"

#include "Animation/AnimNotifies/AnimNotifyState.h"
#include "CortexAnimationTestNotifyState.generated.h"

/**
 * Test-only concrete UAnimNotifyState used as an arbitrary notify-state fixture.
 *
 * The authoring tests previously used UAnimNotifyState_TimedParticleEffect, which UE 5.9 moved from Engine into the
 * Cascade plugin (CascadeRuntime), so referencing it from this module either failed to compile or forced an FX plugin
 * dependency on CortexAnimation. This class derives from Engine's UAnimNotifyState only, inherits the base CanBePlaced
 * (true for any AnimSequence), and is neither abstract, hidden, deprecated nor HideDropDown: exactly what
 * anim.add_notify_state requires.
 *
 * Consequently it also appears in the editor's "Add Notify State" picker, because the picker and the command filter on
 * the same class flags; it cannot be hidden there without weakening the command's visible-concrete contract. The
 * owning module is Editor-only, so the class does not exist in packaged games.
 */
UCLASS()
class UCortexAnimTestNotifyState : public UAnimNotifyState
{
	GENERATED_BODY()
};
