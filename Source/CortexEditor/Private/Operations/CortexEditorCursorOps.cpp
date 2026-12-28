#include "Operations/CortexEditorCursorOps.h"
#include "CortexCommandRouter.h"
#include "CortexEditorPhysicalInputSelfCursorMove.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "Input/CursorReply.h"
#include "Input/Events.h"
#include "GameFramework/PlayerController.h"
#include "GenericPlatform/GenericApplication.h"
#include "GenericPlatform/GenericWindow.h"
#include "GenericPlatform/ICursor.h"
#include "Layout/WidgetPath.h"
#include "Slate/SceneViewport.h"
#include "Widgets/SViewport.h"
#include "Widgets/SWindow.h"

#if PLATFORM_MAC
#include <CoreGraphics/CoreGraphics.h>
#elif PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include <wtsapi32.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace
{
#if WITH_DEV_AUTOMATION_TESTS
TOptional<bool> GScreenLockedOverrideForTests;
#endif
/** Distance in pixels within which the OS cursor still counts as the position this command set. */
constexpr double CortexCursorRestoreTolerance = 2.0;

/** Coordinates beyond this are never inside a viewport; rejecting them early keeps the int32 conversion defined. */
constexpr double CortexCursorMaxCoordinate = 1.0e9;

/**
 * Cursor override of the current PIE session. Game-thread only. The EndPIE subscription is held only
 * while a session has an override recorded; the restore runs one core-ticker tick after EndPIE.
 */
struct FCortexPIECursorSession
{
	bool bRecorded = false;
	FVector2D OriginalPosition = FVector2D::ZeroVector;
	FVector2D PlacedPosition = FVector2D::ZeroVector;
	FDelegateHandle EndPIEHandle;
	FTSTicker::FDelegateHandle RestoreHandle;
};

FCortexPIECursorSession GCursorSession;

void ClearEndPIESubscription()
{
	if (GCursorSession.EndPIEHandle.IsValid())
	{
		FEditorDelegates::EndPIE.Remove(GCursorSession.EndPIEHandle);
		GCursorSession.EndPIEHandle.Reset();
	}
}

void ClearRestoreTicker()
{
	if (GCursorSession.RestoreHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(GCursorSession.RestoreHandle);
		GCursorSession.RestoreHandle.Reset();
	}
}

/** Puts the recorded cursor back when the human has not moved it since, then ends the session record. */
void RestoreRecordedCursor()
{
	if (!GCursorSession.bRecorded)
	{
		return;
	}
	const FVector2D Original = GCursorSession.OriginalPosition;
	const FVector2D Placed = GCursorSession.PlacedPosition;
	GCursorSession.bRecorded = false;

	if (!FSlateApplication::IsInitialized())
	{
		return;
	}
	FSlateApplication& Slate = FSlateApplication::Get();
	if (FVector2D::Distance(Slate.GetCursorPos(), Placed) > CortexCursorRestoreTolerance)
	{
		return;
	}
	// The platform move this restore causes can be delivered a frame later; only that exact move is
	// expected, as when a replay restores the human's cursor.
	CortexEditorSelfCursorMove::Expect(Original, FPlatformTime::Seconds());
	Slate.SetCursorPos(Original);
}

void HandleEndPIE(const bool bIsSimulating)
{
	(void)bIsSimulating;
	// The recording is removed on the same tick it fires so a later session records afresh.
	ClearEndPIESubscription();
	if (!GCursorSession.bRecorded)
	{
		return;
	}
	ClearRestoreTicker();
	GCursorSession.RestoreHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateLambda([](float DeltaTime)
		{
			(void)DeltaTime;
			GCursorSession.RestoreHandle.Reset();
			RestoreRecordedCursor();
			return false;
		}),
		0.0f);
}

/** Reads a finite JSON number; a string, bool, null or absent field is refused. */
bool TryReadStrictNumber(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, double& OutValue)
{
	const TSharedPtr<FJsonValue> Value = Params.IsValid() ? Params->TryGetField(Field) : nullptr;
	if (!Value.IsValid() || Value->Type != EJson::Number)
	{
		return false;
	}
	OutValue = Value->AsNumber();
	return FMath::IsFinite(OutValue);
}

