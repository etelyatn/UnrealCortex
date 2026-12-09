#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Widget.h"
#include "CortexUMGNonDefaultTestTypes.generated.h"

USTRUCT()
struct FCortexUMGWidgetArrayStruct
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Test")
	TArray<TObjectPtr<UWidget>> Refs;

	UPROPERTY(EditAnywhere, Category = "Test")
	TMap<FName, TObjectPtr<UWidget>> RefMap;

	UPROPERTY(EditAnywhere, Category = "Test")
	TSet<TObjectPtr<UWidget>> RefSet;
};

UCLASS()
class UCortexUMGNonDefaultContainerWidget : public UWidget
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = "Test")
	FCortexUMGWidgetArrayStruct WidgetArrayContainer;

	UPROPERTY(EditAnywhere, Category = "Test")
	float CustomScalar = 0.0f;
};
