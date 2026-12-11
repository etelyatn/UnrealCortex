#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "CortexBPAddFunctionOverrideTestTypes.generated.h"

/**
 * Test-only native parent for issue 354. ReceiveGetSomething is the reported shape: an overridable
 * BlueprintImplementableEvent with a return value, which must be implemented as a function graph.
 */
UCLASS(Blueprintable)
class ACortexBPOverrideParent : public AActor
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintImplementableEvent, BlueprintCallable, Category = "CortexIssue354")
	AActor* ReceiveGetSomething(AActor* Input);

	/** Void overridable event used to prove the existing event-node form is refused. */
	UFUNCTION(BlueprintImplementableEvent, BlueprintCallable, Category = "CortexIssue354")
	void ReceiveNotify();

	/** Not overridable: BlueprintCallable without the BlueprintEvent flag. */
	UFUNCTION(BlueprintCallable, Category = "CortexIssue354")
	void PlainCallable() {}
};