TSharedPtr<FJsonObject> MakePointObject(const double X, const double Y)
{
	TSharedPtr<FJsonObject> Point = MakeShared<FJsonObject>();
	Point->SetNumberField(TEXT("x"), X);
	Point->SetNumberField(TEXT("y"), Y);
	return Point;
}

/**
 * The engine warps the OS cursor back while the PIE viewport holds hidden-cursor mouse capture, so a
 * placed position would not persist. See FCortexEditorCursorOps::SetPIECursor for the API reasoning.
 */
bool IsCursorOverrideBlocked(
	FSceneViewport* Viewport, UGameViewportClient* ViewportClient, const APlayerController* PlayerController)
{
	if (!Viewport->HasMouseCapture())
	{
		return false;
	}
	const bool bPlayerShowsCursor = PlayerController != nullptr && PlayerController->ShouldShowMouseCursor();
	const bool bCursorQueryHidden = Viewport->OnCursorQuery(FGeometry(), FPointerEvent()).GetCursorType() == EMouseCursor::None
		&& ViewportClient->GetCursor(Viewport, Viewport->GetMouseX(), Viewport->GetMouseY()) != EMouseCursor::None;
	return !Viewport->IsCursorVisible()
		|| (bPlayerShowsCursor && (ViewportClient->HideCursorDuringCapture() || bCursorQueryHidden));
}

/** Records the OS cursor of this PIE session (once) and arms the one-tick-after-EndPIE restore. */
void BeginCursorOverrideSession()
{
	// A restore left pending by a session that ended within the last tick is applied before this session records.
	if (GCursorSession.RestoreHandle.IsValid())
	{
		ClearRestoreTicker();
		RestoreRecordedCursor();
	}
	if (!GCursorSession.bRecorded)
	{
		GCursorSession.bRecorded = true;
		GCursorSession.OriginalPosition = FSlateApplication::Get().GetCursorPos();
		if (!GCursorSession.EndPIEHandle.IsValid())
		{
			GCursorSession.EndPIEHandle = FEditorDelegates::EndPIE.AddStatic(&HandleEndPIE);
		}
	}
}

bool IsSessionScreenLocked()
{
#if WITH_DEV_AUTOMATION_TESTS
	if (GScreenLockedOverrideForTests.IsSet())
	{
		return GScreenLockedOverrideForTests.GetValue();
	}
#endif
#if PLATFORM_MAC
	bool bLocked = false;
	if (CFDictionaryRef SessionDict = CGSessionCopyCurrentDictionary())
	{
		const CFTypeRef LockedValue = CFDictionaryGetValue(SessionDict, CFSTR("CGSSessionScreenIsLocked"));
		if (LockedValue != nullptr && CFGetTypeID(LockedValue) == CFBooleanGetTypeID())
		{
			bLocked = CFBooleanGetValue(static_cast<CFBooleanRef>(LockedValue)) != false;
		}
		else if (LockedValue != nullptr && CFGetTypeID(LockedValue) == CFNumberGetTypeID())
		{
			int32 NumericLocked = 0;
			if (CFNumberGetValue(static_cast<CFNumberRef>(LockedValue), kCFNumberSInt32Type, &NumericLocked))
			{
				bLocked = NumericLocked != 0;
			}
		}
		if (!bLocked)
		{
			const CFTypeRef OnConsoleValue = CFDictionaryGetValue(SessionDict, CFSTR("kCGSessionOnConsoleKey"));
			if (OnConsoleValue != nullptr
				&& CFGetTypeID(OnConsoleValue) == CFBooleanGetTypeID()
				&& !CFBooleanGetValue(static_cast<CFBooleanRef>(OnConsoleValue)))
			{
				bLocked = true;
			}
		}
		CFRelease(SessionDict);
	}
	return bLocked;
#elif PLATFORM_WINDOWS
	PWTSINFOEXW InfoEx = nullptr;
	DWORD BytesReturned = 0;
	if (::WTSQuerySessionInformationW(
		WTS_CURRENT_SERVER_HANDLE,
		WTS_CURRENT_SESSION,
		WTSSessionInfoEx,
		reinterpret_cast<LPWSTR*>(&InfoEx),
		&BytesReturned) != 0 && InfoEx != nullptr)
	{
		const bool bWtsLocked = InfoEx->Level == 1
			&& InfoEx->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
		::WTSFreeMemory(InfoEx);
		if (bWtsLocked)
		{
			return true;
		}
	}

	HDESK InputDesktop = ::OpenInputDesktop(0, 0, DESKTOP_READOBJECTS);
	if (InputDesktop == nullptr)
	{
		// Winlogon (locked workstation) and UAC secure desktop deny user-process OpenInputDesktop access.
		return ::GetLastError() == ERROR_ACCESS_DENIED;
	}
	wchar_t DesktopName[64] = {};
	DWORD RequiredBytes = 0;
	const bool bGotName = ::GetUserObjectInformationW(
		InputDesktop, UOI_NAME, DesktopName, sizeof(DesktopName), &RequiredBytes) != 0;
	::CloseDesktop(InputDesktop);
	return bGotName && FCStringWide::Stricmp(DesktopName, L"Default") != 0;
#else
	return false;
#endif
}

