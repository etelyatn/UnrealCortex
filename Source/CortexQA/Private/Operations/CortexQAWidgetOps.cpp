#include "Operations/CortexQAWidgetOps.h"

#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Widget.h"
#include "Components/WidgetComponent.h"
#include "CortexCommandRouter.h"
#include "CortexQAUtils.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "GameFramework/Actor.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"
#include "Input/Events.h"
#include "Input/HittestGrid.h"
#include "Input/Reply.h"
#include "InputCoreTypes.h"
#include "Layout/WidgetPath.h"
#include "Widgets/SWidget.h"
#include "Widgets/SWindow.h"

namespace
{
constexpr int32 CortexQAVirtualUserBaseIndex = 99;
constexpr uint32 CortexQAPointerIndex = 0;

struct FCortexQAVirtualPointerState
{
	TSharedPtr<FSlateVirtualUserHandle> VirtualUser;
	TSet<FKey> PressedKeys;
	FVector2D LastPointerCoord = FVector2D::ZeroVector;
	FWeakWidgetPath LastHitPath;
	FDelegateHandle EndPIEHandle;
};

FCortexQAVirtualPointerState GVirtualPointerState;

FInputDeviceId ResolveInputDeviceForUser(const int32 UserIndex)
{
	FInputDeviceId DeviceId = INPUTDEVICEID_NONE;
	if (FSlateApplication::IsInitialized())
	{
		if (const TSharedPtr<FSlateUser> SlateUser = FSlateApplication::Get().GetUser(UserIndex))
		{
			DeviceId = IPlatformInputDeviceMapper::Get().GetPrimaryInputDeviceForUser(SlateUser->GetPlatformUserId());
		}
	}
	if (!DeviceId.IsValid())
	{
		DeviceId = IPlatformInputDeviceMapper::Get().GetDefaultInputDevice();
	}
	return DeviceId;
}

void ReleaseVirtualPointerState()
{
	if (FSlateApplication::IsInitialized() && GVirtualPointerState.VirtualUser.IsValid())
	{
		FSlateApplication& SlateApp = FSlateApplication::Get();
		const int32 UserIndex = GVirtualPointerState.VirtualUser->GetUserIndex();
		const FInputDeviceId DeviceId = ResolveInputDeviceForUser(UserIndex);
		const FModifierKeysState Modifiers;

		// 1. Clear hover FIRST using an off-desktop coordinate so hovered buttons receive OnMouseLeave
		//    before any teardown pointer-up (prevents SButton::OnMouseButtonUp from firing OnClicked).
		//    Synthetic: only hover state may change; never deliver OnMouseMove to the captor or start a drag.
		const FPointerEvent ClearHoverEvent(
			DeviceId,
			CortexQAPointerIndex,
			FVector2D(-100000.0, -100000.0),
			GVirtualPointerState.LastPointerCoord,
			GVirtualPointerState.PressedKeys,
			EKeys::Invalid,
			0.0f,
			Modifiers,
			UserIndex);
		SlateApp.RoutePointerMoveEvent(FWidgetPath(), ClearHoverEvent, true);

		if (TSharedPtr<FSlateUser> SlateUser = SlateApp.GetUser(UserIndex))
		{
			// Cancel an in-flight drag-drop before releasing pointers; the virtual user itself is destroyed
			// when the handle resets (unique handle), which discards its drag-detection state.
			if (SlateUser->IsDragDropping())
			{
				SlateUser->CancelDragDrop();
			}

			// 2. Route held-key release ONLY when a captor or previously recorded virtual path resolves;
			//    never pass an empty FWidgetPath without capture (Slate falls back to desktop hit-testing).
			FWidgetPath ReleasePath = SlateUser->GetCaptorPath(CortexQAPointerIndex);
			if (!ReleasePath.IsValid() && GVirtualPointerState.LastHitPath.IsValid())
			{
				GVirtualPointerState.LastHitPath.ToWidgetPath(ReleasePath);
			}

			const TArray<FKey> KeysToRelease = GVirtualPointerState.PressedKeys.Array();
			for (const FKey& Key : KeysToRelease)
			{
				// Remove before building the event to match UWidgetInteractionComponent::ReleasePointerKey semantics.
				GVirtualPointerState.PressedKeys.Remove(Key);
				if (ReleasePath.IsValid())
				{
					const FPointerEvent ReleaseEvent(
						DeviceId,
						CortexQAPointerIndex,
						GVirtualPointerState.LastPointerCoord,
						GVirtualPointerState.LastPointerCoord,
						GVirtualPointerState.PressedKeys,
						Key,
						0.0f,
						Modifiers,
						UserIndex);
					SlateApp.RoutePointerUpEvent(ReleasePath, ReleaseEvent);
				}
			}

			SlateUser->ReleaseAllCapture();
		}
		SlateApp.ClearUserFocus(UserIndex, EFocusCause::SetDirectly);
	}

	GVirtualPointerState.PressedKeys.Empty();
	GVirtualPointerState.LastPointerCoord = FVector2D::ZeroVector;
	GVirtualPointerState.LastHitPath = FWeakWidgetPath();
	// ~FSlateVirtualUserHandle automatically calls UnregisterUser once when the unique handle is released.
	GVirtualPointerState.VirtualUser.Reset();
}

void HandleEndPIEForWidgetOps(const bool bIsSimulating)
{
	(void)bIsSimulating;
	ReleaseVirtualPointerState();
}

TSharedPtr<FSlateVirtualUserHandle> EnsureVirtualUser()
{
	if (!FSlateApplication::IsInitialized())
	{
		return nullptr;
	}

	if (!GVirtualPointerState.EndPIEHandle.IsValid())
	{
		GVirtualPointerState.EndPIEHandle = FEditorDelegates::EndPIE.AddStatic(&HandleEndPIEForWidgetOps);
	}

	if (!GVirtualPointerState.VirtualUser.IsValid())
	{
		FSlateApplication& SlateApp = FSlateApplication::Get();
		// Probe VirtualUsers slots and adopt only an exclusively owned handle (refcount == 1)
		// so we never hijack a slot occupied by a UWidgetInteractionComponent.
		constexpr int32 MaxProbeSlots = 1024;
		for (int32 Offset = 0; Offset < MaxProbeSlots; ++Offset)
		{
			TSharedRef<FSlateVirtualUserHandle> Handle =
				SlateApp.FindOrCreateVirtualUser(CortexQAVirtualUserBaseIndex + Offset);
			if (Handle.IsUnique())
			{
				GVirtualPointerState.VirtualUser = Handle;
				break;
			}
		}
	}

	return GVirtualPointerState.VirtualUser;
}

bool TryGetStrictString(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, FString& OutValue)
{
	const TSharedPtr<FJsonValue> Value = Params.IsValid() ? Params->TryGetField(Field) : nullptr;
	if (!Value.IsValid() || Value->Type != EJson::String)
	{
		return false;
	}
	OutValue = Value->AsString();
	return !OutValue.IsEmpty();
}

bool TryGetStrictNumber(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, double& OutValue)
{
	const TSharedPtr<FJsonValue> Value = Params.IsValid() ? Params->TryGetField(Field) : nullptr;
	if (!Value.IsValid() || Value->Type != EJson::Number)
	{
		return false;
	}
	OutValue = Value->AsNumber();
	return FMath::IsFinite(OutValue);
}

enum class EWidgetInteractAction : uint8
{
	Click,
	Press,
	Release,
	Hover,
	Scroll
};

struct FWidgetInteractRequest
{
	FString ActorId;
	FString ComponentName;
	bool bHasComponent = false;
	EWidgetInteractAction Action = EWidgetInteractAction::Click;
	FString ActionName;
	FString WidgetName;
	bool bUseWidgetName = false;
	FVector2D RequestedCoord = FVector2D::ZeroVector;
	FKey MouseButton = EKeys::LeftMouseButton;
	float ScrollDelta = 0.0f;
};

bool ParseAction(const FString& ActionStr, EWidgetInteractAction& OutAction)
{
	if (ActionStr == TEXT("click"))
	{
		OutAction = EWidgetInteractAction::Click;
		return true;
	}
	if (ActionStr == TEXT("press"))
	{
		OutAction = EWidgetInteractAction::Press;
		return true;
	}
	if (ActionStr == TEXT("release"))
	{
		OutAction = EWidgetInteractAction::Release;
		return true;
	}
	if (ActionStr == TEXT("hover"))
	{
		OutAction = EWidgetInteractAction::Hover;
		return true;
	}
	if (ActionStr == TEXT("scroll"))
	{
		OutAction = EWidgetInteractAction::Scroll;
		return true;
	}
	return false;
}

bool ParseMouseButton(const FString& ButtonStr, FKey& OutKey)
{
	if (ButtonStr == TEXT("left"))
	{
		OutKey = EKeys::LeftMouseButton;
		return true;
	}
	if (ButtonStr == TEXT("right"))
	{
		OutKey = EKeys::RightMouseButton;
		return true;
	}
	if (ButtonStr == TEXT("middle"))
	{
		OutKey = EKeys::MiddleMouseButton;
		return true;
	}
	return false;
}

bool ParseRequest(const TSharedPtr<FJsonObject>& Params, FWidgetInteractRequest& OutReq, FCortexCommandResult& OutError)
{
	if (!Params.IsValid())
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params"));
		return false;
	}

