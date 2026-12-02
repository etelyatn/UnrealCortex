#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"
#include "Operations/CortexGraphNodeOps.h"

class UEdGraph;
class UEdGraphNode;
class FJsonObject;

/** One node of an authoring patch as the layout planner sees it. */
struct FCortexPatchPlacementNode
{
	FString ClientId;
	/** The transient planned node: its pins and measured body are the planned intent. */
	UEdGraphNode* PlannedNode = nullptr;
	/** True for a node this request creates; false for a reused identity that already exists. */
	bool bCreated = false;
	bool bHasExplicitPosition = false;
	FIntPoint ExplicitPosition = FIntPoint::ZeroValue;
	bool bHasPlacement = false;
	FCortexNodePlacementRequest Placement;
	/** Live position when the identity already exists (reused). */
	FIntPoint ReusedPosition = FIntPoint::ZeroValue;
};

/** One planned edge of the authoring shell, already resolved to its pins. */
struct FCortexPatchPlacementEdge
{
	FString FromId;
	FString FromPin;
	FString ToId;
	FString ToPin;
	bool bExec = false;
};

/** One established-body shift requested by `layout.make_room`. */
struct FCortexPatchPlacementShift
{
	FGuid NodeGuid;
	FString NodeId;
	FIntPoint From = FIntPoint::ZeroValue;
	FIntPoint To = FIntPoint::ZeroValue;
};

struct FCortexPatchLayoutPlan
{
	/** Planned or live final position of every patch identity, created and reused. */
	TMap<FString, FIntPoint> Positions;
	TArray<FCortexPatchPlacementShift> Shifts;
	TArray<FString> UnplacedClientIds;
	/** Bounded published inventory: make_room, shifted_nodes and unplaced_nodes. */
	TSharedPtr<FJsonObject> Inventory;
};

/**
 * Plans where an authoring patch's nodes go before the first mutation.
 *
 * Explicit positions are exact and never adjusted. `placement` resolves in dependency order against
 * planned or established anchors. A created node with neither is placed from its planned links
 * (exec insertion between its neighbours, pure source left of its consumer, otherwise beside its
 * single neighbour). Auto and placement positions avoid measured established and already-placed
 * bodies with a bounded search. Established bodies move only when `make_room` is requested.
 */
class FCortexGraphPatchPlacement
{
public:
	static bool Plan(
		UEdGraph* ExistingGraph,
		const TMap<FString, UEdGraphNode*>& ReservedNodes,
		const TArray<FCortexPatchPlacementNode>& Nodes,
		const TArray<FCortexPatchPlacementEdge>& Connections,
		const TArray<FCortexPatchPlacementEdge>& Disconnects,
		bool bMakeRoom,
		FCortexPatchLayoutPlan& OutPlan,
		FCortexCommandResult& OutError);
};