struct FCortexResolvedPIEWindowContext
{
	FCortexPIEWindowDiagnostics Window;
	TSharedPtr<SWidget> ViewportWidget;
	TSharedPtr<SWindow> PIEWindow;
	bool bBlockedByModal = false;
};

FCortexResolvedPIEWindowContext ResolvePIEWindowContext()
{
	FCortexResolvedPIEWindowContext Context;
	Context.Window.bScreenLocked = IsSessionScreenLocked();

	UWorld* PIEWorld = GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
	if (PIEWorld == nullptr || GEditor->bIsSimulatingInEditor || !FSlateApplication::IsInitialized())
	{
		return Context;
	}

	ULocalPlayer* LocalPlayer = PIEWorld->GetFirstLocalPlayerFromController();
	UGameViewportClient* ViewportClient = LocalPlayer != nullptr ? LocalPlayer->ViewportClient.Get() : nullptr;
	Context.ViewportWidget = ViewportClient != nullptr ? ViewportClient->GetGameViewportWidget() : nullptr;
	if (!Context.ViewportWidget.IsValid())
	{
		const FSceneViewport* PIESceneViewport = static_cast<const FSceneViewport*>(GEditor->GetPIEViewport());
		if (PIESceneViewport != nullptr)
		{
			Context.ViewportWidget = PIESceneViewport->GetViewportWidget().Pin();
		}
	}
	if (!Context.ViewportWidget.IsValid())
	{
		return Context;
	}

	FSlateApplication& Slate = FSlateApplication::Get();
	Context.PIEWindow = Slate.FindWidgetWindow(Context.ViewportWidget.ToSharedRef());
	if (!Context.PIEWindow.IsValid())
	{
		return Context;
	}

	Context.Window.bHasPIEWindow = true;
	const bool bWindowShown = Context.PIEWindow->IsVisible() && !Context.PIEWindow->IsWindowMinimized();
	FWidgetPath VisiblePath;
	Context.Window.bPIEWindowVisible = bWindowShown
		&& Slate.GeneratePathToWidgetUnchecked(Context.ViewportWidget.ToSharedRef(), VisiblePath);

	const TSharedPtr<SWindow> ModalWindow = Slate.GetActiveModalWindow();
	Context.bBlockedByModal = ModalWindow.IsValid() && ModalWindow != Context.PIEWindow;

	const TSharedPtr<const FGenericWindow> NativeWindow = Context.PIEWindow->GetNativeWindow();
	Context.Window.bPIEWindowFrontmost = Context.Window.bPIEWindowVisible
		&& !Context.bBlockedByModal
		&& NativeWindow.IsValid()
		&& NativeWindow->IsForegroundWindow();

	return Context;
}

