#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "GameFramework/Actor.h"

#include "CortexGraphComponentBoundEventTestTypes.generated.h"

class UPrimitiveComponent;

/** A BlueprintAssignable multicast delegate used by the native component fixture. */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FCortexGraphBoundEventAssignableSignature, int32, Value);

/** A reflected multicast delegate that is deliberately not BlueprintAssignable. */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FCortexGraphBoundEventPlainSignature, int32, Value);

/** Native component class carrying one bindable and one non-bindable multicast delegate. */
UCLASS()
class UCortexGraphBoundEventTestComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UPROPERTY(BlueprintAssignable, Category = "Test")
	FCortexGraphBoundEventAssignableSignature OnAssignable;

	UPROPERTY()
	FCortexGraphBoundEventPlainSignature OnNotAssignable;
};

/**
 * Native Blueprint parent for the component-bound event fixture: a Blueprint-visible primitive
 * component property (sparse engine delegate), a Blueprint-visible native component property with a
 * native delegate, a non-Blueprint-visible object property and a non-object property.
 */
UCLASS(Blueprintable)
class ACortexGraphBoundEventTestActor : public AActor
{
	GENERATED_BODY()

public:
	UPROPERTY(BlueprintReadOnly, Category = "Test")
	TObjectPtr<UPrimitiveComponent> Collision;

	UPROPERTY(BlueprintReadOnly, Category = "Test")
	TObjectPtr<UCortexGraphBoundEventTestComponent> TestComponent;

	UPROPERTY()
	TObjectPtr<UCortexGraphBoundEventTestComponent> HiddenComponent;

	UPROPERTY(BlueprintReadOnly, Category = "Test")
	int32 NotAnObject = 0;
};