	if (!TryGetStrictString(Params, TEXT("actor"), OutReq.ActorId))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required non-empty string param: actor"));
		return false;
	}

	if (!TryGetStrictString(Params, TEXT("action"), OutReq.ActionName) || !ParseAction(OutReq.ActionName, OutReq.Action))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Param 'action' must be one of: click, press, release, hover, scroll"));
		return false;
	}

	if (Params->HasField(TEXT("component")))
	{
		if (!TryGetStrictString(Params, TEXT("component"), OutReq.ComponentName))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("Param 'component' must be a non-empty string"));
			return false;
		}
		OutReq.bHasComponent = true;
	}

	const bool bHasWidgetName = Params->HasField(TEXT("widget_name"));
	const bool bHasX = Params->HasField(TEXT("x"));
	const bool bHasY = Params->HasField(TEXT("y"));

	if (bHasWidgetName)
	{
		if (bHasX || bHasY)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("Specify either 'widget_name' or 'x'/'y' coordinates, not both"));
			return false;
		}
		if (!TryGetStrictString(Params, TEXT("widget_name"), OutReq.WidgetName))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("Param 'widget_name' must be a non-empty string"));
			return false;
		}
		OutReq.bUseWidgetName = true;
	}
	else if (bHasX || bHasY)
	{
		if (!bHasX || !bHasY)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("Both 'x' and 'y' coordinates must be provided together"));
			return false;
		}
		double X = 0.0;
		double Y = 0.0;
		if (!TryGetStrictNumber(Params, TEXT("x"), X) || !TryGetStrictNumber(Params, TEXT("y"), Y) || X < 0.0 || Y < 0.0)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("Params 'x' and 'y' must be finite non-negative numbers"));
			return false;
		}
		OutReq.RequestedCoord = FVector2D(X, Y);
	}
	else
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Target required: provide either 'widget_name' or both 'x' and 'y'"));
		return false;
	}

	const bool bSupportsButton = OutReq.Action == EWidgetInteractAction::Click
		|| OutReq.Action == EWidgetInteractAction::Press
		|| OutReq.Action == EWidgetInteractAction::Release;
	if (Params->HasField(TEXT("button")))
	{
		if (!bSupportsButton)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("Param 'button' is only valid for click, press, or release actions"));
			return false;
		}
		FString ButtonStr;
		if (!TryGetStrictString(Params, TEXT("button"), ButtonStr) || !ParseMouseButton(ButtonStr, OutReq.MouseButton))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("Param 'button' must be one of: left, right, middle"));
			return false;
		}
	}

	if (OutReq.Action == EWidgetInteractAction::Scroll)
	{
		double Delta = 0.0;
		const bool bGotDelta = TryGetStrictNumber(Params, TEXT("scroll_delta"), Delta);
		const float DeltaFloat = static_cast<float>(Delta);
		if (!bGotDelta || !FMath::IsFinite(DeltaFloat) || FMath::IsNearlyZero(DeltaFloat))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("Param 'scroll_delta' is required for scroll and must be a finite non-zero float"));
			return false;
		}
		OutReq.ScrollDelta = DeltaFloat;
	}
	else if (Params->HasField(TEXT("scroll_delta")))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Param 'scroll_delta' is only valid for scroll action"));
		return false;
	}

	return true;
}