bool WidgetPathContainsWidget(const FWidgetPath& Path, const SWidget* Target)
{
	if (!Path.IsValid() || Target == nullptr)
	{
		return false;
	}
	for (int32 Index = 0; Index < Path.Widgets.Num(); ++Index)
	{
		if (&Path.Widgets[Index].Widget.Get() == Target)
		{
			return true;
		}
	}
	return false;
}
}

FCortexCommandResult FCortexEditorCursorOps::SetPIECursor(const TSharedPtr<FJsonObject>& Params)
{
	double RequestedX = 0.0;
	double RequestedY = 0.0;
	if (!TryReadStrictNumber(Params, TEXT("x"), RequestedX))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing or non-numeric required param: x"));
	}
	if (!TryReadStrictNumber(Params, TEXT("y"), RequestedY))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing or non-numeric required param: y"));
	}
	// Accepted so inject_mouse's param shape works here; x/y are always viewport pixels.
	FString Space;
	if (Params->HasField(TEXT("space"))
		&& (!Params->TryGetStringField(TEXT("space"), Space) || Space != TEXT("viewport")))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("set_pie_cursor takes PIE viewport pixels only: omit space or pass space=viewport"));
	}

	UWorld* PIEWorld = GEditor != nullptr ? GEditor->PlayWorld : nullptr;
	if (PIEWorld == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIENotActive,
			TEXT("PIE is not running. Call start_pie first."));
	}

	// The same viewport APlayerController::GetMousePosition reads (UGameViewportClient::GetMousePosition
	// -> FSceneViewport::GetMousePos), in both PIE modes.
	ULocalPlayer* LocalPlayer = PIEWorld->GetFirstLocalPlayerFromController();
	UGameViewportClient* ViewportClient = LocalPlayer != nullptr ? LocalPlayer->ViewportClient.Get() : nullptr;
	FSceneViewport* Viewport = ViewportClient != nullptr ? ViewportClient->GetGameViewport() : nullptr;
	if (Viewport == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::PIENotActive,
			TEXT("PIE has no local player viewport (Simulate In Editor has none). Start PIE with a player first."));
	}

	if (!FSlateApplication::IsInitialized())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotReady,
			TEXT("Slate application not initialized"));
	}
	FSlateApplication& Slate = FSlateApplication::Get();

	const FIntPoint ViewportSize = Viewport->GetSizeXY();
	if (ViewportSize.X <= 0 || ViewportSize.Y <= 0)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("The PIE viewport has no size yet"));
	}
	const bool bCoordinatesInRange = FMath::Abs(RequestedX) <= CortexCursorMaxCoordinate && FMath::Abs(RequestedY) <= CortexCursorMaxCoordinate;
	const int32 PixelX = bCoordinatesInRange ? FMath::RoundToInt32(RequestedX) : INDEX_NONE;
	const int32 PixelY = bCoordinatesInRange ? FMath::RoundToInt32(RequestedY) : INDEX_NONE;
	if (!bCoordinatesInRange || PixelX < 0 || PixelY < 0 || PixelX >= ViewportSize.X || PixelY >= ViewportSize.Y)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetObjectField(TEXT("viewport_size"), MakePointObject(ViewportSize.X, ViewportSize.Y));
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(
				TEXT("Position (%g, %g) is outside the PIE viewport (0..%d, 0..%d pixels)"),
				RequestedX, RequestedY, ViewportSize.X - 1, ViewportSize.Y - 1),
			Details);
	}

	const TSharedPtr<GenericApplication> PlatformApplication = Slate.GetPlatformApplication();
	if (!PlatformApplication.IsValid() || !PlatformApplication->Cursor.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::NotAvailable,
			TEXT("This platform has no OS cursor to place"));
	}

	// FSceneViewport::bCursorHiddenDueToCapture is latched at mouse-down (OnMouseButtonDown) and cleared
	// only by mouse-up or the capture-mode tick; it has no public accessor (SceneViewport.h:459), and
	// while it is latched FSceneViewport::OnMouseMove warps the OS cursor back on every move. Public
	// queries that expose it, all evaluated only while the viewport holds mouse capture:
	//  - OnCursorQuery (SceneViewport.h:252) answers EMouseCursor::None first while the latch is set
	//    (SceneViewport.cpp:605-610); unlatched it answers ClientPtr->GetCursor(this, GetMouseX(), GetMouseY())
	//    (SceneViewport.cpp:619-624), which can itself be None (APlayerController::GetMouseCursor returns
	//    CurrentMouseCursor). The latch is therefore identified only when the query is None while the
	//    client's own GetCursor is not: that holds even when HideCursorDuringCapture or the input mode
	//    changed after the latch, which the current settings alone miss. A client cursor that is
	//    legitimately None cannot be told apart and is not refused.
	//  - Current settings that would latch on the next mouse-down: HideCursorDuringCapture
	//    (ViewportClient.h:355) with a cursor-showing controller.
	//  - IsCursorVisible (SceneViewport.h:79) is conservative extra: only editor viewport clients call
	//    ShowCursor (EditorViewportClient.cpp:5970), so it stays true for a game viewport.
	// Residual: latched, then the controller hides its cursor while still captured, is not observable
	// through public API and is not refused.
	const APlayerController* PlayerController = LocalPlayer->PlayerController;
	if (IsCursorOverrideBlocked(Viewport, ViewportClient, PlayerController))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("The PIE viewport holds hidden-cursor mouse capture; the engine warps the cursor back on the next move, so an override would not persist. Release the capture (input mode without HideCursorDuringCapture, or a mouse button release) and retry."));
	}

	BeginCursorOverrideSession();

	// Viewport pixels, not pre-scaled for DPI: SetMouse maps them through the cached viewport geometry,
	// sets CachedCursorPos and moves the OS cursor through FSlateApplication::SetCursorPos.
	Viewport->SetMouse(PixelX, PixelY);
	GCursorSession.PlacedPosition = Slate.GetCursorPos();
	// The move is this command's own; its platform message must not read as human input to a replay guard.
	CortexEditorSelfCursorMove::Expect(GCursorSession.PlacedPosition, FPlatformTime::Seconds());

	const FGeometry ViewportGeom = Viewport->GetCachedGeometry();
	const FVector2D ExpectedScreenPos = ViewportGeom.GetLocalSize().X > 0.0 && ViewportGeom.GetLocalSize().Y > 0.0
		? ViewportGeom.LocalToAbsolute((FVector2D(PixelX, PixelY) / FVector2D(ViewportSize.X, ViewportSize.Y)) * ViewportGeom.GetLocalSize())
		: GCursorSession.PlacedPosition;
	const bool bCursorReachedTarget = FVector2D::Distance(GCursorSession.PlacedPosition, ExpectedScreenPos) <= CortexCursorRestoreTolerance;

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetNumberField(TEXT("x"), PixelX);
	Data->SetNumberField(TEXT("y"), PixelY);
	Data->SetObjectField(TEXT("viewport_size"), MakePointObject(ViewportSize.X, ViewportSize.Y));

	float PlayerMouseX = 0.0f;
	float PlayerMouseY = 0.0f;
	if (PlayerController != nullptr && PlayerController->GetMousePosition(PlayerMouseX, PlayerMouseY))
	{
		Data->SetObjectField(TEXT("player_mouse_position"), MakePointObject(PlayerMouseX, PlayerMouseY));
	}
	else
	{
		Data->SetField(TEXT("player_mouse_position"), MakeShared<FJsonValueNull>());
	}
	FCortexPIEHoverDiagnostics HoverDiag = EvaluatePIEHoverAtScreenPosition(
		bCursorReachedTarget ? GCursorSession.PlacedPosition : ExpectedScreenPos);
	if (HoverDiag.bHoverPossible && !bCursorReachedTarget)
	{
		HoverDiag.bHoverPossible = false;
		HoverDiag.Reason = TEXT("pie_window_not_under_cursor");
	}
	WritePIEHoverDiagnostics(Data, HoverDiag);
	return FCortexCommandRouter::Success(Data);
}

