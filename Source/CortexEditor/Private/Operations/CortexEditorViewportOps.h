#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class UBlueprint;
class UEdGraph;
class UEdGraphNode;

class FCortexEditorViewportOps
{
public:
	/**
	 * editor.get_viewport_info: reports the viewport a caller is looking at. target auto (default) follows the running
	 * PIE session exactly like capture_screenshot source=auto; editor reads the level editor viewport; pie is refused
	 * without a running session. The reply names the source and, for PIE, the client-area origin in screen space.
	 */
	static FCortexCommandResult GetViewportInfo(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult CaptureScreenshot(const TSharedPtr<FJsonObject>& Params);
	/**
	 * editor.capture_editor_panel: renders an Editor panel to a PNG through Slate (FSlateApplication::TakeScreenshot),
	 * reading the window's own back buffer, so no OS screen-capture permission is needed. asset_path opens that
	 * asset's editor; panel is editor (asset editor tab content), window, details (SDetailsView) or graph (SGraphEditor).
	 */
	static FCortexCommandResult CaptureEditorPanel(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SetViewportCamera(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult FocusActor(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult FocusNode(const TSharedPtr<FJsonObject>& Params);
	/**
	 * Resolves the graph and node focus_node targets: optional graph_name, graph_guid, then node_id. Pure lookup over
	 * UBlueprint::GetAllGraphs; it opens no editor.
	 */
	static bool ResolveFocusTarget(UBlueprint* Blueprint, const TSharedPtr<FJsonObject>& Params,
		UEdGraph*& OutGraph, UEdGraphNode*& OutNode, FCortexCommandResult& OutError);
	static FCortexCommandResult SetViewportMode(const TSharedPtr<FJsonObject>& Params);
};
