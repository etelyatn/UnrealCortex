#pragma once

#include "CoreMinimal.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/Actor.h"
#include "CortexBPComponentTestTypes.generated.h"

UCLASS()
class ACortexBPWeakComponentAliasActor : public AActor
{
	GENERATED_BODY()

public:
	ACortexBPWeakComponentAliasActor()
	{
		HardMeshComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("SharedMeshSubobject"));
		RootComponent = HardMeshComponent;
		AliasWeakMeshComponent = HardMeshComponent;
	}

	UPROPERTY(EditAnywhere, Category = "Test")
	TWeakObjectPtr<UStaticMeshComponent> AliasWeakMeshComponent;

	UPROPERTY(VisibleAnywhere, Category = "Test")
	TObjectPtr<UStaticMeshComponent> HardMeshComponent;
};

/**
 * A traversable FObjectProperty whose declared class is UObject, not a UActorComponent subclass.
 * set_class_defaults can still traverse it, so guidance must not hide it behind a declared-type filter.
 */
UCLASS()
class ACortexBPObjectTypedComponentActor : public AActor
{
	GENERATED_BODY()

public:
	ACortexBPObjectTypedComponentActor()
	{
		LooseComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("LooseMeshSubobject"));
		RootComponent = LooseComponent;
		ObjectTypedComponent = LooseComponent;
	}

	UPROPERTY(EditAnywhere, Category = "Test")
	TObjectPtr<UObject> ObjectTypedComponent;

	UPROPERTY(VisibleAnywhere, Category = "Test")
	TObjectPtr<UStaticMeshComponent> LooseComponent;
};