bool FCortexEditorCursorOps::TryPlaceCursorAtScreenPosition(const FVector2D& ScreenPosition, FVector2D& OutPlacedPosition)
{
	if (!FMath::IsFinite(ScreenPosition.X) || !FMath::IsFinite(ScreenPosition.Y))
	{
		return false;
	}

	UWorld* PIEWorld = GEditor != nullptr ? GEditor->PlayWorld : nullptr;
	if (PIEWorld == nullptr)
	{
		return false;
	}

	ULocalPlayer* LocalPlayer = PIEWorld->GetFirstLocalPlayerFromController();
	UGameViewportClient* ViewportClient = LocalPlayer != nullptr ? LocalPlayer->ViewportClient.Get() : nullptr;
	FSceneViewport* Viewport = ViewportClient != nullptr ? ViewportClient->GetGameViewport() : nullptr;
	if (Viewport == nullptr || !FSlateApplication::IsInitialized())
	{
		return false;
	}

	FSlateApplication& Slate = FSlateApplication::Get();
	const TSharedPtr<GenericApplication> PlatformApplication = Slate.GetPlatformApplication();
	if (!PlatformApplication.IsValid() || !PlatformApplication->Cursor.IsValid())
	{
		return false;
	}

	const FIntPoint ViewportSize = Viewport->GetSizeXY();
	const FVector2D ViewportLocalSize = Viewport->GetCachedGeometry().GetLocalSize();
	if (ViewportSize.X <= 0 || ViewportSize.Y <= 0 || ViewportLocalSize.X <= 0.0 || ViewportLocalSize.Y <= 0.0)
	{
		return false;
	}

	// Invert FSceneViewport::SetMouse: screen -> window-local -> viewport pixels (not DPI-scaled).
	const FVector2D LocalPosition = Viewport->GetCachedGeometry().AbsoluteToLocal(ScreenPosition);
	const FVector2D PixelPosition = LocalPosition * (FVector2D(ViewportSize.X, ViewportSize.Y) / ViewportLocalSize);
	// Bound before the int32 conversion (the same guard set_pie_cursor applies to its request).
	if (!FMath::IsFinite(PixelPosition.X) || !FMath::IsFinite(PixelPosition.Y)
		|| FMath::Abs(PixelPosition.X) > CortexCursorMaxCoordinate
		|| FMath::Abs(PixelPosition.Y) > CortexCursorMaxCoordinate)
	{
		return false;
	}
	const int32 PixelX = FMath::RoundToInt32(PixelPosition.X);
	const int32 PixelY = FMath::RoundToInt32(PixelPosition.Y);
	if (PixelX < 0 || PixelY < 0 || PixelX >= ViewportSize.X || PixelY >= ViewportSize.Y)
	{
		return false;
	}

	const APlayerController* PlayerController = LocalPlayer->PlayerController;
	if (IsCursorOverrideBlocked(Viewport, ViewportClient, PlayerController))
	{
		return false;
	}

	BeginCursorOverrideSession();
	Viewport->SetMouse(PixelX, PixelY);
	const FVector2D CursorAfter = Slate.GetCursorPos();
	if (FVector2D::Distance(CursorAfter, ScreenPosition) > CortexCursorRestoreTolerance)
	{
		// The OS cursor could not move to the requested point (e.g. locked or non-interactive desktop).
		return false;
	}
	GCursorSession.PlacedPosition = CursorAfter;
	// The move is this command's own; its platform message must not read as human input to a replay guard.
	CortexEditorSelfCursorMove::Expect(GCursorSession.PlacedPosition, FPlatformTime::Seconds());
	OutPlacedPosition = GCursorSession.PlacedPosition;
	return true;
}