UWidgetComponent* ResolveWidgetComponent(
	AActor* Actor,
	const FWidgetInteractRequest& Req,
	FCortexCommandResult& OutError)
{
	if (Req.bHasComponent)
	{
		UActorComponent* Matched = nullptr;
		for (UActorComponent* Comp : Actor->GetComponents())
		{
			if (Comp != nullptr && Comp->GetName() == Req.ComponentName)
			{
				Matched = Comp;
				break;
			}
		}
		if (Matched == nullptr)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::ComponentNotFound,
				FString::Printf(TEXT("Component '%s' not found on actor '%s'"), *Req.ComponentName, *Actor->GetName()));
			return nullptr;
		}
		UWidgetComponent* WidgetComp = Cast<UWidgetComponent>(Matched);
		if (WidgetComp == nullptr)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::TypeMismatch,
				FString::Printf(TEXT("Component '%s' on actor '%s' is %s, not a WidgetComponent"),
					*Req.ComponentName, *Actor->GetName(), *Matched->GetClass()->GetName()));
			return nullptr;
		}
		return WidgetComp;
	}

	TArray<UWidgetComponent*> WidgetComponents;
	Actor->GetComponents(WidgetComponents);
	if (WidgetComponents.IsEmpty())
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::ComponentNotFound,
			FString::Printf(TEXT("Actor '%s' has no WidgetComponent"), *Actor->GetName()));
		return nullptr;
	}
	if (WidgetComponents.Num() > 1)
	{
		TArray<FString> Names;
		for (const UWidgetComponent* Comp : WidgetComponents)
		{
			Names.Add(Comp->GetName());
		}
		Names.Sort();
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AmbiguousComponent,
			FString::Printf(TEXT("Actor '%s' has multiple WidgetComponents (%s); specify 'component'"),
				*Actor->GetName(), *FString::Join(Names, TEXT(", "))));
		return nullptr;
	}

	return WidgetComponents[0];
}

