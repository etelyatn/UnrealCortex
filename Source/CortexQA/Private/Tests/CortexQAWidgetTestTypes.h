#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"

#include "CortexQAWidgetTestTypes.generated.h"

/**
 * Nested UserWidget holding an inner button for nested widget_name resolution tests.
 */
UCLASS()
class UCortexQANestedButtonWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	UPROPERTY()
	TObjectPtr<UButton> NestedButton;

	int32 NestedClickCount = 0;

	UFUNCTION()
	void HandleNestedClicked()
	{
		++NestedClickCount;
	}

	virtual bool Initialize() override
	{
		const bool bOk = Super::Initialize();
		if (bOk && WidgetTree && !WidgetTree->RootWidget)
		{
			UCanvasPanel* Root = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("NestedRoot"));
			WidgetTree->RootWidget = Root;

			NestedButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("NestedButton"));
			if (UCanvasPanelSlot* BtnSlot = Cast<UCanvasPanelSlot>(Root->AddChild(NestedButton)))
			{
				BtnSlot->SetPosition(FVector2D(0.0f, 0.0f));
				BtnSlot->SetSize(FVector2D(160.0f, 50.0f));
			}
			NestedButton->OnClicked.AddDynamic(this, &UCortexQANestedButtonWidget::HandleNestedClicked);
		}
		return bOk;
	}
};

/**
 * World-space WidgetComponent test screen:
 * - PrimaryButton at (20, 20) size 180x60
 * - NestedWidget (UCortexQANestedButtonWidget) at (220, 20) size 160x50
 * - ScrollList (UScrollBox) at (20, 100) size 360x140 with tall children for wheel tests
 * - PassiveLabel (UTextBlock, Visible) at (20, 260) size 200x40 for unhandled hover checks
 */
UCLASS()
class UCortexQAWorldTestWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	UPROPERTY()
	TObjectPtr<UButton> PrimaryButton;

	UPROPERTY()
	TObjectPtr<UCortexQANestedButtonWidget> NestedPanel;

	UPROPERTY()
	TObjectPtr<UScrollBox> ScrollList;

	UPROPERTY()
	TObjectPtr<UTextBlock> PassiveLabel;

	UPROPERTY()
	TObjectPtr<UButton> RotatedButton;

	int32 PrimaryClickCount = 0;
	int32 PrimaryPressCount = 0;
	int32 PrimaryReleaseCount = 0;
	int32 PrimaryHoverCount = 0;
	int32 RotatedClickCount = 0;

	UFUNCTION()
	void HandlePrimaryClicked()
	{
		++PrimaryClickCount;
	}

	UFUNCTION()
	void HandlePrimaryPressed()
	{
		++PrimaryPressCount;
	}

	UFUNCTION()
	void HandlePrimaryReleased()
	{
		++PrimaryReleaseCount;
	}

	UFUNCTION()
	void HandlePrimaryHovered()
	{
		++PrimaryHoverCount;
	}

	UFUNCTION()
	void HandleRotatedClicked()
	{
		++RotatedClickCount;
	}

	virtual bool Initialize() override
	{
		const bool bOk = Super::Initialize();
		if (bOk && WidgetTree && !WidgetTree->RootWidget)
		{
			UCanvasPanel* Root = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("RootCanvas"));
			WidgetTree->RootWidget = Root;

			PrimaryButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("PrimaryButton"));
			if (UCanvasPanelSlot* BtnSlot = Cast<UCanvasPanelSlot>(Root->AddChild(PrimaryButton)))
			{
				BtnSlot->SetPosition(FVector2D(20.0f, 20.0f));
				BtnSlot->SetSize(FVector2D(180.0f, 60.0f));
			}
			PrimaryButton->OnClicked.AddDynamic(this, &UCortexQAWorldTestWidget::HandlePrimaryClicked);
			PrimaryButton->OnPressed.AddDynamic(this, &UCortexQAWorldTestWidget::HandlePrimaryPressed);
			PrimaryButton->OnReleased.AddDynamic(this, &UCortexQAWorldTestWidget::HandlePrimaryReleased);
			PrimaryButton->OnHovered.AddDynamic(this, &UCortexQAWorldTestWidget::HandlePrimaryHovered);

			NestedPanel = WidgetTree->ConstructWidget<UCortexQANestedButtonWidget>(
				UCortexQANestedButtonWidget::StaticClass(), TEXT("NestedPanel"));
			if (UCanvasPanelSlot* NestedSlot = Cast<UCanvasPanelSlot>(Root->AddChild(NestedPanel)))
			{
				NestedSlot->SetPosition(FVector2D(220.0f, 20.0f));
				NestedSlot->SetSize(FVector2D(160.0f, 50.0f));
			}

			ScrollList = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass(), TEXT("ScrollList"));
			if (UCanvasPanelSlot* ScrollSlot = Cast<UCanvasPanelSlot>(Root->AddChild(ScrollList)))
			{
				ScrollSlot->SetPosition(FVector2D(20.0f, 100.0f));
				ScrollSlot->SetSize(FVector2D(360.0f, 140.0f));
			}
			for (int32 Index = 0; Index < 8; ++Index)
			{
				USizeBox* ItemBox = WidgetTree->ConstructWidget<USizeBox>(
					USizeBox::StaticClass(), *FString::Printf(TEXT("ScrollItem_%d"), Index));
				ItemBox->SetHeightOverride(50.0f);
				UTextBlock* ItemText = WidgetTree->ConstructWidget<UTextBlock>(
					UTextBlock::StaticClass(), *FString::Printf(TEXT("ScrollLabel_%d"), Index));
				ItemText->SetText(FText::FromString(FString::Printf(TEXT("Row %d"), Index)));
				ItemText->SetVisibility(ESlateVisibility::HitTestInvisible);
				ItemBox->AddChild(ItemText);
				ScrollList->AddChild(ItemBox);
			}

			PassiveLabel = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("PassiveLabel"));
			PassiveLabel->SetText(FText::FromString(TEXT("Passive")));
			PassiveLabel->SetVisibility(ESlateVisibility::Visible);
			if (UCanvasPanelSlot* LabelSlot = Cast<UCanvasPanelSlot>(Root->AddChild(PassiveLabel)))
			{
				LabelSlot->SetPosition(FVector2D(20.0f, 260.0f));
				LabelSlot->SetSize(FVector2D(200.0f, 40.0f));
			}

			RotatedButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("RotatedButton"));
			RotatedButton->SetRenderTransformAngle(90.0f);
			if (UCanvasPanelSlot* RotSlot = Cast<UCanvasPanelSlot>(Root->AddChild(RotatedButton)))
			{
				RotSlot->SetPosition(FVector2D(280.0f, 260.0f));
				RotSlot->SetSize(FVector2D(80.0f, 40.0f));
			}
			RotatedButton->OnClicked.AddDynamic(this, &UCortexQAWorldTestWidget::HandleRotatedClicked);
		}
		return bOk;
	}
};