bool FCortexEditorCursorOps::TryViewportPixelToScreenPosition(
	const FVector2D& ViewportPixel,
	FVector2D& OutScreenPosition,
	FIntPoint* OutViewportSize)
{
	if (!FMath::IsFinite(ViewportPixel.X) || !FMath::IsFinite(ViewportPixel.Y))
	{
		return false;
	}

	UWorld* PIEWorld = GEditor != nullptr ? GEditor->PlayWorld : nullptr;
	if (PIEWorld == nullptr || GEditor->bIsSimulatingInEditor)
	{
		return false;
	}

	ULocalPlayer* LocalPlayer = PIEWorld->GetFirstLocalPlayerFromController();
	UGameViewportClient* ViewportClient = LocalPlayer != nullptr ? LocalPlayer->ViewportClient.Get() : nullptr;
	FSceneViewport* Viewport = ViewportClient != nullptr ? ViewportClient->GetGameViewport() : nullptr;
	if (Viewport == nullptr)
	{
		return false;
	}

	const FIntPoint ViewportSize = Viewport->GetSizeXY();
	const FVector2D ViewportLocalSize = Viewport->GetCachedGeometry().GetLocalSize();
	if (ViewportSize.X <= 0 || ViewportSize.Y <= 0 || ViewportLocalSize.X <= 0.0 || ViewportLocalSize.Y <= 0.0)
	{
		return false;
	}
	if (OutViewportSize != nullptr)
	{
		*OutViewportSize = ViewportSize;
	}
	if (ViewportPixel.X < 0.0 || ViewportPixel.Y < 0.0
		|| ViewportPixel.X >= ViewportSize.X || ViewportPixel.Y >= ViewportSize.Y)
	{
		return false;
	}

	// FSceneViewport::SetMouse in reverse: pixel -> viewport-local -> screen (the DPI scale lives in LocalToAbsolute).
	OutScreenPosition = Viewport->GetCachedGeometry().LocalToAbsolute(
		ViewportPixel / FVector2D(ViewportSize.X, ViewportSize.Y) * ViewportLocalSize);
	return true;
}

