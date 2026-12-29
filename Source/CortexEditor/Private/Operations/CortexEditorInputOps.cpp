#include "Operations/CortexEditorInputOps.h"
#include "CortexEditorPIEState.h"
#include "Operations/CortexEditorCursorOps.h"
#include "CortexCommandRouter.h"
#include "EnhancedActionKeyMapping.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "Editor.h"
#include "Framework/Application/SlateUser.h"
#include "Framework/Commands/UICommandInfo.h"
#include "Kismet2/DebuggerCommands.h"
#include "Input/HittestGrid.h"
#include "Layout/WidgetPath.h"
#include "Widgets/SWindow.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "InputActionValue.h"
#include "InputCoreTypes.h"
#include "Framework/Application/SlateApplication.h"
#include "Containers/Ticker.h"
#include "Misc/PackageName.h"
#include "Types/ReflectionMetadata.h"
#include "Debugging/SlateDebugging.h"
#include "Widgets/SViewport.h"

namespace
{
FCortexCommandResult ValidateInputContext(const FCortexEditorPIEState& PIEState)
{
	if (PIEState.IsInputAdmissionBlocked())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("Input injection is unavailable while input cancellation is in progress"));
	}

	if (!PIEState.IsActive())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIENotActive,
			TEXT("PIE is not running. Call start_pie first."));
	}

	if (!FSlateApplication::IsInitialized())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotReady,
			TEXT("Slate application not initialized"));
	}

	return FCortexCommandRouter::Success(nullptr);
}

void EnsurePIEViewportFocus()
{
	if (!GEditor || !GEditor->PlayWorld || !GEngine || !FSlateApplication::IsInitialized())
	{
		return;
	}

	for (const FWorldContext& Context : GEngine->GetWorldContexts())
	{
		if (Context.WorldType == EWorldType::PIE && Context.GameViewport != nullptr)
		{
			const TSharedPtr<SViewport> ViewportWidget = Context.GameViewport->GetGameViewportWidget();
			if (ViewportWidget.IsValid())
			{
				FSlateApplication::Get().SetUserFocus(
					FSlateApplication::Get().GetUserIndexForKeyboard(),
					StaticCastSharedRef<SWidget>(ViewportWidget.ToSharedRef()),
					EFocusCause::SetDirectly);
				return;
			}
		}
	}
}

/** The game viewports of the running PIE session that have a widget. */
TArray<UGameViewportClient*> GetPIEViewportClients()
{
	TArray<UGameViewportClient*> Clients;
	if (!GEditor || !GEditor->PlayWorld || !GEngine)
	{
		return Clients;
	}
	for (const FWorldContext& Context : GEngine->GetWorldContexts())
	{
		if (Context.WorldType == EWorldType::PIE && Context.GameViewport != nullptr
			&& Context.GameViewport->GetGameViewportWidget().IsValid())
		{
			Clients.Add(Context.GameViewport);
		}
	}
	return Clients;
}

bool IsKeyboardFocusInsidePIEViewport()
{
	if (!FSlateApplication::IsInitialized())
	{
		return false;
	}

	const FSlateApplication& Slate = FSlateApplication::Get();
	const TSharedPtr<SWidget> Focused = Slate.GetUserFocusedWidget(Slate.GetUserIndexForKeyboard());
	if (!Focused.IsValid())
	{
		return false;
	}

	const TArray<UGameViewportClient*> PIEViewports = GetPIEViewportClients();
	for (const SWidget* Cursor = Focused.Get(); Cursor != nullptr; Cursor = Cursor->GetParentWidget().Get())
	{
		if (PIEViewports.ContainsByPredicate([Cursor](const UGameViewportClient* Client) { return Client->GetGameViewportWidget().Get() == Cursor; }))
		{
			return true;
		}
	}
	return false;
}

/**
 * Gives a key release to the game itself, past every widget, in each PIE viewport that still has the key down.
 * It also asks the player: a viewport that lost the focus forgets its keys, but the player can keep them.
 * Returns whether a viewport got the release.
 */
bool ReleaseKeyInPIEViewports(const FKeyEvent& KeyEvent)
{
	bool bSent = false;
	for (const UGameViewportClient* Client : GetPIEViewportClients())
	{
		const UWorld* World = Client->GetWorld();
		const APlayerController* Controller = World != nullptr ? World->GetFirstPlayerController() : nullptr;
		if ((Client->Viewport != nullptr && Client->Viewport->KeyState(KeyEvent.GetKey()))
			|| (Controller != nullptr && Controller->IsInputKeyDown(KeyEvent.GetKey())))
		{
			const TSharedPtr<SViewport> Widget = Client->GetGameViewportWidget();
			Widget->OnKeyUp(Widget->GetCachedGeometry(), KeyEvent);
			bSent = true;
		}
	}
	return bSent;
}

bool DispatchKeyEvent(const FKey& Key, EInputEvent EventType, bool bKeepFocus = false)
{
	if (!FSlateApplication::IsInitialized())
	{
		return false;
	}

	if (!bKeepFocus)
	{
		EnsurePIEViewportFocus();
	}

	const uint32 CharCode = 0;
	const uint32 KeyCode = 0;
	const FModifierKeysState ModifierKeys = FSlateApplication::Get().GetModifierKeys();
	const FKeyEvent KeyEvent(
		Key,
		ModifierKeys,
		FSlateApplication::Get().GetUserIndexForKeyboard(),
		false,
		CharCode,
		KeyCode);

	if (bKeepFocus && !IsKeyboardFocusInsidePIEViewport())
	{
		// The focus can leave PIE between a press and its release. An editor widget must not get the key, but the
		// game must get the release, or the key stays down there.
		return EventType == IE_Released && ReleaseKeyInPIEViewports(KeyEvent);
	}

	if (EventType == IE_Pressed)
	{
		return FSlateApplication::Get().ProcessKeyDownEvent(KeyEvent);
	}
	if (EventType == IE_Released)
	{
		return FSlateApplication::Get().ProcessKeyUpEvent(KeyEvent);
	}

	return false;
}

TSharedPtr<FJsonValue> CaptureKeyboardFocusedWidgetJson()
{
	if (!FSlateApplication::IsInitialized())
	{
		return MakeShared<FJsonValueNull>();
	}

	const FSlateApplication& Slate = FSlateApplication::Get();
	const TSharedPtr<SWidget> Focused = Slate.GetUserFocusedWidget(Slate.GetUserIndexForKeyboard());
	if (!Focused.IsValid())
	{
		return MakeShared<FJsonValueNull>();
	}

	// Walk up to the nearest UMG reflection metadata (handles compound widgets like EditableTextBox
	// whose internal SEditableText holds focus) without coupling CortexEditor to the UMG module.
	TSharedPtr<FReflectionMetaData> MetaData;
	for (const SWidget* Cursor = Focused.Get(); Cursor != nullptr; Cursor = Cursor->GetParentWidget().Get())
	{
		MetaData = Cursor->GetMetaData<FReflectionMetaData>();
		if (MetaData.IsValid())
		{
			break;
		}
	}

	TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
	if (MetaData.IsValid() && MetaData->Name != NAME_None)
	{
		Json->SetStringField(TEXT("name"), MetaData->Name.ToString());
	}
	else
	{
		Json->SetField(TEXT("name"), MakeShared<FJsonValueNull>());
	}
	if (MetaData.IsValid() && MetaData->Class.IsValid())
	{
		Json->SetStringField(TEXT("class"), MetaData->Class->GetName());
	}
	else
	{
		Json->SetField(TEXT("class"), MakeShared<FJsonValueNull>());
	}
	Json->SetStringField(TEXT("slate_type"), Focused->GetTypeAsString());
	return MakeShared<FJsonValueObject>(Json);
}

FKey ResolveMouseButton(const FString& ButtonString)
{
	if (ButtonString == TEXT("left"))
	{
		return EKeys::LeftMouseButton;
	}
	if (ButtonString == TEXT("right"))
	{
		return EKeys::RightMouseButton;
	}
	if (ButtonString == TEXT("middle"))
	{
		return EKeys::MiddleMouseButton;
	}

	return EKeys::Invalid;
}

FVector2D GetDefaultMousePosition()
{
	if (!FSlateApplication::IsInitialized())
	{
		return FVector2D(960.0f, 540.0f);
	}

	return FSlateApplication::Get().GetCursorPos();
}

bool DispatchMouseButtonEvent(const FKey& Button, const FVector2D& ScreenPos, EInputEvent EventType, bool bKeepFocus = false)
{
	if (!FSlateApplication::IsInitialized())
	{
		return false;
	}

	if (!bKeepFocus)
	{
		EnsurePIEViewportFocus();
	}

	TSet<FKey> PressedButtons;
	if (EventType == IE_Pressed)
	{
		PressedButtons.Add(Button);
	}

	const FPointerEvent PointerEvent(
		FSlateApplication::Get().GetUserIndexForMouse(),
		FSlateApplicationBase::CursorPointerIndex,
		ScreenPos,
		ScreenPos,
		PressedButtons,
		Button,
		0.0f,
		FSlateApplication::Get().GetModifierKeys());

	if (EventType == IE_Pressed)
	{
		return FSlateApplication::Get().ProcessMouseButtonDownEvent(nullptr, PointerEvent);
	}
	if (EventType == IE_Released)
	{
		return FSlateApplication::Get().ProcessMouseButtonUpEvent(PointerEvent);
	}

	return false;
}

/**
 * Records which Slate widget handled a pointer button event dispatched while this is alive. FReply does not name the
 * handler, so this listens to Slate's debugging broadcast, which fires once per handled reply.
 */
class FCortexPointerHandlerCapture
{
public:
	explicit FCortexPointerHandlerCapture(const EInputEvent EventType)
	{
#if WITH_SLATE_DEBUGGING
		Handle = FSlateDebugging::InputEvent.AddLambda(
			[this, bPress = EventType == IE_Pressed](const FSlateDebuggingInputEventArgs& Args)
			{
				const ESlateDebuggingInputEvent Type = Args.InputEventType;
				const bool bWanted = bPress
					? Type == ESlateDebuggingInputEvent::PreviewMouseButtonDown
						|| Type == ESlateDebuggingInputEvent::MouseButtonDown
						|| Type == ESlateDebuggingInputEvent::MouseButtonDoubleClick
					: Type == ESlateDebuggingInputEvent::MouseButtonUp;
				if (bWanted && !Handler.IsValid())
				{
					Handler = Args.HandlerWidget;
				}
			});
#endif
	}

	~FCortexPointerHandlerCapture()
	{
#if WITH_SLATE_DEBUGGING
		FSlateDebugging::InputEvent.Remove(Handle);
#endif
	}

