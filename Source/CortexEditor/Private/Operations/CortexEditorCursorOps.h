#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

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
	 * Drops the EndPIE subscription and any pending restore without restoring. Idempotent. Call from
	 * FCortexEditorModule::ShutdownModule so no delegate points into the unloaded module.
	 */
	static void Shutdown();
};