FCortexPIEWindowDiagnostics FCortexEditorCursorOps::InspectPIEWindowState()
{
	return ResolvePIEWindowContext().Window;
}

bool FCortexEditorCursorOps::ResolvePIEViewportTarget(FCortexPIEViewportTarget& OutTarget)
{
	OutTarget = FCortexPIEViewportTarget();
	if (!FSlateApplication::IsInitialized())
	{
		return false;
	}
	const FCortexResolvedPIEWindowContext Context = ResolvePIEWindowContext();
	if (!Context.ViewportWidget.IsValid() || !Context.PIEWindow.IsValid())
	{
		return false;
	}
	OutTarget.ViewportWidget = Context.ViewportWidget;
	OutTarget.PIEWindow = Context.PIEWindow;
	return true;
}

FCortexPIEHoverDiagnostics FCortexEditorCursorOps::EvaluatePIEHoverAtScreenPosition(const FVector2D& ScreenPosition)
{
	const FCortexResolvedPIEWindowContext Context = ResolvePIEWindowContext();
	FCortexPIEHoverDiagnostics Result;
	Result.Window = Context.Window;

	if (Context.Window.bScreenLocked)
	{
		Result.Reason = TEXT("screen_locked");
		return Result;
	}
	if (!Context.Window.bHasPIEWindow || !FSlateApplication::IsInitialized() || !Context.ViewportWidget.IsValid())
	{
		Result.Reason = TEXT("no_pie_window");
		return Result;
	}
	if (!Context.Window.bPIEWindowVisible)
	{
		Result.Reason = TEXT("pie_window_not_visible");
		return Result;
	}
	if (Context.bBlockedByModal)
	{
		Result.Reason = TEXT("modal_dialog_open");
		return Result;
	}
	if (!FMath::IsFinite(ScreenPosition.X) || !FMath::IsFinite(ScreenPosition.Y))
	{
		Result.Reason = TEXT("pie_window_not_under_cursor");
		return Result;
	}

	FSlateApplication& Slate = FSlateApplication::Get();
	if (const TSharedPtr<FSlateUser> MouseUser = Slate.GetUser(Slate.GetUserIndexForMouse()))
	{
		if (MouseUser->HasCapture(FSlateApplicationBase::CursorPointerIndex))
		{
			const FWidgetPath CaptorPath = MouseUser->GetCaptorPath(FSlateApplicationBase::CursorPointerIndex);
			if (CaptorPath.IsValid() && !WidgetPathContainsWidget(CaptorPath, Context.ViewportWidget.Get()))
			{
				Result.Reason = TEXT("mouse_captured");
				return Result;
			}
		}
	}

	const FWidgetPath HitPath = Slate.LocateWindowUnderMouse(
		ScreenPosition,
		Slate.GetInteractiveTopLevelWindows(),
		/*bIgnoreEnabledStatus*/ false,
		Slate.GetUserIndexForMouse());
	if (!HitPath.IsValid()
		|| HitPath.GetWindow() != Context.PIEWindow
		|| !WidgetPathContainsWidget(HitPath, Context.ViewportWidget.Get()))
	{
		Result.Reason = TEXT("pie_window_not_under_cursor");
		return Result;
	}

#if PLATFORM_WINDOWS
	const TSharedPtr<const FGenericWindow> NativeWindow = Context.PIEWindow->GetNativeWindow();
	const HWND PIEHwnd = NativeWindow.IsValid() ? static_cast<HWND>(NativeWindow->GetOSWindowHandle()) : nullptr;
	if (PIEHwnd != nullptr)
	{
		const POINT TargetPt = { FMath::RoundToInt32(ScreenPosition.X), FMath::RoundToInt32(ScreenPosition.Y) };
		const HWND WindowAtPoint = ::WindowFromPoint(TargetPt);
		const HWND RootAtPoint = WindowAtPoint != nullptr ? ::GetAncestor(WindowAtPoint, GA_ROOT) : nullptr;
		if (WindowAtPoint == nullptr || (WindowAtPoint != PIEHwnd && RootAtPoint != PIEHwnd))
		{
			Result.Reason = TEXT("pie_window_not_under_cursor");
			return Result;
		}
	}
#endif

	Result.bHoverPossible = true;
	return Result;
}