	/** Writes Field onto Data when a widget handled the event; a pre-processor or nothing leaves it out. */
	void Write(FJsonObject& Data, const TCHAR* Field) const
	{
		if (!Handler.IsValid())
		{
			return;
		}
		const TSharedRef<FJsonObject> Description = MakeShared<FJsonObject>();
		Description->SetStringField(TEXT("slate_type"), Handler->GetTypeAsString());
		// UMG tags the Slate widget of each UWidget, so the nearest tag names the widget a caller knows.
		// Not FReflectionMetaData::GetWidgetOrParentMetaData: it skips a widget that belongs to no asset.
		TSharedPtr<FReflectionMetaData> MetaData;
		for (const SWidget* Widget = Handler.Get(); Widget && !MetaData; Widget = Widget->GetParentWidget().Get())
		{
			MetaData = Widget->GetMetaData<FReflectionMetaData>();
		}
		if (MetaData)
		{
			Description->SetStringField(TEXT("name"), MetaData->Name.ToString());
			if (const UClass* Class = MetaData->Class.Get())
			{
				Description->SetStringField(TEXT("class"), Class->GetName());
			}
			if (const UObject* Source = MetaData->SourceObject.Get())
			{
				Description->SetStringField(TEXT("object_path"), Source->GetPathName());
			}
		}
		Data.SetObjectField(Field, Description);
	}

private:
	TSharedPtr<SWidget> Handler;
	FDelegateHandle Handle;
};

/** A move with held buttons comes from where the held pointer was, and leaves the focus to the pressed widget. */
bool DispatchMouseMove(
	const FVector2D& ScreenPos,
	const TSet<FKey>& HeldButtons = TSet<FKey>(),
	const TOptional<FVector2D>& From = TOptional<FVector2D>())
{
	if (!FSlateApplication::IsInitialized())
	{
		return false;
	}

	if (HeldButtons.IsEmpty())
	{
		EnsurePIEViewportFocus();
	}

	const FVector2D LastPos = From.Get(FSlateApplication::Get().GetCursorPos());
	const FPointerEvent PointerEvent(
		FSlateApplication::Get().GetUserIndexForMouse(),
		FSlateApplicationBase::CursorPointerIndex,
		ScreenPos,
		LastPos,
		HeldButtons,
		EKeys::Invalid,
		0.0f,
		FSlateApplication::Get().GetModifierKeys());

	return FSlateApplication::Get().ProcessMouseMoveEvent(PointerEvent);
}

/** Releases a tapped key on a later core-ticker tick. */
void ScheduleKeyRelease(
	const TSharedPtr<FCortexEditorPIEState>& PIEState,
	const FKey& Key,
	const bool bKeepFocus,
	const float DelaySeconds)
{
	const uint32 ReleaseId = PIEState->AddPendingInputRelease(
		Key, [Key, bKeepFocus]() { DispatchKeyEvent(Key, IE_Released, bKeepFocus); });
	const TWeakPtr<FCortexEditorPIEState> WeakPIE = PIEState;
	const TSharedRef<FThreadSafeBool> CancelToken = PIEState->GetInputCancelToken();
	const FTSTicker::FDelegateHandle Handle = FCortexEditorPIEState::AddInputDelayTicker(
		FTickerDelegate::CreateLambda([Key, bKeepFocus, ReleaseId, WeakPIE, CancelToken](float) -> bool
		{
			if (*CancelToken)
			{
				return false;
			}
			const TSharedPtr<FCortexEditorPIEState> PIE = WeakPIE.Pin();
			if (PIE.IsValid() && PIE->IsActive() && FSlateApplication::IsInitialized())
			{
				PIE->ForgetPendingInputRelease(ReleaseId);
				DispatchKeyEvent(Key, IE_Released, bKeepFocus);
			}
			return false;
		}),
		DelaySeconds);
	PIEState->RegisterInputTickerHandle(Handle);
}

/** Releases a key that a sequence step pressed. */
void ReleaseHeldKey(const FString& KeyName)
{
	if (!FSlateApplication::IsInitialized())
	{
		return;
	}
	// The game goes first, because a widget that took the focus after the press can consume the release.
	// If the game does not have the key, a widget took the press, and keep leaves the focus where it is.
	FSlateApplication& Slate = FSlateApplication::Get();
	const FKey Key(*KeyName);
	const FKeyEvent KeyEvent(Key, Slate.GetModifierKeys(), Slate.GetUserIndexForKeyboard(), false, 0, 0);
	if (!ReleaseKeyInPIEViewports(KeyEvent))
	{
		// Not through InjectKey, which would also forget the releases other clients still have to come for this key.
		DispatchKeyEvent(Key, IE_Released, /*bKeepFocus=*/true);
	}
}

bool DispatchMouseScroll(const FVector2D& ScreenPos, float Delta)
{
	if (!FSlateApplication::IsInitialized())
	{
		return false;
	}

	EnsurePIEViewportFocus();

	const FPointerEvent WheelEvent(
		FSlateApplication::Get().GetUserIndexForMouse(),
		FSlateApplicationBase::CursorPointerIndex,
		ScreenPos,
		ScreenPos,
		TSet<FKey>(),
		EKeys::Invalid,
		Delta,
		FSlateApplication::Get().GetModifierKeys());

	return FSlateApplication::Get().ProcessMouseWheelOrGestureEvent(WheelEvent, nullptr);
}

/** The PlayWorld editor command bound to an explicit chord, or none when the chord is not an editor PIE shortcut. */
bool IsPlayWorldShortcutChord(const FInputChord& Chord, FString& OutCommandName)
{
	// Query the commands directly rather than the binding-manager context: the manager also applies
	// command filters, which can hide the very PIE chord that SGlobalPlayWorldActions will execute.
	const FPlayWorldCommands& Commands = FPlayWorldCommands::Get();
	const auto ChordMatches = [&Chord](const FInputChord& Active)
	{
		return Active.Key == Chord.Key && Active.bShift == Chord.bShift
			&& Active.bCtrl == Chord.bCtrl && Active.bAlt == Chord.bAlt && Active.bCmd == Chord.bCmd;
	};
	const TPair<const TSharedPtr<FUICommandInfo>*, const TCHAR*> Candidates[] = {
		{ &Commands.StopPlaySession, TEXT("StopPlaySession") },
		{ &Commands.ResumePlaySession, TEXT("ResumePlaySession") },
		{ &Commands.PausePlaySession, TEXT("PausePlaySession") },
		{ &Commands.TogglePlayPauseOfPlaySession, TEXT("TogglePlayPauseOfPlaySession") },
		{ &Commands.SingleFrameAdvance, TEXT("SingleFrameAdvance") },
		{ &Commands.PossessEjectPlayer, TEXT("PossessEjectPlayer") },
		{ &Commands.GetMouseControl, TEXT("GetMouseControl") },
		{ &Commands.LateJoinSession, TEXT("LateJoinSession") },
		{ &Commands.AbortExecution, TEXT("AbortExecution") },
		{ &Commands.ContinueExecution, TEXT("ContinueExecution") },
		{ &Commands.StepInto, TEXT("StepInto") },
		{ &Commands.StepOver, TEXT("StepOver") },
		{ &Commands.StepOut, TEXT("StepOut") },
	};
	for (const TPair<const TSharedPtr<FUICommandInfo>*, const TCHAR*>& Candidate : Candidates)
	{
		if (Candidate.Key->IsValid()
			&& (ChordMatches(*(*Candidate.Key)->GetActiveChord(EMultipleKeyBindingIndex::Primary))
				|| ChordMatches(*(*Candidate.Key)->GetActiveChord(EMultipleKeyBindingIndex::Secondary))))
		{
			OutCommandName = Candidate.Value;
			return true;
		}
	}
	return false;
}

/** The PlayWorld editor command bound to the live key chord. */
bool IsPlayWorldShortcut(const FKey& Key, FString& OutCommandName)
{
	if (!FSlateApplication::IsInitialized())
	{
		return false;
	}
	const FModifierKeysState ModifierKeys = FSlateApplication::Get().GetModifierKeys();
	const EModifierKey::Type Modifiers = EModifierKey::FromBools(
		ModifierKeys.IsControlDown(), ModifierKeys.IsAltDown(),
		ModifierKeys.IsShiftDown(), ModifierKeys.IsCommandDown());
	return IsPlayWorldShortcutChord(FInputChord(Key, Modifiers), OutCommandName);
}

/** The Slate widget path inside the PIE window only; never consults the OS window under the point. */
bool TryLocatePIEViewportPath(const FVector2D& ScreenPos, FWidgetPath& OutPath)
{
	FCortexPIEViewportTarget Target;
	if (!FCortexEditorCursorOps::ResolvePIEViewportTarget(Target)
		|| !Target.ViewportWidget.IsValid() || !Target.PIEWindow.IsValid())
	{
		return false;
	}
	if (!Target.PIEWindow->IsVisible() || !Target.PIEWindow->AcceptsInput())
	{
		return false;
	}
	FSlateApplication& Slate = FSlateApplication::Get();
	// A captor outside PIE would receive the release/wheel ahead of the supplied path; refuse instead of leaking.
	if (const TSharedPtr<FSlateUser> MouseUser = Slate.GetUser(Slate.GetUserIndexForMouse()))
	{
		if (MouseUser->HasCapture(FSlateApplicationBase::CursorPointerIndex))
		{
			const FWidgetPath CaptorPath = MouseUser->GetCaptorPath(FSlateApplicationBase::CursorPointerIndex);
			if (!CaptorPath.IsValid() || !CaptorPath.ContainsWidget(Target.ViewportWidget.Get()))
			{
				return false;
			}
		}
	}
	TArray<FWidgetAndPointer> WidgetsAndCursors = Target.PIEWindow->GetHittestGrid().GetBubblePath(
		ScreenPos, /*CursorRadius=*/0.0f, /*bIgnoreEnabledStatus=*/false, Slate.GetUserIndexForMouse());
	OutPath = FWidgetPath(WidgetsAndCursors);
	return OutPath.IsValid() && OutPath.ContainsWidget(Target.ViewportWidget.Get());
}

/**
 * The pointer captor inside the PIE window, used for a release whose screen point left the viewport while the press
 * was held: the widget that took the press still owns the capture, so the release must reach it.
 */
bool TryLocatePIECaptorPath(FWidgetPath& OutPath)
{
	FCortexPIEViewportTarget Target;
	if (!FCortexEditorCursorOps::ResolvePIEViewportTarget(Target) || !Target.ViewportWidget.IsValid())
	{
		return false;
	}
	FSlateApplication& Slate = FSlateApplication::Get();
	const TSharedPtr<FSlateUser> MouseUser = Slate.GetUser(Slate.GetUserIndexForMouse());
	if (!MouseUser.IsValid() || !MouseUser->HasCapture(FSlateApplicationBase::CursorPointerIndex))
	{
		return false;
	}
	const FWidgetPath CaptorPath = MouseUser->GetCaptorPath(FSlateApplicationBase::CursorPointerIndex);
	if (!CaptorPath.IsValid() || !CaptorPath.ContainsWidget(Target.ViewportWidget.Get()))
	{
		return false;
	}
	OutPath = CaptorPath;
	return true;
}

/** The direct route promises not to move the real pointer; a widget reply that repositions it is undone. */
struct FCortexDirectPointerCursorGuard
{
	FCortexDirectPointerCursorGuard()
		: Before(FSlateApplication::Get().GetCursorPos())
	{
	}

	~FCortexDirectPointerCursorGuard()
	{
		FSlateApplication& Slate = FSlateApplication::Get();
		if (FVector2D::Distance(Slate.GetCursorPos(), Before) > 2.0)
		{
			Slate.SetCursorPos(Before);
		}
	}

	FVector2D Before;
};

/**
 * Routes a pointer move inside an already hit-tested path. Returns whether a widget handled it. Slate starts a drag
 * only from a move that is not synthetic.
 */
