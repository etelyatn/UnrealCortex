#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "Input/Reply.h"

#include "CortexUMGLiveInteractionTestTypes.generated.h"

/**
 * Test-only UserWidget host for the live interaction commands. Initialize builds one CanvasPanel
 * named "Root" that fills the viewport; tests add button/text/overlay children with explicit
 * CanvasPanel slots. The native input overrides record how synthetic act events were delivered,
 * including the capture/up ordering that a list row depends on.
 */
UCLASS()
class UCortexUMGLiveInteractionHostWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	UPROPERTY()
	int32 ButtonClickCount = 0;

	UPROPERTY()
	int32 SecondButtonClickCount = 0;

	UPROPERTY()
	int32 CommonClickCount = 0;

	UPROPERTY()
	int32 CommonDoubleClickCount = 0;

	UPROPERTY()
	int32 KeyDownCount = 0;

	UPROPERTY()
	FString LastKeyDown;

	bool bHandleKeyDown = false;

	UPROPERTY()
	int32 MouseDownCount = 0;

	UPROPERTY()
	int32 MouseUpCount = 0;

	UPROPERTY()
	int32 MouseDoubleClickCount = 0;

	UPROPERTY()
	int32 MouseWheelCount = 0;

	UPROPERTY()
	FString LastMouseDownButton;

	virtual bool Initialize() override
	{
		const bool bSuperInitialized = Super::Initialize();
		if (bSuperInitialized && WidgetTree && !WidgetTree->RootWidget)
		{
			UCanvasPanel* Root = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("Root"));
			WidgetTree->RootWidget = Root;
		}
		return bSuperInitialized;
	}

	UFUNCTION()
	void HandleTestButtonClicked()
	{
		++ButtonClickCount;
	}

	UFUNCTION()
	void HandleSecondButtonClicked()
	{
		++SecondButtonClickCount;
	}

	// Signature-compatible with CommonUI's OnButtonBaseClicked without a compile-time CommonUI dependency.
	UFUNCTION()
	void HandleTestCommonButtonClicked(UUserWidget* Button)
	{
		++CommonClickCount;
	}

	UFUNCTION()
	void HandleTestCommonButtonDoubleClicked(UUserWidget* Button)
	{
		++CommonDoubleClickCount;
	}

	virtual FReply NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent) override
	{
		++KeyDownCount;
		LastKeyDown = InKeyEvent.GetKey().ToString();
		if (bHandleKeyDown)
		{
			return FReply::Handled();
		}
		return Super::NativeOnKeyDown(InGeometry, InKeyEvent);
	}

	virtual FReply NativeOnMouseButtonDown(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent) override
	{
		++MouseDownCount;
		LastMouseDownButton = InMouseEvent.GetEffectingButton().ToString();
		// Capture like a capture-timing widget (STableRow) so the deferred release is observable.
		return FReply::Handled().CaptureMouse(TakeWidget());
	}

	virtual FReply NativeOnMouseButtonUp(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent) override
	{
		++MouseUpCount;
		return FReply::Handled().ReleaseMouseCapture();
	}

	virtual FReply NativeOnMouseButtonDoubleClick(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent) override
	{
		++MouseDoubleClickCount;
		// Unhandled is deliberate: the double-click delivery must invoke the target exactly once,
		// so a fallback route after an unhandled direct call would double-count here.
		return FReply::Unhandled();
	}

	virtual FReply NativeOnMouseWheel(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent) override
	{
		++MouseWheelCount;
		return FReply::Handled();
	}
};