void CollectWidgetTrees(UUserWidget* RootUserWidget, TArray<UUserWidget*>& OutUserWidgets)
{
	if (RootUserWidget == nullptr)
	{
		return;
	}

	TSet<const UUserWidget*> Visited;
	TArray<UUserWidget*> Queue;
	Queue.Add(RootUserWidget);
	Visited.Add(RootUserWidget);

	for (int32 Index = 0; Index < Queue.Num(); ++Index)
	{
		UUserWidget* Current = Queue[Index];
		OutUserWidgets.Add(Current);
		if (Current->WidgetTree == nullptr)
		{
			continue;
		}
		Current->WidgetTree->ForEachWidget([&Queue, &Visited](UWidget* Child)
		{
			if (UUserWidget* Nested = Cast<UUserWidget>(Child))
			{
				if (!Visited.Contains(Nested))
				{
					Visited.Add(Nested);
					Queue.Add(Nested);
				}
			}
		});
	}
}

UWidget* FindWidgetInHierarchy(UUserWidget* RootUserWidget, const FString& WidgetName)
{
	if (RootUserWidget == nullptr)
	{
		return nullptr;
	}

	const FName TargetFName(*WidgetName, FNAME_Find);
	if (TargetFName.IsNone())
	{
		return nullptr;
	}

	TArray<UUserWidget*> UserWidgets;
	CollectWidgetTrees(RootUserWidget, UserWidgets);

	for (UUserWidget* UserWidget : UserWidgets)
	{
		if (UserWidget->WidgetTree != nullptr)
		{
			if (UWidget* Found = UserWidget->WidgetTree->FindWidget(TargetFName))
			{
				return Found;
			}
		}
	}
	return nullptr;
}

