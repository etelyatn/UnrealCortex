#pragma once

#include "CoreMinimal.h"

#include "GameFramework/Actor.h"

#include "CortexReflectIssue338TestTypes.generated.h"

/**
 * Test-only native actor exposing a Property Access getter that returns an object array.
 * `GetReturnProperty()` is only populated for a native return value (a Blueprint function's output is an
 * out parameter), so this is the shape the engine resolver accepts for `GetTargets[0].<member>`.
 */
UCLASS()
class ACortexReflectIssue338Actor : public AActor
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintPure, Category = "CortexReflectIssue338")
	TArray<AActor*> GetTargets() const { return TArray<AActor*>(); }
};
