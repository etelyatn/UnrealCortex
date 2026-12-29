#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "Engine/LatentActionManager.h"
#include "GameFramework/Actor.h"
#include "UObject/GarbageCollection.h"
#include "UObject/Package.h"
#include "CortexObjectLiveOpsTestTypes.generated.h"

/** Test-only actor covering every function shape object.call has to handle. */
UCLASS(NotPlaceable, Transient)
class ACortexObjectCallTestActor : public AActor
{
	GENERATED_BODY()

public:
	ACortexObjectCallTestActor()
	{
		RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("CortexCallRoot"));
	}

	UPROPERTY(EditAnywhere, Category = "Test")
	int32 Counter = 3;

	UFUNCTION(BlueprintCallable, Category = "Test")
	int32 Add(int32 A, int32 B = 10) const { return A + B; }

	UFUNCTION(BlueprintCallable, Category = "Test")
	void Describe(const FString& Text, FString& OutUpper, int32& OutLength) const
	{
		OutUpper = Text.ToUpper();
		OutLength = Text.Len();
	}

	UFUNCTION(BlueprintCallable, Category = "Test")
	void Increment(UPARAM(ref) int32& Value) const { ++Value; }

	UFUNCTION(BlueprintPure, Category = "Test")
	AActor* GetSelf() { return this; }

	UFUNCTION(BlueprintCallable, Category = "Test")
	void SetCounter(int32 NewCounter) { Counter = NewCounter; }

	/** Math defaults are stored in the Blueprint comma form, which the generic text importer does not read. */
	UFUNCTION(BlueprintCallable, Category = "Test")
	void EchoDefaults(
		FVector& OutPoint,
		FRotator& OutTurn,
		FVector2D& OutSize,
		FLinearColor& OutTint,
		FVector Point = FVector(1.f, 2.f, 3.f),
		FRotator Turn = FRotator(10.f, 20.f, 30.f),
		FVector2D Size = FVector2D(4.f, 5.f),
		FLinearColor Tint = FLinearColor(0.25f, 0.5f, 0.75f, 1.f)) const
	{
		OutPoint = Point;
		OutTurn = Turn;
		OutSize = Size;
		OutTint = Tint;
	}

	/** Garbage collection inside a call must not free what the call frame holds. */
	UFUNCTION(BlueprintCallable, Category = "Test")
	bool MakeThenCollect(UObject*& OutMade) const
	{
		OutMade = NewObject<USceneComponent>(GetTransientPackage());
		const TWeakObjectPtr<UObject> Made(OutMade);
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		const bool bSurvived = Made.IsValid();
		if (!bSurvived)
		{
			OutMade = nullptr;
		}
		return bSurvived;
	}

	UFUNCTION()
	void NotBlueprintCallable() {}

	UFUNCTION(BlueprintCallable, Category = "Test", meta = (Latent, LatentInfo = "LatentInfo"))
	void WaitForever(FLatentActionInfo LatentInfo) {}
};
