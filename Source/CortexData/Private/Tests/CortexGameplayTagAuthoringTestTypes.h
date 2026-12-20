#pragma once

#include "CoreMinimal.h"
#include "Engine/DataTable.h"
#include "GameplayTagContainer.h"
#include "CortexGameplayTagAuthoringTestTypes.generated.h"

USTRUCT()
struct FCortexGameplayTagAuthoringTestRow : public FTableRowBase
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere)
	FGameplayTag Tag;

	UPROPERTY(EditAnywhere)
	FString Note;
};
