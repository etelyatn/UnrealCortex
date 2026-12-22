#pragma once

#include "CoreMinimal.h"
#include "BehaviorTree/BehaviorTreeTypes.h"
#include "BehaviorTree/BTTaskNode.h"
#include "CortexAITestTypes.generated.h"

/** A project-style task holding keys in a fixed array, which no engine node does. */
UCLASS()
class UCortexAITestArrayKeyTask : public UBTTaskNode
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = "Blackboard")
	FBlackboardKeySelector Keys[2];
};