TMap<const SWidget*, UWidget*> BuildSlateToUWidgetMap(UUserWidget* RootUserWidget)
{
	TMap<const SWidget*, UWidget*> Map;
	TArray<UUserWidget*> UserWidgets;
	CollectWidgetTrees(RootUserWidget, UserWidgets);

	for (UUserWidget* UserWidget : UserWidgets)
	{
		if (TSharedPtr<SWidget> RootSlate = UserWidget->GetCachedWidget())
		{
			Map.FindOrAdd(RootSlate.Get(), UserWidget);
		}
		if (UserWidget->WidgetTree == nullptr)
		{
			continue;
		}
		UserWidget->WidgetTree->ForEachWidget([&Map](UWidget* Widget)
		{
			if (Widget != nullptr)
			{
				if (TSharedPtr<SWidget> Cached = Widget->GetCachedWidget())
				{
					Map.Add(Cached.Get(), Widget);
				}
			}
		});
	}
	return Map;
}

TSharedPtr<FJsonObject> PointJson(const FVector2D& Point)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetNumberField(TEXT("x"), Point.X);
	Obj->SetNumberField(TEXT("y"), Point.Y);
	return Obj;
}
}

void FCortexQAWidgetOps::Shutdown()
{
	ReleaseVirtualPointerState();
	if (GVirtualPointerState.EndPIEHandle.IsValid())
	{
		FEditorDelegates::EndPIE.Remove(GVirtualPointerState.EndPIEHandle);
		GVirtualPointerState.EndPIEHandle.Reset();
	}
}

