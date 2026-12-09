#pragma once

#include "CoreMinimal.h"

#include "GameFramework/Actor.h"

#include "CortexGraphIssue341TestTypes.generated.h"

/**
 * Test-only native fixture for issue 341 item 2. `PlainHook` is a native, Blueprint-callable function that is not a
 * Blueprint event: an event node that references it overrides nothing, so there is no `_Implementation` to fall back
 * to. `EventHook` is a BlueprintNativeEvent that an event node really overrides and that has a native default.
 */
UCLASS(Blueprintable)
class ACortexGraphIssue341Actor : public AActor
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintCallable, Category = "CortexGraphIssue341Test")
	void PlainHook(int32 Value) { (void)Value; }

	UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category = "CortexGraphIssue341Test")
	void EventHook(int32 Value);
	virtual void EventHook_Implementation(int32 Value) { (void)Value; }
};