bool RouteDirectPointerMove(
	const FWidgetPath& Path,
	const FVector2D& ScreenPos,
	const FVector2D& LastScreenPos,
	const TSet<FKey>& PressedButtons,
	const bool bSynthetic = true)
{
	FSlateApplication& Slate = FSlateApplication::Get();
	const FPointerEvent PointerEvent(
		Slate.GetUserIndexForMouse(),
		FSlateApplicationBase::CursorPointerIndex,
		ScreenPos,
		LastScreenPos,
		PressedButtons,
		EKeys::Invalid,
		0.0f,
		Slate.GetModifierKeys());
	return Slate.RoutePointerMoveEvent(Path, PointerEvent, bSynthetic);
}

bool DispatchDirectMouseButton(const FVector2D& ScreenPos, const FKey& Button, const EInputEvent EventType, bool& bOutHandled)
{
	bOutHandled = false;
	FCortexDirectPointerCursorGuard CursorGuard;
	FWidgetPath Path;
	if (TryLocatePIEViewportPath(ScreenPos, Path))
	{
		// SButton runs its click only while hovered, yet answers handled either way, so give the widgets under the
		// point their hover first. The release does it again: a pointer move during the hold takes the hover away.
		// The button counts as held in that second move, as it does for a real pointer.
		RouteDirectPointerMove(Path, ScreenPos, ScreenPos,
			EventType == IE_Released ? TSet<FKey>{ Button } : TSet<FKey>());
	}
	// A held press keeps the capture even if its point left the viewport (window moved, layout changed).
	else if (EventType != IE_Released || !TryLocatePIECaptorPath(Path))
	{
		return false;
	}
	FSlateApplication& Slate = FSlateApplication::Get();
	TSet<FKey> PressedButtons;
	if (EventType == IE_Pressed)
	{
		PressedButtons.Add(Button);
	}
	const FPointerEvent PointerEvent(
		Slate.GetUserIndexForMouse(),
		FSlateApplicationBase::CursorPointerIndex,
		ScreenPos,
		ScreenPos,
		PressedButtons,
		Button,
		0.0f,
		Slate.GetModifierKeys());
	if (EventType == IE_Pressed)
	{
		// Without the focus Slate gives it to the viewport after the press, and a game viewport that gets it from the
		// mouse takes the capture away from the pressed widget.
		EnsurePIEViewportFocus();
		bOutHandled = Slate.RoutePointerDownEvent(Path, PointerEvent).IsEventHandled();
		return true;
	}
	if (EventType == IE_Released)
	{
		bOutHandled = Slate.RoutePointerUpEvent(Path, PointerEvent).IsEventHandled();
		return true;
	}
	return true;
}

bool DispatchDirectMouseMove(
	const FVector2D& ScreenPos,
	bool& bOutHandled,
	const TSet<FKey>& HeldButtons = TSet<FKey>(),
	const TOptional<FVector2D>& From = TOptional<FVector2D>())
{
	bOutHandled = false;
	FCortexDirectPointerCursorGuard CursorGuard;
	FWidgetPath Path;
	// A held pointer can leave the viewport: the widget that captured it still follows.
	if (!TryLocatePIEViewportPath(ScreenPos, Path) && (HeldButtons.IsEmpty() || !TryLocatePIECaptorPath(Path)))
	{
		return false;
	}
	bOutHandled = RouteDirectPointerMove(Path, ScreenPos, From.Get(FSlateApplication::Get().GetCursorPos()), HeldButtons,
		/*bSynthetic=*/HeldButtons.IsEmpty());
	return true;
}

/**
 * Moves the pointer, with the held buttons. The screen route places the real cursor when the point is inside the PIE
 * viewport, and writes where it went to InOutScreenPos. Returns false when the direct route finds no PIE widget.
 */
bool MoveMousePointer(
	FCortexEditorPIEState& PIEState,
	FVector2D& InOutScreenPos,
	const bool bDirectRoute,
	bool& bOutHandled,
	bool& bOutCursorMoved)
{
	bOutHandled = false;
	bOutCursorMoved = false;
	TSet<FKey> HeldButtons;
	TOptional<FVector2D> From;
	for (const TPair<FKey, FCortexEditorPIEState::FHeldMouseButton>& Held : PIEState.GetHeldMouseButtons())
	{
		HeldButtons.Add(Held.Key);
		From = Held.Value.ScreenPos;
	}

	if (bDirectRoute)
	{
		if (!DispatchDirectMouseMove(InOutScreenPos, bOutHandled, HeldButtons, From))
		{
			return false;
		}
	}
	else
	{
		// #305: place the real cursor so the platform re-sample keeps the injected hover. Outside the PIE
		// viewport (or without a cursor/viewport, or under hidden-cursor capture) the Slate-only move is kept.
		FVector2D PlacedPosition = InOutScreenPos;
		bOutCursorMoved = FCortexEditorCursorOps::TryPlaceCursorAtScreenPosition(InOutScreenPos, PlacedPosition);
		if (bOutCursorMoved)
		{
			InOutScreenPos = PlacedPosition;
		}
		bOutHandled = DispatchMouseMove(InOutScreenPos, HeldButtons, From);
	}

	PIEState.MoveHeldMouseButtons(InOutScreenPos);
	return true;
}

/** Undoes the cursor lock and the raw mouse mode that a widget asks for along with its mouse capture. */
void GiveBackRealMouse()
{
	FSlateApplication& Slate = FSlateApplication::Get();
	Slate.ProcessExternalReply(FWidgetPath(), FReply::Handled().ReleaseMouseLock(),
		Slate.GetUserIndexForMouse(), FSlateApplication::CursorPointerIndex);
	const TSharedPtr<GenericApplication> Platform = Slate.GetPlatformApplication();
	if (Platform.IsValid() && Platform->IsUsingHighPrecisionMouseMode())
	{
		Platform->SetHighPrecisionMouseMode(false, nullptr);
		Platform->SetCapture(nullptr);
	}
}

/**
 * Slate gives a press the mouse capture only while the application is active, and an editor that is driven remotely
 * usually is not. Without capture nothing can be dragged. A background editor still must not take the real cursor.
 */
class FCortexCaptureInBackground
{
public:
	FCortexCaptureInBackground()
		: Slate(FSlateApplication::Get())
		, bHandledBefore(Slate.GetHandleDeviceInputWhenApplicationNotActive())
	{
		Slate.SetHandleDeviceInputWhenApplicationNotActive(true);
	}

	~FCortexCaptureInBackground()
	{
		Slate.SetHandleDeviceInputWhenApplicationNotActive(bHandledBefore);
		if (!bHandledBefore && !Slate.IsActive())
		{
			GiveBackRealMouse();
		}
	}

	UE_NONCOPYABLE(FCortexCaptureInBackground);

private:
	FSlateApplication& Slate;
	const bool bHandledBefore;
};

/** Presses the button and names the widget that handled it in Data. False when the direct route finds no PIE widget. */
bool PressMouseButton(
	const FVector2D& ScreenPos,
	const FKey& Button,
	const bool bDirectRoute,
	FJsonObject& Data,
	bool& bOutHandled)
{
	TOptional<FCortexPointerHandlerCapture> PressHandler;
	if (bDirectRoute)
	{
		PressHandler.Emplace(IE_Pressed);
		// The direct route supplies its own widget path, so the press does not need a prior hover move —
		// and skipping it keeps the promise that a routed click never moves the OS cursor.
		if (!DispatchDirectMouseButton(ScreenPos, Button, IE_Pressed, bOutHandled))
		{
			return false;
		}
	}
	else
	{
		// A real click moves to the point first. The move is Slate-only: click never moves the OS cursor (#305).
		DispatchMouseMove(ScreenPos);
		PressHandler.Emplace(IE_Pressed);
		bOutHandled = DispatchMouseButtonEvent(Button, ScreenPos, IE_Pressed);
	}
	PressHandler->Write(Data, TEXT("press_handler"));
	return true;
}

/** Lets go of a held button without a button up over any widget, so nothing is clicked or dropped. */
void LetGoOfMouseButton(const FKey& Button)
{
	if (!FSlateApplication::IsInitialized())
	{
		return;
	}
	FSlateApplication& Slate = FSlateApplication::Get();
	if (Slate.IsDragDropping())
	{
		Slate.CancelDragDrop();
	}
	if (const TSharedPtr<FSlateUser> MouseUser = Slate.GetUser(Slate.GetUserIndexForMouse()))
	{
		if (MouseUser->HasCapture(FSlateApplicationBase::CursorPointerIndex))
		{
			MouseUser->ReleaseCapture(FSlateApplicationBase::CursorPointerIndex);
			GiveBackRealMouse();
		}
	}
	// Takes the button out of Slate's pressed set. No widget is at this point.
	const FVector2D Nowhere(-100000.0, -100000.0);
	Slate.ProcessMouseButtonUpEvent(FPointerEvent(
		Slate.GetUserIndexForMouse(),
		FSlateApplicationBase::CursorPointerIndex,
		Nowhere,
		Nowhere,
		TSet<FKey>(),
		Button,
		0.0f,
		Slate.GetModifierKeys()));
}

/**
 * Releases a held button where its pointer is, as a click does after its hold, and answers the click that waits
 * for it. Also for a closed connection or a refused sequence step.
 */
void ReleaseHeldMouseButton(FCortexEditorPIEState& PIEState, const FKey& Button)
{
	const FCortexEditorPIEState::FHeldMouseButton* const Found = PIEState.GetHeldMouseButtons().Find(Button);
	if (Found == nullptr)
	{
		return;
	}
	const FCortexEditorPIEState::FHeldMouseButton Held = *Found;
	PIEState.ForgetHeldMouseButton(Button);
	if (!FSlateApplication::IsInitialized())
	{
		return;
	}
	const TSharedRef<FJsonObject> Release = MakeShared<FJsonObject>();
	bool bHandled = false;
	{
		const FCortexPointerHandlerCapture ReleaseHandler(IE_Released);
		if (!Held.bDirectRoute)
		{
			// A click refocuses PIE as it always has; a held press leaves the focus where it went.
			bHandled = DispatchMouseButtonEvent(Button, Held.ScreenPos, IE_Released, /*bKeepFocus=*/!Held.bClick);
		}
		else if (!DispatchDirectMouseButton(Held.ScreenPos, Button, IE_Released, bHandled))
		{
			Held.Abort();
		}
		ReleaseHandler.Write(*Release, TEXT("release_handler"));
	}
	if (Held.Answer)
	{
		Held.Answer(bHandled, *Release);
	}
}

/** Ends what holds the button before another press of it: a click in flight completes, a press is let go. */
void TakeOverMouseButton(FCortexEditorPIEState& PIEState, const FKey& Button)
{
	const FCortexEditorPIEState::FHeldMouseButton* const Held = PIEState.GetHeldMouseButtons().Find(Button);
	if (Held == nullptr)
	{
		return;
	}
	if (Held->bClick)
	{
		ReleaseHeldMouseButton(PIEState, Button);
		return;
	}
	PIEState.ForgetHeldMouseButton(Button);
	LetGoOfMouseButton(Button);
}

