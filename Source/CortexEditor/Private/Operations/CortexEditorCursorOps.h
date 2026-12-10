#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class SWidget;
class SWindow;

struct FCortexPIEWindowDiagnostics
{
	bool bScreenLocked = false;
	bool bHasPIEWindow = false;
	bool bPIEWindowVisible = false;
	bool bPIEWindowFrontmost = false;
};

struct FCortexPIEHoverDiagnostics
{
	FCortexPIEWindowDiagnostics Window;
	bool bHoverPossible = false;
	FString Reason;
};

/** The PIE viewport widget and its Slate window, independent of which OS window currently owns a point. */
struct FCortexPIEViewportTarget
{
	TSharedPtr<SWidget> ViewportWidget;
	TSharedPtr<SWindow> PIEWindow;
};

/**
 * editor.set_pie_cursor: places the real OS cursor, and the PIE viewport's cached cursor position,
 * at a viewport pixel so APlayerController::GetMousePosition keeps reporting it.
 *
 * The first call of a PIE session records the OS cursor. One core-ticker tick after EndPIE, once
 * viewport capture and clipping are released, the cursor is put back, but only if it is still where
 * this command last put it (the human may have moved it).
 */
class FCortexEditorCursorOps
{
public:
	static FCortexCommandResult SetPIECursor(const TSharedPtr<FJsonObject>& Params);

	/**
	 * Moves the real OS cursor, and the PIE viewport's cached cursor position, to the given Slate screen
	 * position when the active PIE player viewport contains it. Returns false without moving when there is
	 * no PIE player viewport, no platform cursor, the point is outside the viewport, or hidden-cursor mouse
	 * capture would warp the cursor back. Uses the same per-PIE restore session as SetPIECursor.
	 */
	static bool TryPlaceCursorAtScreenPosition(const FVector2D& ScreenPosition, FVector2D& OutPlacedPosition);

	/**
	 * Slate screen position of a PIE viewport pixel — the pixels `capture_screenshot` returns — using the inverse of
	 * the conversion TryPlaceCursorAtScreenPosition applies (pixel -> viewport-local -> absolute, DPI scale included).
	 * False without a running PIE session, before the viewport is laid out, or when the pixel is outside it.
	 * Writes the viewport's pixel size into OutViewportSize when it can be resolved.
	 */
	static bool TryViewportPixelToScreenPosition(
		const FVector2D& ViewportPixel,
		FVector2D& OutScreenPosition,
		FIntPoint* OutViewportSize = nullptr);

	/** Inspects OS screen lock and PIE window visibility/frontmost state on the Game Thread. */
	static FCortexPIEWindowDiagnostics InspectPIEWindowState();

	/** Evaluates whether Slate can route pointer hover to the PIE viewport at ScreenPosition. */
	static FCortexPIEHoverDiagnostics EvaluatePIEHoverAtScreenPosition(const FVector2D& ScreenPosition);

	/**
	 * Resolves the PIE viewport widget and its window without consulting the OS cursor or the window
	 * under a point. Used by inject_mouse target=pie_window to route inside the PIE window even when
	 * another window covers the point.
	 */
	static bool ResolvePIEViewportTarget(FCortexPIEViewportTarget& OutTarget);

	/** Writes screen_locked, pie_window_visible, and pie_window_frontmost onto Data. */
	static void WritePIEWindowDiagnostics(const TSharedPtr<FJsonObject>& Data, const FCortexPIEWindowDiagnostics& Diagnostics);

	/** Writes hover_possible and (when false) reason onto Data. */
	static void WritePIEHoverDiagnostics(const TSharedPtr<FJsonObject>& Data, const FCortexPIEHoverDiagnostics& Diagnostics);

#if WITH_DEV_AUTOMATION_TESTS
	static void SetScreenLockedOverrideForTests(bool bLocked);
	static void ClearScreenLockedOverrideForTests();
#endif

	/**
	 * Drops the EndPIE subscription and any pending restore without restoring. Idempotent. Call from
	 * FCortexEditorModule::ShutdownModule so no delegate points into the unloaded module.
	 */
	static void Shutdown();
};