void FCortexEditorCursorOps::WritePIEWindowDiagnostics(
	const TSharedPtr<FJsonObject>& Data, const FCortexPIEWindowDiagnostics& Diagnostics)
{
	if (!Data.IsValid())
	{
		return;
	}
	Data->SetBoolField(TEXT("screen_locked"), Diagnostics.bScreenLocked);
	Data->SetBoolField(TEXT("pie_window_visible"), Diagnostics.bPIEWindowVisible);
	Data->SetBoolField(TEXT("pie_window_frontmost"), Diagnostics.bPIEWindowFrontmost);
}

void FCortexEditorCursorOps::WritePIEHoverDiagnostics(
	const TSharedPtr<FJsonObject>& Data, const FCortexPIEHoverDiagnostics& Diagnostics)
{
	if (!Data.IsValid())
	{
		return;
	}
	Data->SetBoolField(TEXT("hover_possible"), Diagnostics.bHoverPossible);
	if (!Diagnostics.bHoverPossible)
	{
		Data->SetStringField(
			TEXT("reason"),
			Diagnostics.Reason.IsEmpty() ? TEXT("unknown") : Diagnostics.Reason);
	}
}

#if WITH_DEV_AUTOMATION_TESTS
void FCortexEditorCursorOps::SetScreenLockedOverrideForTests(const bool bLocked)
{
	GScreenLockedOverrideForTests = bLocked;
}

void FCortexEditorCursorOps::ClearScreenLockedOverrideForTests()
{
	GScreenLockedOverrideForTests.Reset();
}
#endif

void FCortexEditorCursorOps::Shutdown()
{
	ClearEndPIESubscription();
	ClearRestoreTicker();
	GCursorSession.bRecorded = false;
}