/** Records a button that a press or a click holds. Returns the id of this hold. */
uint32 HoldInjectedMouseButton(
	const TSharedPtr<FCortexEditorPIEState>& PIEState,
	const FKey& Button,
	const FVector2D& ScreenPos,
	const bool bDirectRoute,
	const bool bClick,
	TFunction<void(bool, const FJsonObject&)>&& Answer = TFunction<void(bool, const FJsonObject&)>())
{
	FCortexEditorPIEState::FHeldMouseButton Held;
	Held.ScreenPos = ScreenPos;
	Held.bDirectRoute = bDirectRoute;
	Held.bClick = bClick;
	Held.Answer = MoveTemp(Answer);
	Held.Abort = [Button]() { LetGoOfMouseButton(Button); };
	const uint32 ReleaseId = PIEState->AddPendingInputRelease(
		EKeys::Invalid,
		[WeakPIE = TWeakPtr<FCortexEditorPIEState>(PIEState), Button]()
		{
			if (const TSharedPtr<FCortexEditorPIEState> PIE = WeakPIE.Pin())
			{
				ReleaseHeldMouseButton(*PIE, Button);
			}
		});
	Held.ReleaseId = ReleaseId;
	PIEState->HoldMouseButton(Button, MoveTemp(Held));
	return ReleaseId;
}

/**
 * Releases a click on a later core-ticker tick. A table row captures the mouse in OnMouseButtonDown and runs its
 * selection and item-click delegate only from OnMouseButtonUp while it still holds the capture, so a press and a
 * release dispatched inside one call never select. The ticker keeps the event ordering of a real click.
 */
void ScheduleMouseRelease(
	const TSharedPtr<FCortexEditorPIEState>& PIEState,
	const FKey Button,
	const uint32 ReleaseId,
	const float DelaySeconds)
{
	const TWeakPtr<FCortexEditorPIEState> WeakPIE = PIEState;
	const TSharedRef<FThreadSafeBool> CancelToken = PIEState->GetInputCancelToken();
	const FTSTicker::FDelegateHandle Handle = FCortexEditorPIEState::AddInputDelayTicker(
		FTickerDelegate::CreateLambda([Button, ReleaseId, WeakPIE, CancelToken](float) -> bool
		{
			if (*CancelToken)
			{
				return false;
			}
			const TSharedPtr<FCortexEditorPIEState> PIE = WeakPIE.Pin();
			if (!PIE.IsValid() || !PIE->IsActive() || !FSlateApplication::IsInitialized())
			{
				// The session ended between the press and the release; its cancellation owns the pending reply.
				return false;
			}

			// Another command may have released the button already, and answered for the click.
			const FCortexEditorPIEState::FHeldMouseButton* const Held = PIE->GetHeldMouseButtons().Find(Button);
			if (Held != nullptr && Held->ReleaseId == ReleaseId)
			{
				ReleaseHeldMouseButton(*PIE, Button);
			}
			return false;
		}),
		DelaySeconds);
	PIEState->RegisterInputTickerHandle(Handle);
}

bool DispatchDirectMouseScroll(const FVector2D& ScreenPos, const float Delta, bool& bOutHandled)
{
	bOutHandled = false;
	FCortexDirectPointerCursorGuard CursorGuard;
	FWidgetPath Path;
	if (!TryLocatePIEViewportPath(ScreenPos, Path))
	{
		return false;
	}
	FSlateApplication& Slate = FSlateApplication::Get();
	const FPointerEvent WheelEvent(
		Slate.GetUserIndexForMouse(),
		FSlateApplicationBase::CursorPointerIndex,
		ScreenPos,
		ScreenPos,
		TSet<FKey>(),
		EKeys::Invalid,
		Delta,
		Slate.GetModifierKeys());
	bOutHandled = Slate.RouteMouseWheelOrGestureEvent(Path, WheelEvent, nullptr).IsEventHandled();
	return true;
}

/**
 * Resolves the PIE game world's Enhanced Input subsystem and the canonical action name to the
 * actual (transient or asset) UInputAction object. Shared by single-shot and continuous commands.
 */
FCortexCommandResult ResolveEnhancedInputTarget(
	const FString& ActionName,
	UEnhancedInputLocalPlayerSubsystem*& OutSubsystem,
	UInputAction*& OutAction)
{
	OutSubsystem = nullptr;
	OutAction = nullptr;

	if (!GEditor || !GEditor->PlayWorld)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIENotActive,
			TEXT("PIE world not available"));
	}

	APlayerController* PlayerController = GEditor->PlayWorld->GetFirstPlayerController();
	if (!PlayerController)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("No player controller in PIE world"));
	}

	ULocalPlayer* LocalPlayer = PlayerController->GetLocalPlayer();
	if (!LocalPlayer)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("No local player in PIE world"));
	}

	UEnhancedInputLocalPlayerSubsystem* Subsystem =
		LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
	if (!Subsystem)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("Enhanced Input subsystem not available"));
	}

	FString ResolveError;
	UInputAction* FoundAction = FCortexEditorInputOps::ResolveInputActionObject(ActionName, ResolveError);
	if (!FoundAction)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InputActionNotFound, ResolveError);
	}

	OutSubsystem = Subsystem;
	OutAction = FoundAction;
	return FCortexCommandRouter::Success(nullptr);
}

/** The one mapped key a mapped_keys action step presses; enforces the PlayWorld guard before dispatch. */
FCortexCommandResult ResolveMappedKeyForAction(
	const FString& ActionName,
	const bool bAllowEditorShortcut,
	FKey& OutKey,
	TArray<FKey>& OutMappedKeys)
{
	UEnhancedInputLocalPlayerSubsystem* Subsystem = nullptr;
	UInputAction* Action = nullptr;
	const FCortexCommandResult TargetResult = ResolveEnhancedInputTarget(ActionName, Subsystem, Action);
	if (!TargetResult.bSuccess)
	{
		return TargetResult;
	}

	OutMappedKeys.Reset();
	for (const FKey& MappedKey : Subsystem->QueryKeysMappedToAction(Action))
	{
		if (MappedKey.IsValid())
		{
			OutMappedKeys.AddUnique(MappedKey);
		}
	}
	if (OutMappedKeys.Num() == 0)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(
				TEXT("No keys are currently mapped to action %s; delivery=mapped_keys needs an active key mapping (use inject_key otherwise)"),
				*ActionName));
	}
	OutMappedKeys.Sort([](const FKey& Left, const FKey& Right)
	{
		return Left.ToString() < Right.ToString();
	});

	// One key is enough to drive the binding; pressing every mapped key would trigger CommonUI
	// once per key and can flip the input type through a gamepad key. Prefer a keyboard key.
	OutKey = OutMappedKeys[0];
	for (const FKey& Candidate : OutMappedKeys)
	{
		if (!Candidate.IsGamepadKey() && !Candidate.IsMouseButton())
		{
			OutKey = Candidate;
			break;
		}
	}

	if (!bAllowEditorShortcut)
	{
		FString EditorShortcut;
		if (IsPlayWorldShortcut(OutKey, EditorShortcut))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(
					TEXT("Action %s is mapped to key %s, which is bound to the editor's PlayWorld.%s shortcut and would alter the PIE session; pass allow_editor_shortcut=true to dispatch it anyway"),
					*ActionName, *OutKey.ToString(), *EditorShortcut));
		}
	}
	return FCortexCommandRouter::Success(nullptr);
}

/**
 * Strict field accessors. The JSON `TryGet*Field` helpers coerce between types (e.g. the numeric
 * string "50" becomes a number, a number becomes a string), which would silently accept malformed
 * requests. These helpers require the exact JSON type so wrong types fail closed as INVALID_FIELD.
 */
bool TryGetStrictStringField(const TSharedPtr<FJsonObject>& Params, const TCHAR* FieldName, FString& OutValue)
{
	const TSharedPtr<FJsonValue> FieldValue = Params.IsValid() ? Params->TryGetField(FieldName) : nullptr;
	if (!FieldValue.IsValid() || FieldValue->Type != EJson::String)
	{
		return false;
	}
	OutValue = FieldValue->AsString();
	return true;
}

bool TryParseInjectKeyFocusMode(
	const TSharedPtr<FJsonObject>& Params,
	bool& bOutKeepFocus,
	FString& OutError)
{
	bOutKeepFocus = false;
	if (!Params.IsValid() || !Params->HasField(TEXT("focus")))
	{
		return true;
	}

	FString FocusMode;
	if (!TryGetStrictStringField(Params, TEXT("focus"), FocusMode)
		|| (FocusMode != TEXT("viewport") && FocusMode != TEXT("keep")))
	{
		OutError = TEXT("Invalid focus: expected viewport or keep");
		return false;
	}

	bOutKeepFocus = (FocusMode == TEXT("keep"));
	return true;
}

bool TryGetStrictNumberField(const TSharedPtr<FJsonObject>& Params, const TCHAR* FieldName, double& OutValue)
{
	const TSharedPtr<FJsonValue> FieldValue = Params.IsValid() ? Params->TryGetField(FieldName) : nullptr;
	if (!FieldValue.IsValid() || FieldValue->Type != EJson::Number)
	{
		return false;
	}
	OutValue = FieldValue->AsNumber();
	return true;
}

/**
 * Parses the optional `value` param as a finite scalar or an object of x/y/z numbers, shaped to
 * the action's declared value type. Absent values default to a magnitude of 1 on the used axes.
 * Returns false with a caller-facing reason for malformed, non-numeric or non-finite data.
 */
bool ParseInputActionValue(
	EInputActionValueType ValueType,
	const TSharedPtr<FJsonObject>& Params,
	FInputActionValue& OutValue,
	FString& OutError)
{
	FVector Value = FVector(1.0, 0.0, 0.0);

	const TSharedPtr<FJsonValue> ValueField =
		Params.IsValid() ? Params->TryGetField(TEXT("value")) : nullptr;
	if (ValueField.IsValid())
	{
		const TSharedPtr<FJsonValue>& Field = ValueField;

		if (Field->Type == EJson::Number)
		{
			const double Scalar = Field->AsNumber();
			if (!FMath::IsFinite(Scalar))
			{
				OutError = TEXT("value must be finite");
				return false;
			}
			Value = FVector(Scalar, 0.0, 0.0);
		}
		else if (Field->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject>& ValueObject = Field->AsObject();
			if (!ValueObject.IsValid())
			{
				OutError = TEXT("value must be a finite number or an object with numeric x/y/z");
				return false;
			}

			static const TCHAR* const Components[] = { TEXT("x"), TEXT("y"), TEXT("z") };
			const int32 NumComponents = static_cast<int32>(UE_ARRAY_COUNT(Components));
			Value = FVector::ZeroVector;
			for (int32 AxisIndex = 0; AxisIndex < NumComponents; ++AxisIndex)
			{
				const TSharedPtr<FJsonValue> ComponentValue = ValueObject->TryGetField(Components[AxisIndex]);
				if (!ComponentValue.IsValid())
				{
					continue;
				}
				if (ComponentValue->Type != EJson::Number)
				{
					OutError = FString::Printf(TEXT("value.%s must be a finite number"), Components[AxisIndex]);
					return false;
				}
				const double Component = ComponentValue->AsNumber();
				if (!FMath::IsFinite(Component))
				{
					OutError = FString::Printf(TEXT("value.%s must be a finite number"), Components[AxisIndex]);
					return false;
				}
				Value[AxisIndex] = Component;
			}
		}
		else
		{
			OutError = TEXT("value must be a finite number or an object with numeric x/y/z");
			return false;
		}
	}

	// Axis1D is consumed as a native float (FInputActionValue::Get<Axis1D>() returns Value.X as
	// float), so a finite double outside the float range would surface as infinity downstream.
	if (ValueType == EInputActionValueType::Axis1D)
	{
		const double MaxFloat = static_cast<double>(TNumericLimits<float>::Max());
		if (FMath::Abs(Value.X) > MaxFloat)
		{
			OutError = TEXT("value is outside the finite range of the action's Axis1D type");
			return false;
		}
	}

	OutValue = FInputActionValue(ValueType, Value);
	return true;
}