FCortexCommandResult FCortexQAWidgetOps::InteractWidget(const TSharedPtr<FJsonObject>& Params)
{
	FWidgetInteractRequest Req;
	FCortexCommandResult ParseError;
	if (!ParseRequest(Params, Req, ParseError))
	{
		return ParseError;
	}

	UWorld* PIEWorld = FCortexQAUtils::GetPIEWorld();
	if (PIEWorld == nullptr)
	{
		return FCortexQAUtils::PIENotActiveError();
	}

	AActor* Actor = FCortexQAUtils::FindActorByName(PIEWorld, Req.ActorId);
	if (Actor == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::ActorNotFound,
			FString::Printf(TEXT("Actor not found: %s"), *Req.ActorId));
	}

	FCortexCommandResult CompError;
	UWidgetComponent* WidgetComp = ResolveWidgetComponent(Actor, Req, CompError);
	if (WidgetComp == nullptr)
	{
		return CompError;
	}

	if (WidgetComp->GetWidgetSpace() != EWidgetSpace::World)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("WidgetComponent '%s' is not world-space (Space=Screen); drive screen-space UMG with umg.get_live_tree/umg.find_live/umg.act, or use editor.inject_mouse for raw coordinate input"),
				*WidgetComp->GetName()));
	}

	TSharedPtr<SWindow> VirtualWindow = WidgetComp->GetVirtualWindow();
	if (!VirtualWindow.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("WidgetComponent '%s' has no initialized virtual window yet"), *WidgetComp->GetName()));
	}

	FVector2D EffectiveDrawSize = WidgetComp->GetCurrentDrawSize();
	if (EffectiveDrawSize.X <= 0.0 || EffectiveDrawSize.Y <= 0.0)
	{
		EffectiveDrawSize = WidgetComp->GetDrawSize();
	}

	UUserWidget* RootUserWidget = WidgetComp->GetUserWidgetObject();
	FVector2D TargetCoord = Req.RequestedCoord;

	if (Req.bUseWidgetName)
	{
		if (RootUserWidget == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::WidgetNotFound,
				FString::Printf(TEXT("WidgetComponent '%s' has no UserWidget"), *WidgetComp->GetName()));
		}
		UWidget* TargetWidget = FindWidgetInHierarchy(RootUserWidget, Req.WidgetName);
		if (TargetWidget == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::WidgetNotFound,
				FString::Printf(TEXT("Widget '%s' not found in WidgetComponent '%s'"), *Req.WidgetName, *WidgetComp->GetName()));
		}
		if (!TargetWidget->GetCachedWidget().IsValid())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InteractionFailed,
				FString::Printf(TEXT("Widget '%s' has no built Slate widget"), *Req.WidgetName));
		}
		const FGeometry& ChildGeom = TargetWidget->GetCachedGeometry();
		const FVector2D LocalSize = ChildGeom.GetLocalSize();
		const double TransformDet = ChildGeom.GetAccumulatedRenderTransform().GetMatrix().Determinant();
		if (LocalSize.X <= 0.0 || LocalSize.Y <= 0.0 || FMath::IsNearlyZero(TransformDet))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InteractionFailed,
				FString::Printf(TEXT("Widget '%s' has zero or degenerate geometry (collapsed or not yet laid out)"), *Req.WidgetName));
		}
		const FGeometry& WindowGeom = VirtualWindow->GetCachedGeometry();
		if (WindowGeom.GetLocalSize().X <= 0.0 || WindowGeom.GetLocalSize().Y <= 0.0)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InteractionFailed,
				FString::Printf(TEXT("WidgetComponent '%s' virtual window geometry is unbuilt or zero-sized"),
					*WidgetComp->GetName()));
		}
		const FVector2D AbsCenter = ChildGeom.GetAbsolutePositionAtCoordinates(FVector2D(0.5, 0.5));
		TargetCoord = WindowGeom.AbsoluteToLocal(AbsCenter);
	}
	else if (EffectiveDrawSize.X <= 0.0 || EffectiveDrawSize.Y <= 0.0
		|| TargetCoord.X >= EffectiveDrawSize.X || TargetCoord.Y >= EffectiveDrawSize.Y)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InteractionFailed,
			FString::Printf(TEXT("Coordinate (%.1f, %.1f) is outside WidgetComponent '%s' draw size (%.0f x %.0f)"),
				TargetCoord.X, TargetCoord.Y, *WidgetComp->GetName(), EffectiveDrawSize.X, EffectiveDrawSize.Y));
	}

	const TSharedPtr<FSlateVirtualUserHandle> VirtualUser = EnsureVirtualUser();
	if (!VirtualUser.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotAvailable,
			TEXT("SlateApplication is not initialized"));
	}

	const int32 SlateUserIndex = VirtualUser->GetUserIndex();
	const FInputDeviceId DeviceId = ResolveInputDeviceForUser(SlateUserIndex);
	const TSharedPtr<FSlateUser> SlateUser = FSlateApplication::Get().GetUser(SlateUserIndex);
	const bool bHasCapture = SlateUser.IsValid() && SlateUser->HasCapture(CortexQAPointerIndex);

	const FVector2D LastCoord = WidgetComp->GetLastLocalHitLocation();
	TArray<FWidgetAndPointer> ArrangedWidgets = WidgetComp->GetHitWidgetPath(TargetCoord, /*bIgnoreEnabledStatus=*/false);

	// Treat hitting only the SVirtualWindow wrapper with no child widget as a miss.
	const bool bHitChild = ArrangedWidgets.Num() > 1
		|| (ArrangedWidgets.Num() == 1 && &ArrangedWidgets[0].Widget.Get() != VirtualWindow.Get());

	if (!bHitChild && !(Req.Action == EWidgetInteractAction::Release && bHasCapture))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InteractionFailed,
			FString::Printf(TEXT("No hit-testable widget at (%.1f, %.1f) on WidgetComponent '%s' (draw_size %.0fx%.0f)"),
				TargetCoord.X, TargetCoord.Y, *WidgetComp->GetName(), EffectiveDrawSize.X, EffectiveDrawSize.Y));
	}

	if ((Req.Action == EWidgetInteractAction::Press || Req.Action == EWidgetInteractAction::Click)
		&& GVirtualPointerState.PressedKeys.Contains(Req.MouseButton))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Pointer button '%s' is already pressed on the QA virtual pointer; release it first"),
				*Req.MouseButton.ToString()));
	}

	// Preserve the virtual window path even when no child widget was hit so release can still update
	// virtual-window hover (sending OnMouseLeave to previously hovered widgets) without leaking desktop moves.
	FWidgetPath VirtualWindowMovePath = !ArrangedWidgets.IsEmpty() ? FWidgetPath(CopyTemp(ArrangedWidgets)) : FWidgetPath();
	FWidgetPath HitPath = bHitChild ? FWidgetPath(MoveTemp(ArrangedWidgets)) : FWidgetPath();
	FSlateApplication& SlateApp = FSlateApplication::Get();
	const FModifierKeysState Modifiers;

	auto MakePointerEvent = [&](const FKey& EffectingButton, float WheelDelta)
	{
		return FPointerEvent(
			DeviceId,
			CortexQAPointerIndex,
			TargetCoord,
			LastCoord,
			GVirtualPointerState.PressedKeys,
			EffectingButton,
			WheelDelta,
			Modifiers,
			SlateUserIndex);
	};

	bool bHandled = false;
	GVirtualPointerState.LastPointerCoord = TargetCoord;
	GVirtualPointerState.LastHitPath = VirtualWindowMovePath.IsValid()
		? FWeakWidgetPath(VirtualWindowMovePath)
		: FWeakWidgetPath(HitPath);
	switch (Req.Action)
	{
	case EWidgetInteractAction::Hover:
		bHandled = SlateApp.RoutePointerMoveEvent(HitPath, MakePointerEvent(EKeys::Invalid, 0.0f), false);
		break;

	case EWidgetInteractAction::Press:
		SlateApp.RoutePointerMoveEvent(HitPath, MakePointerEvent(EKeys::Invalid, 0.0f), false);
		GVirtualPointerState.PressedKeys.Add(Req.MouseButton);
		bHandled = SlateApp.RoutePointerDownEvent(HitPath, MakePointerEvent(Req.MouseButton, 0.0f)).IsEventHandled();
		break;

	case EWidgetInteractAction::Release:
		// Update hover at the release coordinates inside the virtual window before releasing so an
		// off-widget release clears SButton::IsHovered and does not fire OnClicked via capture.
		// Synthetic: SButton arms drag detection on press, so a non-synthetic move past the drag
		// threshold could be consumed as a drag start instead of updating hover. An empty path means
		// the pointer left every previously hovered widget; it is a routing path, not a desktop hit
		// test, so nothing outside the virtual window can receive the move.
		SlateApp.RoutePointerMoveEvent(VirtualWindowMovePath, MakePointerEvent(EKeys::Invalid, 0.0f), true);
		// Remove before building the event to match UWidgetInteractionComponent::ReleasePointerKey semantics.
		GVirtualPointerState.PressedKeys.Remove(Req.MouseButton);
		bHandled = SlateApp.RoutePointerUpEvent(HitPath, MakePointerEvent(Req.MouseButton, 0.0f)).IsEventHandled();
		break;

	case EWidgetInteractAction::Click:
	{
		SlateApp.RoutePointerMoveEvent(HitPath, MakePointerEvent(EKeys::Invalid, 0.0f), false);
		GVirtualPointerState.PressedKeys.Add(Req.MouseButton);
		const FReply DownReply = SlateApp.RoutePointerDownEvent(HitPath, MakePointerEvent(Req.MouseButton, 0.0f));
		GVirtualPointerState.PressedKeys.Remove(Req.MouseButton);
		const FReply UpReply = SlateApp.RoutePointerUpEvent(HitPath, MakePointerEvent(Req.MouseButton, 0.0f));
		bHandled = DownReply.IsEventHandled() || UpReply.IsEventHandled();
		break;
	}

	case EWidgetInteractAction::Scroll:
		bHandled = SlateApp.RouteMouseWheelOrGestureEvent(
			HitPath,
			MakePointerEvent(EKeys::MouseWheelAxis, Req.ScrollDelta),
			nullptr).IsEventHandled();
		break;
	}

	WidgetComp->RequestRenderUpdate();

	const TMap<const SWidget*, UWidget*> SlateMap = BuildSlateToUWidgetMap(RootUserWidget);
	TArray<TSharedPtr<FJsonValue>> HitPathArray;
	UWidget* DeepestUWidget = nullptr;
	FString HitSlateWidget;

	if (HitPath.IsValid())
	{
		const FArrangedChildren::FArrangedWidgetArray& Widgets = HitPath.Widgets.GetInternalArray();
		if (!Widgets.IsEmpty())
		{
			HitSlateWidget = Widgets.Last().Widget->GetTypeAsString();
		}
		for (const FArrangedWidget& Entry : Widgets)
		{
			const SWidget* SlatePtr = &Entry.Widget.Get();
			if (SlatePtr == VirtualWindow.Get())
			{
				continue;
			}
			UWidget* FoundUWidget = SlateMap.FindRef(SlatePtr);
			if (FoundUWidget != nullptr)
			{
				DeepestUWidget = FoundUWidget;
			}
			TSharedPtr<FJsonObject> PathEntry = MakeShared<FJsonObject>();
			if (FoundUWidget != nullptr)
			{
				PathEntry->SetStringField(TEXT("widget"), FoundUWidget->GetName());
				PathEntry->SetStringField(TEXT("class"), FoundUWidget->GetClass()->GetName());
			}
			else
			{
				PathEntry->SetField(TEXT("widget"), MakeShared<FJsonValueNull>());
				PathEntry->SetField(TEXT("class"), MakeShared<FJsonValueNull>());
			}
			PathEntry->SetStringField(TEXT("slate_type"), Entry.Widget->GetTypeAsString());
			HitPathArray.Add(MakeShared<FJsonValueObject>(PathEntry));
		}
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("actor"), Actor->GetName());
	Data->SetStringField(TEXT("component"), WidgetComp->GetName());
	Data->SetStringField(TEXT("action"), Req.ActionName);
	Data->SetObjectField(TEXT("coordinates"), PointJson(TargetCoord));
	Data->SetObjectField(TEXT("draw_size"), PointJson(EffectiveDrawSize));
	Data->SetBoolField(TEXT("hit"), bHitChild);
	Data->SetBoolField(TEXT("handled"), bHandled);
	if (DeepestUWidget != nullptr)
	{
		Data->SetStringField(TEXT("hit_widget"), DeepestUWidget->GetName());
		Data->SetStringField(TEXT("hit_widget_class"), DeepestUWidget->GetClass()->GetName());
	}
	else
	{
		Data->SetField(TEXT("hit_widget"), MakeShared<FJsonValueNull>());
		Data->SetField(TEXT("hit_widget_class"), MakeShared<FJsonValueNull>());
	}
	if (!HitSlateWidget.IsEmpty())
	{
		Data->SetStringField(TEXT("hit_slate_widget"), HitSlateWidget);
	}
	else
	{
		Data->SetField(TEXT("hit_slate_widget"), MakeShared<FJsonValueNull>());
	}
	Data->SetArrayField(TEXT("hit_path"), HitPathArray);
	return FCortexCommandRouter::Success(Data);
}
