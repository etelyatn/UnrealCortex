#pragma once

#include "CoreMinimal.h"
#include "Blueprint/IUserObjectListEntry.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/TextBlock.h"

#include "CortexUMGCompactTreeTestTypes.generated.h"

/**
 * Test-only entry widget for list views and dynamic entry boxes: one TextBlock named EntryLabel.
 */
UCLASS()
class UCortexUMGCompactTreeEntryWidget : public UUserWidget, public IUserObjectListEntry
{
	GENERATED_BODY()

public:
	virtual bool Initialize() override
	{
		const bool bSuperInitialized = Super::Initialize();
		if (bSuperInitialized && WidgetTree && !WidgetTree->RootWidget)
		{
			UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("EntryLabel"));
			Label->SetText(FText::FromString(TEXT("Entry text")));
			WidgetTree->RootWidget = Label;
		}
		return bSuperInitialized;
	}
};