void WriteInputActionValueField(const TSharedPtr<FJsonObject>& Data, const FInputActionValue& Value)
{
	switch (Value.GetValueType())
	{
	case EInputActionValueType::Boolean:
		Data->SetBoolField(TEXT("value"), Value.Get<bool>());
		break;
	case EInputActionValueType::Axis1D:
		Data->SetNumberField(TEXT("value"), Value.Get<float>());
		break;
	case EInputActionValueType::Axis2D:
	{
		const FVector2D Axis2DValue = Value.Get<FVector2D>();
		TSharedPtr<FJsonObject> ValueObject = MakeShared<FJsonObject>();
		ValueObject->SetNumberField(TEXT("x"), Axis2DValue.X);
		ValueObject->SetNumberField(TEXT("y"), Axis2DValue.Y);
		Data->SetObjectField(TEXT("value"), ValueObject);
		break;
	}
	case EInputActionValueType::Axis3D:
	default:
	{
		const FVector Axis3DValue = Value.Get<FVector>();
		TSharedPtr<FJsonObject> ValueObject = MakeShared<FJsonObject>();
		ValueObject->SetNumberField(TEXT("x"), Axis3DValue.X);
		ValueObject->SetNumberField(TEXT("y"), Axis3DValue.Y);
		ValueObject->SetNumberField(TEXT("z"), Axis3DValue.Z);
		Data->SetObjectField(TEXT("value"), ValueObject);
		break;
	}
	}
}

FCortexCommandResult DispatchEnhancedInputAction(const FString& ActionName, const TSharedPtr<FJsonObject>& Params)
{
	UEnhancedInputLocalPlayerSubsystem* Subsystem = nullptr;
	UInputAction* FoundAction = nullptr;
	const FCortexCommandResult TargetResult = ResolveEnhancedInputTarget(ActionName, Subsystem, FoundAction);
	if (!TargetResult.bSuccess)
	{
		return TargetResult;
	}

	FInputActionValue Value;
	FString ParseError;
	if (!ParseInputActionValue(FoundAction->ValueType, Params, Value, ParseError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ParseError);
	}

	const TArray<UInputModifier*> NoModifiers;
	const TArray<UInputTrigger*> NoTriggers;
	Subsystem->InjectInputForAction(FoundAction, Value, NoModifiers, NoTriggers);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("action_name"), ActionName);
	WriteInputActionValueField(Data, Value);
	return FCortexCommandRouter::Success(Data);
}
}

UInputAction* FCortexEditorInputOps::ResolveInputActionObject(const FString& ActionName, FString& OutError)
{
	OutError.Reset();

	// 1. Already loaded: full object path, or short name of a loaded action.
	UInputAction* Found = FindObject<UInputAction>(nullptr, *ActionName);
	if (!Found)
	{
		Found = FindFirstObject<UInputAction>(*ActionName);
	}
	if (Found)
	{
		return Found;
	}

	// 2 and 3. A long package path or full object path of an asset that may not be loaded yet.
	if (ActionName.StartsWith(TEXT("/")))
	{
		FString PackageName;
		FString ObjectPath;
		if (ActionName.Contains(TEXT(".")))
		{
			PackageName = FPackageName::ObjectPathToPackageName(ActionName);
			ObjectPath = ActionName;
		}
		else
		{
			PackageName = ActionName;
			ObjectPath = FString::Printf(TEXT("%s.%s"), *ActionName, *FPackageName::GetShortName(ActionName));
		}

		Found = FindObject<UInputAction>(nullptr, *ObjectPath);
		if (!Found
			&& FPackageName::IsValidLongPackageName(PackageName)
			&& FPackageName::DoesPackageExist(PackageName))
		{
			Found = LoadObject<UInputAction>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
		}
		if (Found)
		{
			return Found;
		}
	}

	OutError = FString::Printf(
		TEXT("Input action not found: %s. Accepted forms: object path (/Game/Input/IA_Jump.IA_Jump), package path (/Game/Input/IA_Jump), or the name of a loaded action"),
		*ActionName);
	return nullptr;
}

#if WITH_DEV_AUTOMATION_TESTS
bool FCortexEditorInputOps::IsEditorPlayWorldChordForTest(const FInputChord& Chord, FString& OutCommandName)
{
	return IsPlayWorldShortcutChord(Chord, OutCommandName);
}
#endif

