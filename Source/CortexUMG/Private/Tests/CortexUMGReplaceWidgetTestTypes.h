#pragma once

#include "CoreMinimal.h"

#include "Blueprint/UserWidget.h"
#include "CortexUMGReplaceWidgetTestTypes.generated.h"

/** Concrete UserWidget host for the named-slot replacement refusal: plain UUserWidget is abstract. */
UCLASS()
class UCortexUMGTestNamedSlotHost : public UUserWidget
{
	GENERATED_BODY()
};