FCortexCommandResult FCortexEditorInputOps::InjectKey(
	TSharedPtr<FCortexEditorPIEState> PIEState,
	const TSharedPtr<FJsonObject>& Params)
{
	FString KeyString;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("key"), KeyString) || KeyString.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: key"));
	}

	const FKey Key(*KeyString);
	if (!EKeys::GetKeyDetails(Key).IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Unrecognized key name: %s"), *KeyString));
	}

	FString Action = TEXT("tap");
	Params->TryGetStringField(TEXT("action"), Action);
	if (Action != TEXT("press") && Action != TEXT("release") && Action != TEXT("tap"))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Invalid action: %s (expected press, release, or tap)"), *Action));
	}

	bool bKeepFocus = false;
	FString FocusError;
	if (!TryParseInjectKeyFocusMode(Params, bKeepFocus, FocusError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FocusError);
	}

	if (!PIEState.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIENotActive,
			TEXT("PIE is not running. Call start_pie first."));
	}

	const FCortexCommandResult Context = ValidateInputContext(*PIEState);
	if (!Context.bSuccess)
	{
		return Context;
	}

	// Slate routes injected keys through the editor's global PlayWorld command widget, so Escape,
	// F8, F10 and similar chords execute editor PIE commands instead of reaching the game only.
	bool bAllowEditorShortcut = false;
	Params->TryGetBoolField(TEXT("allow_editor_shortcut"), bAllowEditorShortcut);
	FString EditorShortcut;
	if (!bAllowEditorShortcut && Action != TEXT("release") && IsPlayWorldShortcut(Key, EditorShortcut))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(
				TEXT("Key %s is bound to the editor's PlayWorld.%s shortcut and would alter the PIE session; pass allow_editor_shortcut=true to dispatch it anyway"),
				*KeyString, *EditorShortcut));
	}

	if (bKeepFocus && Action != TEXT("release") && !IsKeyboardFocusInsidePIEViewport())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("Keyboard focus is outside the PIE viewport; use focus=viewport or focus a widget inside PIE first"));
	}

	double DurationMs = 100.0;
	Params->TryGetNumberField(TEXT("duration_ms"), DurationMs);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("key"), KeyString);
	Data->SetStringField(TEXT("action"), Action);

	const TSharedPtr<FJsonValue> FocusedBefore = CaptureKeyboardFocusedWidgetJson();

	if (Action == TEXT("press"))
	{
		PIEState->ForgetPendingInputReleasesOfKey(Key);
		Data->SetBoolField(TEXT("press_handled"), DispatchKeyEvent(Key, IE_Pressed, bKeepFocus));
		Data->SetField(TEXT("focused_before"), FocusedBefore);
		Data->SetField(TEXT("focused_after"), CaptureKeyboardFocusedWidgetJson());
		return FCortexCommandRouter::Success(Data);
	}

	if (Action == TEXT("release"))
	{
		PIEState->ForgetPendingInputReleasesOfKey(Key);
		Data->SetBoolField(TEXT("release_handled"), DispatchKeyEvent(Key, IE_Released, bKeepFocus));
		Data->SetField(TEXT("focused_before"), FocusedBefore);
		Data->SetField(TEXT("focused_after"), CaptureKeyboardFocusedWidgetJson());
		return FCortexCommandRouter::Success(Data);
	}

	const bool bPressDispatched = DispatchKeyEvent(Key, IE_Pressed, bKeepFocus);
	const TSharedPtr<FJsonValue> FocusedAfter = CaptureKeyboardFocusedWidgetJson();

	const float DelaySeconds = static_cast<float>(FMath::Max(0.0, DurationMs) / 1000.0);
	ScheduleKeyRelease(PIEState, Key, bKeepFocus, DelaySeconds);

	Data->SetBoolField(TEXT("press_handled"), bPressDispatched);
	Data->SetNumberField(TEXT("duration_ms"), DurationMs);
	Data->SetField(TEXT("focused_before"), FocusedBefore);
	Data->SetField(TEXT("focused_after"), FocusedAfter);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexEditorInputOps::InjectMouse(
	TSharedPtr<FCortexEditorPIEState> PIEState,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback,
	bool bSequenceStep)
{
	FString Action;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("action"), Action) || Action.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: action"));
	}

	const bool bUsesButton = Action == TEXT("click") || Action == TEXT("press") || Action == TEXT("release");
	if (!bUsesButton && Action != TEXT("move") && Action != TEXT("scroll"))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Invalid action: %s (expected click, press, release, move, or scroll)"), *Action));
	}

	FString TargetMode = TEXT("auto");
	if (Params->HasField(TEXT("target"))
		&& (!Params->TryGetStringField(TEXT("target"), TargetMode)
			|| (TargetMode != TEXT("auto") && TargetMode != TEXT("pie_window"))))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Invalid target: expected auto or pie_window"));
	}

	// screen: Slate screen coordinates (the historical contract). viewport: the pixels capture_screenshot returns.
	FString Space = TEXT("screen");
	if (Params->HasField(TEXT("space"))
		&& (!Params->TryGetStringField(TEXT("space"), Space)
			|| (Space != TEXT("screen") && Space != TEXT("viewport"))))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Invalid space: expected screen or viewport"));
	}

	// A click presses now and releases on a later tick, so the pressed widget has captured the mouse by then.
	double HoldMs = 50.0;
	if (Params->HasField(TEXT("hold_ms")))
	{
		if (Action != TEXT("click"))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("hold_ms is only accepted for action=click"));
		}
		const TSharedPtr<FJsonValue> HoldValue = Params->TryGetField(TEXT("hold_ms"));
		if (!HoldValue.IsValid() || HoldValue->Type != EJson::Number
			|| !Params->TryGetNumberField(TEXT("hold_ms"), HoldMs)
			|| !FMath::IsFinite(HoldMs) || HoldMs < 0.0 || HoldMs > 2000.0)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("hold_ms must be a number of milliseconds from 0 to 2000"));
		}
	}

	FString ButtonString = TEXT("left");
	float ScrollDelta = 0.0f;

	FKey Button;
	if (bUsesButton)
	{
		Params->TryGetStringField(TEXT("button"), ButtonString);
		Button = ResolveMouseButton(ButtonString);
		if (!Button.IsValid())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Invalid button: %s (expected left, right, or middle)"), *ButtonString));
		}
	}

	if (Action == TEXT("scroll"))
	{
		double Delta = 0.0;
		if (!Params->TryGetNumberField(TEXT("delta"), Delta))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("Missing required param: delta"));
		}

		ScrollDelta = static_cast<float>(Delta);
	}

	const FCortexCommandResult Context = ValidateInputContext(*PIEState);
	if (!Context.bSuccess)
	{
		return Context;
	}

	// The held pointer that this command continues: of its button for a release, of any held button for a move.
	const FCortexEditorPIEState::FHeldMouseButton* Held = nullptr;
	if (Action == TEXT("release"))
	{
		Held = PIEState->GetHeldMouseButtons().Find(Button);
	}
	else if (Action == TEXT("move"))
	{
		for (const TPair<FKey, FCortexEditorPIEState::FHeldMouseButton>& Pair : PIEState->GetHeldMouseButtons())
		{
			Held = &Pair.Value;
		}
	}
	const bool bHeldButton = Held != nullptr;
	// A release must take the route of its press; a move keeps it unless the caller names a target.
	if (bHeldButton && (Action == TEXT("release") || !Params->HasField(TEXT("target"))))
	{
		TargetMode = Held->bDirectRoute ? TEXT("pie_window") : TEXT("auto");
	}

	FVector2D ScreenPos = bHeldButton ? Held->ScreenPos : GetDefaultMousePosition();
	const FVector2D HeldPos = ScreenPos;
	FVector2D ViewportPixel = FVector2D::ZeroVector;
	double X = 0.0;
	double Y = 0.0;
	const bool bHasX = Params->TryGetNumberField(TEXT("x"), X);
	const bool bHasY = Params->TryGetNumberField(TEXT("y"), Y);
	if (bHasX)
	{
		ScreenPos.X = static_cast<float>(X);
	}
	if (bHasY)
	{
		ScreenPos.Y = static_cast<float>(Y);
	}

	// The held pointer is already a screen position.
	const bool bViewportPoint = Space == TEXT("viewport") && (!bHeldButton || bHasX || bHasY);
	if (bViewportPoint)
	{
		// The screenshot's pixels are viewport pixels; inject_mouse dispatches in Slate screen space.
		FVector2D Converted;
		FIntPoint ViewportSize(0, 0);
		if (!FCortexEditorCursorOps::TryViewportPixelToScreenPosition(ScreenPos, Converted, &ViewportSize))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(
					TEXT("space=viewport needs x/y inside the laid-out PIE viewport (0 <= x < %d, 0 <= y < %d); pass space=screen for Slate screen coordinates"),
					ViewportSize.X,
					ViewportSize.Y));
		}
		ViewportPixel = ScreenPos;
		ScreenPos = Converted;
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("action"), Action);
	Data->SetStringField(TEXT("target"), TargetMode);
	Data->SetStringField(TEXT("space"), Space);
	Data->SetNumberField(TEXT("x"), ScreenPos.X);
	Data->SetNumberField(TEXT("y"), ScreenPos.Y);
	if (bViewportPoint)
	{
		Data->SetNumberField(TEXT("viewport_x"), ViewportPixel.X);
		Data->SetNumberField(TEXT("viewport_y"), ViewportPixel.Y);
	}
	const bool bDirectRoute = TargetMode == TEXT("pie_window");
	const TCHAR* const OutsideViewport = TEXT("The point is not inside the PIE viewport's Slate hierarchy");

	// Refuses a routed point before a hold is taken over, so that a refusal changes nothing.
	const auto CanPressHere = [bDirectRoute, &ScreenPos]()
	{
		FWidgetPath Path;
		return !bDirectRoute || TryLocatePIEViewportPath(ScreenPos, Path);
	};

	if (Action == TEXT("press"))
	{
		if (!CanPressHere())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, OutsideViewport);
		}
		TakeOverMouseButton(*PIEState, Button);
		bool bPressHandled = false;
		{
			const FCortexCaptureInBackground CaptureInBackground;
			if (!PressMouseButton(ScreenPos, Button, bDirectRoute, *Data, bPressHandled))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, OutsideViewport);
			}
		}

		// Held until a release; a closed connection releases it, and the end of PIE lets go of it.
		HoldInjectedMouseButton(PIEState, Button, ScreenPos, bDirectRoute, /*bClick=*/false);

		Data->SetStringField(TEXT("button"), ButtonString);
		Data->SetBoolField(TEXT("press_handled"), bPressHandled);
		FCortexEditorCursorOps::WritePIEHoverDiagnostics(
			Data, FCortexEditorCursorOps::EvaluatePIEHoverAtScreenPosition(ScreenPos));
		return FCortexCommandRouter::Success(Data);
	}

	if (Action == TEXT("release"))
	{
		// A click that still holds the button gets this release as its own.
		TFunction<void(bool, const FJsonObject&)> Answer;
		if (bHeldButton)
		{
			Answer = Held->Answer;
		}

		// A release at another point drags there first, so that Slate sees the move before the button goes up.
		if (bHeldButton && !ScreenPos.Equals(HeldPos))
		{
			bool bMoveHandled = false;
			bool bCursorMoved = false;
			if (!MoveMousePointer(*PIEState, ScreenPos, bDirectRoute, bMoveHandled, bCursorMoved))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, OutsideViewport);
			}
		}

		bool bReleaseHandled = false;
		{
			const FCortexPointerHandlerCapture ReleaseHandler(IE_Released);
			if (!bDirectRoute)
			{
				bReleaseHandled = DispatchMouseButtonEvent(Button, ScreenPos, IE_Released, /*bKeepFocus=*/bHeldButton);
			}
			else if (!DispatchDirectMouseButton(ScreenPos, Button, IE_Released, bReleaseHandled))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, OutsideViewport);
			}
			ReleaseHandler.Write(*Data, TEXT("release_handler"));
		}
		PIEState->ForgetHeldMouseButton(Button);
		if (Answer)
		{
			Answer(bReleaseHandled, *Data);
		}

		Data->SetStringField(TEXT("button"), ButtonString);
		Data->SetBoolField(TEXT("release_handled"), bReleaseHandled);
		FCortexEditorCursorOps::WritePIEHoverDiagnostics(
			Data, FCortexEditorCursorOps::EvaluatePIEHoverAtScreenPosition(ScreenPos));
		return FCortexCommandRouter::Success(Data);
	}

	if (Action == TEXT("click"))
	{
		if (!DeferredCallback && !bSequenceStep)
		{
			// Only a sequence step may answer before the release; a public caller (including core.batch_query,
			// which runs subcommands without a deferred callback) must get the split result or a refusal.
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				TEXT("inject_mouse click answers after its release and cannot run inside core.batch_query; call it directly, or use an inject_input_sequence click step"));
		}
		if (!CanPressHere())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, OutsideViewport);
		}
		TakeOverMouseButton(*PIEState, Button);
		bool bPressHandled = false;
		{
			const FCortexCaptureInBackground CaptureInBackground;
			if (!PressMouseButton(ScreenPos, Button, bDirectRoute, *Data, bPressHandled))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, OutsideViewport);
			}
		}

		Data->SetStringField(TEXT("button"), ButtonString);
		Data->SetNumberField(TEXT("hold_ms"), HoldMs);
		FCortexEditorCursorOps::WritePIEHoverDiagnostics(
			Data, FCortexEditorCursorOps::EvaluatePIEHoverAtScreenPosition(ScreenPos));

		// A zero delay runs on the next tick, which for a press injected from a ticker is the press's own tick. 1 ms
		// keeps the release in a later frame, which the sequence depends on.
		const float DelaySeconds = static_cast<float>(FMath::Max(HoldMs, 1.0) / 1000.0);
		if (!DeferredCallback)
		{
			// A sequence step answers at once; its release still lands on a later tick.
			Data->SetBoolField(TEXT("press_handled"), bPressHandled);
			const uint32 ReleaseId = HoldInjectedMouseButton(PIEState, Button, ScreenPos, bDirectRoute, /*bClick=*/true);
			ScheduleMouseRelease(PIEState, Button, ReleaseId, DelaySeconds);
			return FCortexCommandRouter::Success(Data);
		}

		// The reply waits for the release, so both halves report how Slate handled them.
		const uint32 CallbackId = PIEState->RegisterPendingInputCallback(MoveTemp(DeferredCallback));
		const uint32 ReleaseId = HoldInjectedMouseButton(PIEState, Button, ScreenPos, bDirectRoute, /*bClick=*/true,
			[WeakPIE = TWeakPtr<FCortexEditorPIEState>(PIEState), Data, CallbackId, bPressHandled](
				const bool bReleaseHandled, const FJsonObject& Release)
			{
				const TSharedPtr<FCortexEditorPIEState> PIE = WeakPIE.Pin();
				if (!PIE.IsValid())
				{
					return;
				}
				if (const TSharedPtr<FJsonValue> Handler = Release.TryGetField(TEXT("release_handler")))
				{
					Data->SetField(TEXT("release_handler"), Handler);
				}
				Data->SetBoolField(TEXT("press_handled"), bPressHandled);
				Data->SetBoolField(TEXT("release_handled"), bReleaseHandled);
				FCortexCommandResult Final;
				Final.bSuccess = true;
				Final.Data = Data;
				PIE->CompletePendingInputCallback(CallbackId, Final);
			});
		ScheduleMouseRelease(PIEState, Button, ReleaseId, DelaySeconds);
		FCortexCommandResult Deferred;
		Deferred.bIsDeferred = true;
		return Deferred;
	}

	if (Action == TEXT("move"))
	{
		bool bHandled = false;
		bool bCursorMoved = false;
		if (!MoveMousePointer(*PIEState, ScreenPos, bDirectRoute, bHandled, bCursorMoved))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, OutsideViewport);
		}
		Data->SetNumberField(TEXT("x"), ScreenPos.X);
		Data->SetNumberField(TEXT("y"), ScreenPos.Y);
		Data->SetBoolField(TEXT("cursor_moved"), bCursorMoved);
		Data->SetBoolField(TEXT("handled"), bHandled);
		if (!bDirectRoute)
		{
			FCortexEditorCursorOps::WritePIEHoverDiagnostics(
				Data, FCortexEditorCursorOps::EvaluatePIEHoverAtScreenPosition(ScreenPos));
		}
		return FCortexCommandRouter::Success(Data);
	}

	if (bDirectRoute)
	{
		Data->SetNumberField(TEXT("delta"), ScrollDelta);
		bool bHandled = false;
		if (!DispatchDirectMouseScroll(ScreenPos, ScrollDelta, bHandled))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, OutsideViewport);
		}
		Data->SetBoolField(TEXT("handled"), bHandled);
		return FCortexCommandRouter::Success(Data);
	}

	Data->SetNumberField(TEXT("delta"), ScrollDelta);
	Data->SetBoolField(TEXT("handled"), DispatchMouseScroll(ScreenPos, ScrollDelta));
	FCortexEditorCursorOps::WritePIEHoverDiagnostics(
		Data, FCortexEditorCursorOps::EvaluatePIEHoverAtScreenPosition(ScreenPos));
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexEditorInputOps::InjectInputAction(
	TSharedPtr<FCortexEditorPIEState> PIEState,
	const TSharedPtr<FJsonObject>& Params)
{
	FString ActionName;
	if (!TryGetStrictStringField(Params, TEXT("action_name"), ActionName) || ActionName.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: action_name"));
	}

	FString Delivery = TEXT("inject");
	if (Params->HasField(TEXT("delivery"))
		&& (!TryGetStrictStringField(Params, TEXT("delivery"), Delivery)
			|| (Delivery != TEXT("inject") && Delivery != TEXT("mapped_keys"))))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("delivery must be inject or mapped_keys"));
	}

	if (!PIEState.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIENotActive,
			TEXT("PIE is not running. Call start_pie first."));
	}
	const FCortexCommandResult Context = ValidateInputContext(*PIEState);
	if (!Context.bSuccess)
	{
		return Context;
	}

	if (Delivery == TEXT("mapped_keys"))
	{
		bool bAllowEditorShortcut = false;
		Params->TryGetBoolField(TEXT("allow_editor_shortcut"), bAllowEditorShortcut);
		FKey SelectedKey;
		TArray<FKey> MappedKeys;
		const FCortexCommandResult ResolveResult = ResolveMappedKeyForAction(
			ActionName, bAllowEditorShortcut, SelectedKey, MappedKeys);
		if (!ResolveResult.bSuccess)
		{
			return ResolveResult;
		}

		double DurationMs = 100.0;
		Params->TryGetNumberField(TEXT("duration_ms"), DurationMs);

		const bool bDispatched = DispatchKeyEvent(SelectedKey, IE_Pressed);

		const float DelaySeconds = static_cast<float>(FMath::Max(0.0, DurationMs) / 1000.0);
		ScheduleKeyRelease(PIEState, SelectedKey, /*bKeepFocus=*/false, DelaySeconds);

		TArray<TSharedPtr<FJsonValue>> KeyValues;
		for (const FKey& Key : MappedKeys)
		{
			KeyValues.Add(MakeShared<FJsonValueString>(Key.ToString()));
		}
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("action_name"), ActionName);
		Data->SetStringField(TEXT("delivery"), Delivery);
		Data->SetStringField(TEXT("key"), SelectedKey.ToString());
		Data->SetArrayField(TEXT("mapped_keys"), KeyValues);
		Data->SetBoolField(TEXT("press_handled"), bDispatched);
		Data->SetNumberField(TEXT("duration_ms"), DurationMs);
		return FCortexCommandRouter::Success(Data);
	}

	return DispatchEnhancedInputAction(ActionName, Params);
}

FCortexCommandResult FCortexEditorInputOps::InjectInputContinuous(
	TSharedPtr<FCortexEditorPIEState> PIEState,
	const TSharedPtr<FJsonObject>& Params)
{
	// --- Field validation. Runs before any context lookup or input side effect so a malformed
	//     request can never tear down or replace an existing run. -------------------------------
	if (!Params.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: action_name"));
	}

	FString ActionName;
	if (!TryGetStrictStringField(Params, TEXT("action_name"), ActionName) || ActionName.IsEmpty())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: action_name"));
	}

	FString Mode = TEXT("start");
	if (Params->HasField(TEXT("mode")))
	{
		if (!TryGetStrictStringField(Params, TEXT("mode"), Mode) || Mode.IsEmpty())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("mode must be a string: start, update, or stop"));
		}
	}
	if (Mode != TEXT("start") && Mode != TEXT("update") && Mode != TEXT("stop"))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Invalid mode: %s (expected start, update, or stop)"), *Mode));
	}

	const bool bHasDuration = Params->HasField(TEXT("duration_ms"));
	double DurationMs = 0.0;
	float DurationSeconds = 0.0f;
	if (bHasDuration)
	{
		if (!TryGetStrictNumberField(Params, TEXT("duration_ms"), DurationMs) || !FMath::IsFinite(DurationMs) || DurationMs <= 0.0)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("duration_ms must be a finite positive number"));
		}

		// Bound before narrowing so overflow to infinity cannot reach the native ticker, and then
		// reject a positive double that underflows to zero as a float.
		const double Seconds = DurationMs / 1000.0;
		const double MaxSeconds = static_cast<double>(TNumericLimits<float>::Max());
		if (!(Seconds > 0.0) || Seconds > MaxSeconds)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("duration_ms is outside the representable timer range"));
		}
		DurationSeconds = static_cast<float>(Seconds);
		if (!(DurationSeconds > 0.0f) || !FMath::IsFinite(DurationSeconds))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("duration_ms is outside the representable timer range"));
		}

		if (Mode != TEXT("start"))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("duration_ms is only supported with mode=start"));
		}
	}

	// --- Context, action target, typed value --------------------------------------------------
	if (!PIEState.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIENotActive,
			TEXT("PIE is not running. Call start_pie first."));
	}

	const FCortexCommandResult Context = ValidateInputContext(*PIEState);
	if (!Context.bSuccess)
	{
		return Context;
	}

	UEnhancedInputLocalPlayerSubsystem* Subsystem = nullptr;
	UInputAction* Action = nullptr;
	const FCortexCommandResult TargetResult = ResolveEnhancedInputTarget(ActionName, Subsystem, Action);
	if (!TargetResult.bSuccess)
	{
		return TargetResult;
	}

	FInputActionValue Value;
	if (Mode != TEXT("stop"))
	{
		FString ParseError;
		if (!ParseInputActionValue(Action->ValueType, Params, Value, ParseError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ParseError);
		}
	}

	const TArray<UInputModifier*> NoModifiers;
	const TArray<UInputTrigger*> NoTriggers;

	if (Mode == TEXT("start"))
	{
		// Replacing an owned predecessor stops its native injection and its stop timer before the
		// successor is tracked, so the old deadline can never end the new run.
		PIEState->InvalidateContinuousInputRun(Action);

		Subsystem->StartContinuousInputInjectionForAction(Action, Value, NoModifiers, NoTriggers);
		PIEState->TrackContinuousInputRun(Subsystem, Action, bHasDuration, DurationSeconds);

		// A timed start is answered immediately; the PIE state's stop timer ends the run later.
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("action_name"), ActionName);
		Data->SetStringField(TEXT("mode"), Mode);
		Data->SetBoolField(TEXT("injecting"), true);
		if (bHasDuration)
		{
			Data->SetNumberField(TEXT("duration_ms"), DurationMs);
		}
		return FCortexCommandRouter::Success(Data);
	}

	if (Mode == TEXT("update"))
	{
		if (!PIEState->OwnsContinuousInputRunForSubsystem(Action, Subsystem))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("No Cortex-owned continuous injection for action: %s"), *ActionName));
		}

		Subsystem->UpdateValueOfContinuousInputInjectionForAction(Action, Value);

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("action_name"), ActionName);
		Data->SetStringField(TEXT("mode"), Mode);
		Data->SetBoolField(TEXT("injecting"), true);
		return FCortexCommandRouter::Success(Data);
	}

	// stop: only a Cortex-owned run is stopped. An unowned game-managed injection is left intact
	// and reported as not injecting on Cortex's behalf.
	const bool bOwned = PIEState->StopOwnedContinuousInputRun(Action);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("action_name"), ActionName);
	Data->SetStringField(TEXT("mode"), Mode);
	Data->SetBoolField(TEXT("injecting"), false);
	Data->SetBoolField(TEXT("owned"), bOwned);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexEditorInputOps::InjectInputSequence(
	TSharedPtr<FCortexEditorPIEState> PIEState,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	if (!DeferredCallback)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("inject_input_sequence requires deferred callback"));
	}

	const TArray<TSharedPtr<FJsonValue>>* StepsArray = nullptr;
	if (!Params.IsValid() || !Params->TryGetArrayField(TEXT("steps"), StepsArray) || StepsArray == nullptr || StepsArray->Num() == 0)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: steps (non-empty array)"));
	}

	struct FCortexValidatedSequenceStep
	{
		TSharedPtr<FJsonObject> Step;
		FString Kind;
		double AtMs = 0.0;
	};

	TArray<FCortexValidatedSequenceStep> ValidatedSteps;
	ValidatedSteps.Reserve(StepsArray->Num());
	double MaxAtMs = 0.0;

	for (int32 StepIndex = 0; StepIndex < StepsArray->Num(); ++StepIndex)
	{
		const TSharedPtr<FJsonValue>& StepValue = (*StepsArray)[StepIndex];
		const TSharedPtr<FJsonObject>* StepObjPtr = nullptr;
		if (!StepValue.IsValid() || !StepValue->TryGetObject(StepObjPtr) || StepObjPtr == nullptr || !StepObjPtr->IsValid())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("steps[%d] must be an object"), StepIndex));
		}

		const TSharedPtr<FJsonObject> StepObj = *StepObjPtr;
		double AtMs = 0.0;
		if (StepObj->HasField(TEXT("at_ms")) && !StepObj->TryGetNumberField(TEXT("at_ms"), AtMs))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("steps[%d].at_ms must be numeric"), StepIndex));
		}

		FString Kind;
		if (!StepObj->TryGetStringField(TEXT("kind"), Kind) || Kind.IsEmpty())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("steps[%d] missing required field: kind"), StepIndex));
		}

		if (Kind != TEXT("key") && Kind != TEXT("mouse") && Kind != TEXT("action"))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("steps[%d].kind invalid: %s"), StepIndex, *Kind));
		}

		if (Kind == TEXT("key"))
		{
			FString KeyName;
			if (!StepObj->TryGetStringField(TEXT("key"), KeyName) || KeyName.IsEmpty())
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("steps[%d].key is required for key steps"), StepIndex));
			}

			const FKey Key(*KeyName);
			if (!EKeys::GetKeyDetails(Key).IsValid())
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("steps[%d].key invalid: %s"), StepIndex, *KeyName));
			}

			FString Action = TEXT("tap");
			StepObj->TryGetStringField(TEXT("action"), Action);
			if (Action != TEXT("press") && Action != TEXT("release") && Action != TEXT("tap"))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("steps[%d].action invalid: %s"), StepIndex, *Action));
			}

			if (StepObj->HasField(TEXT("duration_ms")))
			{
				double DurationMs = 0.0;
				if (!StepObj->TryGetNumberField(TEXT("duration_ms"), DurationMs))
				{
					return FCortexCommandRouter::Error(
						CortexErrorCodes::InvalidField,
						FString::Printf(TEXT("steps[%d].duration_ms must be numeric"), StepIndex));
				}
			}

			bool bStepKeepFocus = false;
			FString StepFocusError;
			if (!TryParseInjectKeyFocusMode(StepObj, bStepKeepFocus, StepFocusError))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("steps[%d].%s"), StepIndex, *StepFocusError));
			}

			// Refuse a PlayWorld shortcut before any step runs, so an earlier press cannot leave a key held.
			bool bAllowEditorShortcut = false;
			StepObj->TryGetBoolField(TEXT("allow_editor_shortcut"), bAllowEditorShortcut);
			FString EditorShortcut;
			if (!bAllowEditorShortcut && Action != TEXT("release") && IsPlayWorldShortcut(Key, EditorShortcut))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidOperation,
					FString::Printf(
						TEXT("steps[%d].key %s is bound to the editor's PlayWorld.%s shortcut and would alter the PIE session; pass steps[%d].allow_editor_shortcut=true to dispatch it anyway"),
						StepIndex, *KeyName, *EditorShortcut, StepIndex));
			}
		}
		else if (Kind == TEXT("mouse"))
		{
			FString MouseAction;
			if (!StepObj->TryGetStringField(TEXT("action"), MouseAction) || MouseAction.IsEmpty())
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("steps[%d].action is required for mouse steps"), StepIndex));
			}

			const bool bUsesButton = MouseAction == TEXT("click") || MouseAction == TEXT("press") || MouseAction == TEXT("release");
			if (!bUsesButton && MouseAction != TEXT("move") && MouseAction != TEXT("scroll"))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("steps[%d].action invalid: %s"), StepIndex, *MouseAction));
			}

			if (bUsesButton)
			{
				FString Button = TEXT("left");
				StepObj->TryGetStringField(TEXT("button"), Button);
				if (!ResolveMouseButton(Button).IsValid())
				{
					return FCortexCommandRouter::Error(
						CortexErrorCodes::InvalidField,
						FString::Printf(TEXT("steps[%d].button invalid: %s"), StepIndex, *Button));
				}
			}
			else if (MouseAction == TEXT("scroll"))
			{
				double Delta = 0.0;
				if (!StepObj->TryGetNumberField(TEXT("delta"), Delta))
				{
					return FCortexCommandRouter::Error(
						CortexErrorCodes::InvalidField,
						FString::Printf(TEXT("steps[%d].delta is required for scroll"), StepIndex));
				}
			}
		}
		else
		{
			FString ActionName;
			if (!TryGetStrictStringField(StepObj, TEXT("action_name"), ActionName) || ActionName.IsEmpty())
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("steps[%d].action_name is required for action steps"), StepIndex));
			}

			// Validate the typed value before any step side effect runs. When the action cannot be
			// resolved yet, the structural shape is still checked against the widest value type.
			UInputAction* StepAction = FindObject<UInputAction>(nullptr, *ActionName);
			if (!StepAction)
			{
				StepAction = FindFirstObject<UInputAction>(*ActionName);
			}
			const EInputActionValueType StepValueType =
				StepAction != nullptr ? StepAction->ValueType : EInputActionValueType::Axis3D;

			FInputActionValue ParsedStepValue;
			FString StepValueError;
			if (!ParseInputActionValue(StepValueType, StepObj, ParsedStepValue, StepValueError))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("steps[%d].%s"), StepIndex, *StepValueError));
			}
		}

		FCortexValidatedSequenceStep& NewStep = ValidatedSteps.AddDefaulted_GetRef();
		NewStep.Step = StepObj;
		NewStep.Kind = Kind;
		NewStep.AtMs = AtMs;
		MaxAtMs = FMath::Max(MaxAtMs, AtMs);
	}

	if (!PIEState.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIENotActive,
			TEXT("PIE is not running. Call start_pie first."));
	}

	const FCortexCommandResult Context = ValidateInputContext(*PIEState);
	if (!Context.bSuccess)
	{
		return Context;
	}

	// mapped_keys action steps resolve their selected key before any step runs, so an earlier
	// press cannot be left held by a shortcut refusal at runtime.
	for (int32 StepIndex = 0; StepIndex < ValidatedSteps.Num(); ++StepIndex)
	{
		const FCortexValidatedSequenceStep& Step = ValidatedSteps[StepIndex];
		if (Step.Kind != TEXT("action"))
		{
			continue;
		}
		FString Delivery = TEXT("inject");
		if (Step.Step->HasField(TEXT("delivery"))
			&& (!TryGetStrictStringField(Step.Step, TEXT("delivery"), Delivery)
				|| (Delivery != TEXT("inject") && Delivery != TEXT("mapped_keys"))))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("steps[%d].delivery must be inject or mapped_keys"), StepIndex));
		}
		if (Delivery != TEXT("mapped_keys"))
		{
			continue;
		}
		FString ActionName;
		if (!TryGetStrictStringField(Step.Step, TEXT("action_name"), ActionName))
		{
			continue;
		}
		bool bAllowEditorShortcut = false;
		Step.Step->TryGetBoolField(TEXT("allow_editor_shortcut"), bAllowEditorShortcut);
		FKey SelectedKey;
		TArray<FKey> MappedKeys;
		const FCortexCommandResult KeyResult = ResolveMappedKeyForAction(
			ActionName, bAllowEditorShortcut, SelectedKey, MappedKeys);
		if (!KeyResult.bSuccess)
		{
			return FCortexCommandRouter::Error(
				KeyResult.ErrorCode,
				FString::Printf(TEXT("steps[%d]: %s"), StepIndex, *KeyResult.ErrorMessage));
		}
	}

	const int32 TotalSteps = ValidatedSteps.Num();
	const TSharedRef<int32, ESPMode::ThreadSafe> CompletedSteps = MakeShared<int32, ESPMode::ThreadSafe>(0);
	const TSharedRef<bool, ESPMode::ThreadSafe> bCompleted = MakeShared<bool, ESPMode::ThreadSafe>(false);
	const uint32 CallbackId = PIEState->RegisterPendingInputCallback(MoveTemp(DeferredCallback));
	const double SequenceStartTime = FPlatformTime::Seconds();

	/** Release id by name of each key that a step pressed and no later step has released yet. A tap releases itself. */
	const TSharedRef<TMap<FString, uint32>> HeldKeys = MakeShared<TMap<FString, uint32>>();
	/** Mouse buttons that a step pressed. Unlike keys they stay recorded: a closed connection releases them. */
	const TSharedRef<TMap<FKey, uint32>> HeldButtons = MakeShared<TMap<FKey, uint32>>();

	const auto CompleteIfDone = [CompletedSteps, TotalSteps, MaxAtMs, bCompleted, CallbackId, SequenceStartTime, HeldKeys](
		const TSharedPtr<FCortexEditorPIEState>& ActivePIEState)
	{
		if (!ActivePIEState.IsValid() || *bCompleted || *CompletedSteps < TotalSteps)
		{
			return;
		}

		*bCompleted = true;
		// The sequence ran to its end, so a key it still holds is meant to stay pressed.
		for (const TPair<FString, uint32>& Held : *HeldKeys)
		{
			ActivePIEState->ForgetPendingInputRelease(Held.Value);
		}
		const double ActualDurationMs = (FPlatformTime::Seconds() - SequenceStartTime) * 1000.0;

		FCortexCommandResult Final;
		Final.bSuccess = true;
		Final.Data = MakeShared<FJsonObject>();
		Final.Data->SetNumberField(TEXT("steps_executed"), *CompletedSteps);
		Final.Data->SetNumberField(TEXT("total_duration_ms"), MaxAtMs);
		Final.Data->SetNumberField(TEXT("actual_duration_ms"), ActualDurationMs);
		ActivePIEState->CompletePendingInputCallback(CallbackId, Final);
	};
	const TSharedRef<FThreadSafeBool> CancelToken = PIEState->GetInputCancelToken();
	const uint32 ClientId = PIEState->GetInputClientId();

	for (const FCortexValidatedSequenceStep& Step : ValidatedSteps)
	{
		const float DelaySeconds = static_cast<float>(FMath::Max(0.0, Step.AtMs) / 1000.0);
		const TWeakPtr<FCortexEditorPIEState> WeakPIEState = PIEState;
		const TSharedPtr<FJsonObject> StepObj = Step.Step;
		const FString StepKind = Step.Kind;
		const FTSTicker::FDelegateHandle Handle = FCortexEditorPIEState::AddInputDelayTicker(
			FTickerDelegate::CreateLambda([
				WeakPIEState,
				StepObj,
				StepKind,
				CompletedSteps,
				bCompleted,
				CallbackId,
				CompleteIfDone,
				CancelToken,
				ClientId,
				HeldKeys,
				HeldButtons
			](float DeltaTime) -> bool
			{
				(void)DeltaTime;
				if (*CancelToken || *bCompleted)
				{
					return false;
				}

				const TSharedPtr<FCortexEditorPIEState> ActivePIEState = WeakPIEState.Pin();
				if (!ActivePIEState.IsValid() || !StepObj.IsValid())
				{
					return false;
				}
				// A step's own later input, such as a tap's release, belongs to the client of the sequence.
				const FCortexEditorPIEState::FInputClientScope ClientScope(*ActivePIEState, ClientId);

				if (FSlateApplication::IsInitialized() && ActivePIEState->IsActive())
				{
					FCortexCommandResult StepResult;
					if (StepKind == TEXT("key"))
					{
						StepResult = FCortexEditorInputOps::InjectKey(ActivePIEState, StepObj);

						FString KeyAction;
						StepObj->TryGetStringField(TEXT("action"), KeyAction);
						if (StepResult.bSuccess && KeyAction == TEXT("press"))
						{
							const FString KeyName = StepObj->GetStringField(TEXT("key"));
							const uint32 ReleaseId = ActivePIEState->AddPendingInputRelease(
								FKey(*KeyName),
								[KeyName]() { ReleaseHeldKey(KeyName); });
							HeldKeys->Add(KeyName, ReleaseId);
						}
						else if (StepResult.bSuccess && KeyAction == TEXT("release"))
						{
							HeldKeys->Remove(StepObj->GetStringField(TEXT("key")));
						}
					}
					else if (StepKind == TEXT("mouse"))
					{
						StepResult = FCortexEditorInputOps::InjectMouse(ActivePIEState, StepObj, nullptr, /*bSequenceStep=*/true);

						FString ButtonName = TEXT("left");
						StepObj->TryGetStringField(TEXT("button"), ButtonName);
						if (StepResult.bSuccess && StepObj->GetStringField(TEXT("action")) == TEXT("press"))
						{
							const FKey Button = ResolveMouseButton(ButtonName);
							if (const FCortexEditorPIEState::FHeldMouseButton* const Held =
									ActivePIEState->GetHeldMouseButtons().Find(Button))
							{
								HeldButtons->Add(Button, Held->ReleaseId);
							}
						}
					}
					else
					{
						StepResult = FCortexEditorInputOps::InjectInputAction(ActivePIEState, StepObj);
					}

					// A refused step is the sequence's outcome; later steps never run behind it.
					if (!StepResult.bSuccess)
					{
						*bCompleted = true;
						// Release what earlier steps still hold, before the reply lets the caller send new input.
						for (const TPair<FString, uint32>& Held : *HeldKeys)
						{
							ActivePIEState->ForgetPendingInputRelease(Held.Value);
							ReleaseHeldKey(Held.Key);
						}
						HeldKeys->Empty();
						// Only this sequence's own presses: a released button may be held again by a later command.
						for (const TPair<FKey, uint32>& Own : *HeldButtons)
						{
							const FCortexEditorPIEState::FHeldMouseButton* const Held =
								ActivePIEState->GetHeldMouseButtons().Find(Own.Key);
							if (Held != nullptr && Held->ReleaseId == Own.Value)
							{
								ReleaseHeldMouseButton(*ActivePIEState, Own.Key);
							}
						}
						HeldButtons->Empty();
						ActivePIEState->CompletePendingInputCallback(CallbackId, StepResult);
						return false;
					}
				}

				(*CompletedSteps)++;
				CompleteIfDone(ActivePIEState);
				return false;
			}),
			DelaySeconds);

		PIEState->RegisterInputTickerHandle(Handle);
	}

	FCortexCommandResult Deferred;
	Deferred.bIsDeferred = true;
	return Deferred;
}
