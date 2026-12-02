#include "CortexGraphLayoutOps.h"
#include "CortexGraphModule.h"

FCortexLayoutResult FCortexGraphLayoutOps::CalculateLayout(
	const TArray<FCortexLayoutNode>& Nodes,
	const FCortexLayoutConfig& Config,
	const TMap<FString, FIntPoint>& ExistingPositions,
	const TMap<FString, FIntPoint>& PreferredPositions)
{
	if (Nodes.Num() == 0)
	{
		return FCortexLayoutResult();
	}

	// Build lookup map
	TMap<FString, const FCortexLayoutNode*> NodeMap;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		NodeMap.Add(Node.Id, &Node);
	}

	// Pre-pass: discover parameter groups for mixed exec/data graphs
	TMap<FString, int32> NodeToGroupIndex;
	TArray<FCortexNodeGroup> Groups = DiscoverGroups(Nodes, NodeMap, NodeToGroupIndex);

	// Replace grouped nodes with group proxies for top-level layout
	TArray<FCortexLayoutNode> EffectiveNodes = BuildGroupProxyNodes(
		Nodes, Groups, NodeToGroupIndex, NodeMap, Config);

	TMap<FString, const FCortexLayoutNode*> EffectiveNodeMap;
	for (const FCortexLayoutNode& Node : EffectiveNodes)
	{
		EffectiveNodeMap.Add(Node.Id, &Node);
	}

	// Step 1: Find subgraphs
	TArray<TArray<FString>> Subgraphs = FindSubgraphs(EffectiveNodes);

	// Step 2: Layout each subgraph independently
	FCortexLayoutResult FinalResult;
	int32 SubgraphOffsetY = 0;

	for (const TArray<FString>& SubgraphIds : Subgraphs)
	{
		// Filter nodes for this subgraph
		TArray<FCortexLayoutNode> SubNodes;
		for (const FString& Id : SubgraphIds)
		{
			if (const FCortexLayoutNode* const* Found = EffectiveNodeMap.Find(Id))
			{
				SubNodes.Add(**Found);
			}
		}

		// Assign layers
		TMap<FString, int32> LayerAssignment = AssignLayers(SubNodes, Config.Direction);
		for (const auto& LayerPair : LayerAssignment)
		{
			FinalResult.LayerAssignment.Add(LayerPair.Key, LayerPair.Value);
		}

		// Order within layers
		TMap<int32, TArray<FString>> OrderedLayers = OrderNodesInLayers(LayerAssignment, SubNodes);

		// Calculate positions
		FCortexLayoutResult SubResult = CalculatePositions(OrderedLayers, SubNodes, Config);

		// Offset subgraph vertically
		int32 MaxY = 0;
		for (auto& Pair : SubResult.Positions)
		{
			Pair.Value.Y += SubgraphOffsetY;
			FinalResult.Positions.Add(Pair.Key, Pair.Value);

			// Track max Y for next subgraph offset
			const FCortexLayoutNode* const* NodePtr = EffectiveNodeMap.Find(Pair.Key);
			int32 NodeBottom = Pair.Value.Y + (NodePtr ? (*NodePtr)->Height : 100);
			if (NodeBottom > MaxY)
			{
				MaxY = NodeBottom;
			}
		}

		static constexpr int32 SubgraphGapMultiplier = 3;
		SubgraphOffsetY = MaxY + Config.VerticalSpacing * SubgraphGapMultiplier;
	}

	// Expand proxy coordinates back into individual grouped node positions
	ExpandGroupPositions(Groups, NodeToGroupIndex, NodeMap, Config, FinalResult);

	TMap<FString, int32> PreRefineExecY;
	for (const FCortexNodeGroup& Group : Groups)
	{
		if (const FIntPoint* GroupPos = FinalResult.Positions.Find(Group.ExecNodeId))
		{
			PreRefineExecY.Add(Group.ExecNodeId, GroupPos->Y);
		}
	}

	// Y-refinement: iterative median centering to reduce wire zigzag
	RefineYPositions(EffectiveNodes, NodeToGroupIndex, Subgraphs, Config, FinalResult);

	for (const FCortexNodeGroup& Group : Groups)
	{
		const int32* OriginalY = PreRefineExecY.Find(Group.ExecNodeId);
		const FIntPoint* NewExecPos = FinalResult.Positions.Find(Group.ExecNodeId);
		if (!OriginalY || !NewExecPos)
		{
			continue;
		}

		const int32 DeltaY = NewExecPos->Y - *OriginalY;
		if (DeltaY == 0)
		{
			continue;
		}

		for (const FString& DataNodeId : Group.DataNodeIds)
		{
			if (FIntPoint* DataPos = FinalResult.Positions.Find(DataNodeId))
			{
				DataPos->Y += DeltaY;
			}
		}
	}

	// Snap all final positions to a stable grid.
	for (auto& Pair : FinalResult.Positions)
	{
		Pair.Value.X = FMath::RoundToInt(
			Pair.Value.X / static_cast<float>(CortexGraphLayout::GridSnapSize)) * CortexGraphLayout::GridSnapSize;
		Pair.Value.Y = FMath::RoundToInt(
			Pair.Value.Y / static_cast<float>(CortexGraphLayout::GridSnapSize)) * CortexGraphLayout::GridSnapSize;
	}

	// Reserve immutable incremental nodes before placing any movable body. Group
	// expansion and Y refinement can escape their proxy bounds, so separation
	// must use the original bodies after the final grid snap.
	struct FPlacedBody
	{
		FIntPoint Position;
		int32 Width;
		int32 Height;
	};
	TArray<FPlacedBody> Placed;
	Placed.Reserve(Nodes.Num());
	TArray<const FCortexLayoutNode*> Movable;
	Movable.Reserve(Nodes.Num());
	const bool bExplicitTargets = Config.Mode == ECortexLayoutMode::Incremental && Config.MovableNodeIds.Num() > 0;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		const FIntPoint* Existing = ExistingPositions.Find(Node.Id);
		const bool bEstablished = Config.Mode == ECortexLayoutMode::Incremental && Existing
			&& (bExplicitTargets ? !Config.MovableNodeIds.Contains(Node.Id) : *Existing != FIntPoint::ZeroValue);
		if (bEstablished)
		{
			Placed.Add({ *Existing, Node.Width, Node.Height });
		}
		else if (FinalResult.Positions.Contains(Node.Id))
		{
			Movable.Add(&Node);
		}
	}
	Movable.Sort([&FinalResult](const FCortexLayoutNode& A, const FCortexLayoutNode& B)
	{
		const FIntPoint& APosition = FinalResult.Positions[A.Id];
		const FIntPoint& BPosition = FinalResult.Positions[B.Id];
		if (APosition.X != BPosition.X)
		{
			return APosition.X < BPosition.X;
		}
		if (APosition.Y != BPosition.Y)
		{
			return APosition.Y < BPosition.Y;
		}
		return A.Id < B.Id;
	});
	auto HasClearance = [&Placed, &Config](const FIntPoint& Position, const FCortexLayoutNode& Node)
	{
		for (const FPlacedBody& Body : Placed)
		{
			if (Position.X >= Body.Position.X + Body.Width + Config.HorizontalSpacing ||
				Body.Position.X >= Position.X + Node.Width + Config.HorizontalSpacing ||
				Position.Y >= Body.Position.Y + Body.Height + Config.VerticalSpacing ||
				Body.Position.Y >= Position.Y + Node.Height + Config.VerticalSpacing)
			{
				continue;
			}
			return false;
		}
		return true;
	};
	for (const FCortexLayoutNode* Node : Movable)
	{
		FIntPoint& Position = FinalResult.Positions[Node->Id];
		const FIntPoint* Preferred = PreferredPositions.Find(Node->Id);
		if (Preferred)
		{
			Position = *Preferred;
		}
		if (Position == FIntPoint::ZeroValue)
		{
			Position.Y = CortexGraphLayout::GridSnapSize;
		}
		if (Preferred)
		{
			// Anchor-derived positions keep the local neighbourhood readable: separate from a
			// reserved body by searching around the anchor, not only by pushing downward.
			if (!HasClearance(Position, *Node))
			{
				const int32 StepX = FMath::Max(1, Node->Width + Config.HorizontalSpacing);
				const int32 StepY = FMath::Max(1, Node->Height + Config.VerticalSpacing);
				bool bPlaced = false;
				for (int32 Ring = 1; Ring <= 16 && !bPlaced; ++Ring)
				{
					const FIntPoint Candidates[] = {
						FIntPoint(Position.X, Position.Y + Ring * StepY),
						FIntPoint(Position.X, Position.Y - Ring * StepY),
						FIntPoint(Position.X + Ring * StepX, Position.Y),
						FIntPoint(Position.X - Ring * StepX, Position.Y)
					};
					for (const FIntPoint& Candidate : Candidates)
					{
						if (HasClearance(Candidate, *Node))
						{
							Position = Candidate;
							bPlaced = true;
							break;
						}
					}
				}
				if (!bPlaced)
				{
					int32 MaxRight = Position.X;
					for (const FPlacedBody& Body : Placed)
					{
						MaxRight = FMath::Max(MaxRight, Body.Position.X + Body.Width);
					}
					Position.X = MaxRight + Config.HorizontalSpacing;
					if (Position == FIntPoint::ZeroValue)
					{
						Position.Y = CortexGraphLayout::GridSnapSize;
					}
				}
			}
		}
		else
		{
			bool bMoved;
			do
			{
				bMoved = false;
				for (const FPlacedBody& Body : Placed)
				{
					if (Position.X >= Body.Position.X + Body.Width + Config.HorizontalSpacing ||
						Body.Position.X >= Position.X + Node->Width + Config.HorizontalSpacing ||
						Position.Y >= Body.Position.Y + Body.Height + Config.VerticalSpacing ||
						Body.Position.Y >= Position.Y + Node->Height + Config.VerticalSpacing)
					{
						continue;
					}
					const int32 MinimumY = Body.Position.Y + Body.Height + Config.VerticalSpacing;
					Position.Y = FMath::CeilToInt(MinimumY / static_cast<double>(CortexGraphLayout::GridSnapSize))
						* CortexGraphLayout::GridSnapSize;
					if (Position == FIntPoint::ZeroValue)
					{
						Position.Y = CortexGraphLayout::GridSnapSize;
					}
					bMoved = true;
				}
			}
			while (bMoved);
		}
		Placed.Add({ Position, Node->Width, Node->Height });
	}

	// Incremental mode: only movable nodes are published. With an explicit target set exactly those
	// ids move; without one, the historical `(0,0)` sentinel marks an unplaced node.
	if (Config.Mode == ECortexLayoutMode::Incremental)
	{
		FCortexLayoutResult FilteredResult;
		for (const auto& Pair : FinalResult.Positions)
		{
			const FIntPoint* Existing = ExistingPositions.Find(Pair.Key);
			const bool bMovable = bExplicitTargets
				? Config.MovableNodeIds.Contains(Pair.Key)
				: (!Existing || (Existing->X == 0 && Existing->Y == 0));
			if (bMovable)
			{
				FilteredResult.Positions.Add(Pair.Key, Pair.Value);
				if (const int32* Layer = FinalResult.LayerAssignment.Find(Pair.Key))
				{
					FilteredResult.LayerAssignment.Add(Pair.Key, *Layer);
				}
			}
		}
		return FilteredResult;
	}

	return FinalResult;
}

TMap<FString, int32> FCortexGraphLayoutOps::AssignLayers(
	const TArray<FCortexLayoutNode>& Nodes,
	ECortexLayoutDirection Direction)
{
	TMap<FString, int32> LayerAssignment;
	TMap<FString, const FCortexLayoutNode*> NodeMap;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		NodeMap.Add(Node.Id, &Node);
	}

	// Build reverse adjacency: for each node, who connects TO it
	TMap<FString, TArray<FString>> IncomingExec;
	TMap<FString, TArray<FString>> IncomingData;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		for (const FString& TargetId : Node.ExecOutputs)
		{
			IncomingExec.FindOrAdd(TargetId).AddUnique(Node.Id);
		}
		for (const FString& TargetId : Node.DataOutputs)
		{
			IncomingData.FindOrAdd(TargetId).AddUnique(Node.Id);
		}
	}

	// --- Topological sort + forward longest-path pass ---
	// Compute in-degrees for exec edges
	TMap<FString, int32> InDegree;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		InDegree.FindOrAdd(Node.Id); // Ensure all nodes present
		for (const FString& TargetId : Node.ExecOutputs)
		{
			InDegree.FindOrAdd(TargetId)++;
		}
	}

	// Initialize — entry points and zero in-degree exec-connected nodes
	TArray<FString> TopoQueue;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		bool bHasExecEdge = (Node.ExecOutputs.Num() > 0) || IncomingExec.Contains(Node.Id);
		if (Node.bIsEntryPoint || (bHasExecEdge && InDegree.FindRef(Node.Id) == 0))
		{
			TopoQueue.Add(Node.Id);
			LayerAssignment.Add(Node.Id, 0);
		}
	}

	// Fallback: if no roots found (all cycles), pick first exec-connected node
	if (TopoQueue.Num() == 0)
	{
		for (const FCortexLayoutNode& Node : Nodes)
		{
			if (Node.ExecOutputs.Num() > 0 || IncomingExec.Contains(Node.Id))
			{
				TopoQueue.Add(Node.Id);
				LayerAssignment.Add(Node.Id, 0);
				break;
			}
		}
	}

	// Kahn's algorithm — process nodes in topological order
	int32 QueueIndex = 0;
	while (QueueIndex < TopoQueue.Num())
	{
		FString CurrentId = TopoQueue[QueueIndex++];
		int32 CurrentLayer = LayerAssignment.FindRef(CurrentId);
		const FCortexLayoutNode* const* CurrentPtr = NodeMap.Find(CurrentId);
		if (!CurrentPtr)
		{
			continue;
		}

		for (const FString& TargetId : (*CurrentPtr)->ExecOutputs)
		{
			// Propagate longest path
			int32 NewLayer = CurrentLayer + 1;
			int32& TargetLayer = LayerAssignment.FindOrAdd(TargetId);
			if (NewLayer > TargetLayer)
			{
				TargetLayer = NewLayer;
			}

			// Decrement in-degree; enqueue when all predecessors processed
			int32& Deg = InDegree.FindOrAdd(TargetId);
			Deg--;
			if (Deg == 0)
			{
				TopoQueue.Add(TargetId);
			}
		}
	}

	// --- Data-flow fallback for pure data-flow graphs (e.g., Materials) ---
	int32 ExecAssignedCount = LayerAssignment.Num();
	bool bHasUnassignedDataNodes = false;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		if (!LayerAssignment.Contains(Node.Id) && Node.DataOutputs.Num() > 0)
		{
			bHasUnassignedDataNodes = true;
			break;
		}
	}

	if (bHasUnassignedDataNodes || ExecAssignedCount <= 1)
	{
		// Count total exec edges — if zero, this is a pure data-flow graph
		int32 TotalExecEdges = 0;
		for (const FCortexLayoutNode& Node : Nodes)
		{
			TotalExecEdges += Node.ExecOutputs.Num();
		}

		if (TotalExecEdges == 0)
		{
			// Pure data-flow graph: run Kahn's on DataOutputs
			TMap<FString, int32> DataInDegree;
			for (const FCortexLayoutNode& Node : Nodes)
			{
				DataInDegree.FindOrAdd(Node.Id);
				for (const FString& TargetId : Node.DataOutputs)
				{
					DataInDegree.FindOrAdd(TargetId)++;
				}
			}

			// Capture sources before Kahn's modifies DataInDegree in-place.
			// Needed for source pushback after the main pass.
			TArray<FString> OriginalSources;
			for (const FCortexLayoutNode& Node : Nodes)
			{
				if (DataInDegree.FindRef(Node.Id) == 0 && Node.DataOutputs.Num() > 0)
				{
					OriginalSources.Add(Node.Id);
				}
			}

			TArray<FString> DataQueue;
			for (const FCortexLayoutNode& Node : Nodes)
			{
				if (DataInDegree.FindRef(Node.Id) == 0)
				{
					DataQueue.Add(Node.Id);
					LayerAssignment.FindOrAdd(Node.Id) = 0;
				}
			}

			int32 DataQueueIdx = 0;
			while (DataQueueIdx < DataQueue.Num())
			{
				FString CurId = DataQueue[DataQueueIdx++];
				int32 CurLayer = LayerAssignment.FindRef(CurId);
				const FCortexLayoutNode* const* CurPtr = NodeMap.Find(CurId);
				if (!CurPtr)
				{
					continue;
				}

				for (const FString& TgtId : (*CurPtr)->DataOutputs)
				{
					int32 NewLayer = CurLayer + 1;
					int32& TgtLayer = LayerAssignment.FindOrAdd(TgtId);
					if (NewLayer > TgtLayer)
					{
						TgtLayer = NewLayer;
					}

					int32& DDeg = DataInDegree.FindOrAdd(TgtId);
					DDeg--;
					if (DDeg == 0)
					{
						DataQueue.Add(TgtId);
					}
				}
			}

			// Source pushback: move source nodes closer to their consumers.
			// Kahn's pins all sources at layer 0 regardless of how deep their consumers are,
			// causing them to pile up in one tall column. Instead, place each source at
			// MinConsumerLayer-1 (just before its earliest consumer in the chain).
			for (const FString& SourceId : OriginalSources)
			{
				const FCortexLayoutNode* const* NodePtr = NodeMap.Find(SourceId);
				if (!NodePtr) continue;

				int32 MinConsumerLayer = INT_MAX;
				for (const FString& TargetId : (*NodePtr)->DataOutputs)
				{
					const int32* TargetLayer = LayerAssignment.Find(TargetId);
					if (TargetLayer && *TargetLayer < MinConsumerLayer)
					{
						MinConsumerLayer = *TargetLayer;
					}
				}

				if (MinConsumerLayer > 1)
				{
					LayerAssignment[SourceId] = MinConsumerLayer - 1;
				}
			}
		}
	}

	// Handle exec-connected nodes still not assigned (cycles)
	for (const FCortexLayoutNode& Node : Nodes)
	{
		if (!LayerAssignment.Contains(Node.Id))
		{
			bool bHasExecEdge = (Node.ExecOutputs.Num() > 0) || IncomingExec.Contains(Node.Id);
			if (bHasExecEdge)
			{
				LayerAssignment.Add(Node.Id, 0);
			}
		}
	}

	// Place data-only nodes: in the column before their rightmost consumer (MaxConsumerLayer)
	for (const FCortexLayoutNode& Node : Nodes)
	{
		if (LayerAssignment.Contains(Node.Id))
		{
			continue;
		}

		int32 MaxConsumerLayer = -1;
		for (const FString& TargetId : Node.DataOutputs)
		{
			const int32* TargetLayer = LayerAssignment.Find(TargetId);
			if (TargetLayer && *TargetLayer > MaxConsumerLayer)
			{
				MaxConsumerLayer = *TargetLayer;
			}
		}

		if (MaxConsumerLayer >= 0)
		{
			LayerAssignment.Add(Node.Id, FMath::Max(0, MaxConsumerLayer - 1));
		}
		else
		{
			LayerAssignment.Add(Node.Id, 0);
		}
	}

	// For RightToLeft direction, invert layers so entry points move rightmost.
	// Only apply to exec-flow graphs — pure data-flow Kahn's already produces
	// sources-left / sinks-right ordering naturally.
	if (Direction == ECortexLayoutDirection::RightToLeft)
	{
		int32 TotalExecEdgesForInversion = 0;
		for (const FCortexLayoutNode& Node : Nodes)
		{
			TotalExecEdgesForInversion += Node.ExecOutputs.Num();
		}

		if (TotalExecEdgesForInversion > 0)
		{
			int32 MaxLayer = 0;
			for (const auto& Pair : LayerAssignment)
			{
				if (Pair.Value > MaxLayer)
				{
					MaxLayer = Pair.Value;
				}
			}
			for (auto& Pair : LayerAssignment)
			{
				Pair.Value = MaxLayer - Pair.Value;
			}
		}
	}

	return LayerAssignment;
}

TMap<int32, TArray<FString>> FCortexGraphLayoutOps::OrderNodesInLayers(
	const TMap<FString, int32>& LayerAssignment,
	const TArray<FCortexLayoutNode>& Nodes)
{
	// Group nodes by layer
	TMap<int32, TArray<FString>> Layers;
	for (const auto& Pair : LayerAssignment)
	{
		Layers.FindOrAdd(Pair.Value).Add(Pair.Key);
	}

	// Build adjacency for barycenter calculation
	TMap<FString, TArray<FString>> AllConnections;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		TArray<FString>& Conns = AllConnections.FindOrAdd(Node.Id);
		Conns.Append(Node.ExecOutputs);
		Conns.Append(Node.DataOutputs);
	}

	// Also build reverse connections
	TMap<FString, TArray<FString>> ReverseConnections;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		for (const FString& TargetId : Node.ExecOutputs)
		{
			ReverseConnections.FindOrAdd(TargetId).AddUnique(Node.Id);
		}
		for (const FString& TargetId : Node.DataOutputs)
		{
			ReverseConnections.FindOrAdd(TargetId).AddUnique(Node.Id);
		}
	}

	// Pre-build entry point lookup
	TMap<FString, bool> EntryPointMap;
	for (const FCortexLayoutNode& N : Nodes)
	{
		EntryPointMap.Add(N.Id, N.bIsEntryPoint);
	}

	// Track Y-order indices for barycenter
	TMap<FString, float> NodeYOrder;
	for (auto& LayerPair : Layers)
	{
		TArray<FString>& LayerNodes = LayerPair.Value;
		LayerNodes.Sort([&EntryPointMap](const FString& A, const FString& B)
		{
			bool AEntry = EntryPointMap.FindRef(A);
			bool BEntry = EntryPointMap.FindRef(B);
			if (AEntry != BEntry)
			{
				return AEntry;
			}
			return A < B;
		});

		for (int32 i = 0; i < LayerNodes.Num(); ++i)
		{
			NodeYOrder.Add(LayerNodes[i], static_cast<float>(i));
		}
	}

	// Barycenter iterations (4 passes: forward/backward alternating)
	for (int32 Pass = 0; Pass < 4; ++Pass)
	{
		TArray<int32> LayerKeys;
		Layers.GetKeys(LayerKeys);
		LayerKeys.Sort();

		bool bForward = (Pass % 2 == 0);
		if (!bForward)
		{
			Algo::Reverse(LayerKeys);
		}

		for (int32 LayerIdx : LayerKeys)
		{
			TArray<FString>& LayerNodes = Layers[LayerIdx];

			for (const FString& NodeId : LayerNodes)
			{
				float Sum = 0.0f;
				int32 Count = 0;

				const TArray<FString>* RevConns = ReverseConnections.Find(NodeId);
				if (RevConns)
				{
					for (const FString& ConnId : *RevConns)
					{
						const float* Order = NodeYOrder.Find(ConnId);
						if (Order)
						{
							Sum += *Order;
							++Count;
						}
					}
				}

				const TArray<FString>* FwdConns = AllConnections.Find(NodeId);
				if (FwdConns)
				{
					for (const FString& ConnId : *FwdConns)
					{
						const float* Order = NodeYOrder.Find(ConnId);
						if (Order)
						{
							Sum += *Order;
							++Count;
						}
					}
				}

				if (Count > 0)
				{
					NodeYOrder[NodeId] = Sum / static_cast<float>(Count);
				}
			}

			LayerNodes.Sort([&NodeYOrder](const FString& A, const FString& B)
			{
				return NodeYOrder.FindRef(A) < NodeYOrder.FindRef(B);
			});

			for (int32 i = 0; i < LayerNodes.Num(); ++i)
			{
				NodeYOrder[LayerNodes[i]] = static_cast<float>(i);
			}
		}
	}

	return Layers;
}

FCortexLayoutResult FCortexGraphLayoutOps::CalculatePositions(
	const TMap<int32, TArray<FString>>& OrderedLayers,
	const TArray<FCortexLayoutNode>& Nodes,
	const FCortexLayoutConfig& Config)
{
	TMap<FString, const FCortexLayoutNode*> NodeMap;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		NodeMap.Add(Node.Id, &Node);
	}

	FCortexLayoutResult Result;

	TArray<int32> LayerKeys;
	OrderedLayers.GetKeys(LayerKeys);
	LayerKeys.Sort();

	int32 CurrentX = 0;
	TMap<int32, int32> LayerX;
	TMap<int32, int32> LayerMaxWidth;

	for (int32 LayerIdx : LayerKeys)
	{
		int32 MaxWidth = 0;
		const TArray<FString>& LayerNodes = OrderedLayers[LayerIdx];
		for (const FString& NodeId : LayerNodes)
		{
			const FCortexLayoutNode* const* NodePtr = NodeMap.Find(NodeId);
			int32 W = NodePtr ? (*NodePtr)->Width : 150;
			if (W > MaxWidth)
			{
				MaxWidth = W;
			}
		}

		LayerX.Add(LayerIdx, CurrentX);
		LayerMaxWidth.Add(LayerIdx, MaxWidth);
		// Round column advances outward so the final grid snap cannot consume
		// horizontal clearance and force an otherwise straight chain downward.
		CurrentX += FMath::CeilToInt((MaxWidth + Config.HorizontalSpacing)
			/ static_cast<double>(CortexGraphLayout::GridSnapSize)) * CortexGraphLayout::GridSnapSize;
	}

	for (int32 LayerIdx : LayerKeys)
	{
		const TArray<FString>& LayerNodes = OrderedLayers[LayerIdx];
		int32 X = LayerX[LayerIdx];

		int32 TotalHeight = 0;
		for (int32 i = 0; i < LayerNodes.Num(); ++i)
		{
			const FCortexLayoutNode* const* NodePtr = NodeMap.Find(LayerNodes[i]);
			int32 H = NodePtr ? (*NodePtr)->Height : 100;
			TotalHeight += H;
			if (i < LayerNodes.Num() - 1)
			{
				TotalHeight += Config.VerticalSpacing;
			}
		}

		int32 StartY = -TotalHeight / 2;
		int32 CurrentY = StartY;

		for (const FString& NodeId : LayerNodes)
		{
			const FCortexLayoutNode* const* NodePtr = NodeMap.Find(NodeId);
			int32 H = NodePtr ? (*NodePtr)->Height : 100;

			Result.Positions.Add(NodeId, FIntPoint(X, CurrentY));
			CurrentY += H + Config.VerticalSpacing;
		}
	}

	return Result;
}

TArray<TArray<FString>> FCortexGraphLayoutOps::FindSubgraphs(const TArray<FCortexLayoutNode>& Nodes)
{
	TMap<FString, TSet<FString>> Adjacency;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		TSet<FString>& Adj = Adjacency.FindOrAdd(Node.Id);
		for (const FString& TargetId : Node.ExecOutputs)
		{
			Adj.Add(TargetId);
			Adjacency.FindOrAdd(TargetId).Add(Node.Id);
		}
		for (const FString& TargetId : Node.DataOutputs)
		{
			Adj.Add(TargetId);
			Adjacency.FindOrAdd(TargetId).Add(Node.Id);
		}
	}

	TArray<TArray<FString>> Subgraphs;
	TSet<FString> GlobalVisited;

	for (const FCortexLayoutNode& Node : Nodes)
	{
		if (GlobalVisited.Contains(Node.Id))
		{
			continue;
		}

		TArray<FString> Component;
		TArray<FString> Queue;
		Queue.Add(Node.Id);
		GlobalVisited.Add(Node.Id);

		int32 QueueIndex = 0;
		while (QueueIndex < Queue.Num())
		{
			FString CurrentId = Queue[QueueIndex++];
			Component.Add(CurrentId);

			const TSet<FString>* Neighbors = Adjacency.Find(CurrentId);
			if (Neighbors)
			{
				for (const FString& NeighborId : *Neighbors)
				{
					if (!GlobalVisited.Contains(NeighborId))
					{
						GlobalVisited.Add(NeighborId);
						Queue.Add(NeighborId);
					}
				}
			}
		}

		Subgraphs.Add(MoveTemp(Component));
	}

	return Subgraphs;
}

TArray<FCortexGraphLayoutOps::FCortexNodeGroup> FCortexGraphLayoutOps::DiscoverGroups(
	const TArray<FCortexLayoutNode>& Nodes,
	const TMap<FString, const FCortexLayoutNode*>& NodeMap,
	TMap<FString, int32>& OutNodeToGroupIndex)
{
	TArray<FCortexNodeGroup> Groups;
	OutNodeToGroupIndex.Empty();

	// Build reverse data adjacency: for each DataOutput A->B, record B->A
	TMap<FString, TArray<FString>> ReverseDataAdj;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		for (const FString& TargetId : Node.DataOutputs)
		{
			ReverseDataAdj.FindOrAdd(TargetId).AddUnique(Node.Id);
		}
	}

	// Debug: log all nodes with their properties
	for (const FCortexLayoutNode& Node : Nodes)
	{
		UE_LOG(LogCortexGraph, Verbose, TEXT("[DiscoverGroups] Node=%s IsExec=%d DataOutputs=%d"),
			*Node.Id, (int32)Node.bIsExecNode, Node.DataOutputs.Num());
		for (const FString& DataOut : Node.DataOutputs)
		{
			UE_LOG(LogCortexGraph, Verbose, TEXT("  -> DataOutput: %s"), *DataOut);
		}
	}

	// Skip grouping when there are no exec nodes.
	bool bHasAnyExecNode = false;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		if (Node.bIsExecNode)
		{
			bHasAnyExecNode = true;
			break;
		}
	}

	UE_LOG(LogCortexGraph, Log, TEXT("[DiscoverGroups] %d nodes, bHasAnyExecNode=%d, ReverseDataAdj entries=%d"),
		Nodes.Num(), (int32)bHasAnyExecNode, ReverseDataAdj.Num());

	if (!bHasAnyExecNode)
	{
		return Groups;
	}

	// Exec nodes claim pure-data ancestors in deterministic input order.
	TSet<FString> Claimed;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		if (!Node.bIsExecNode)
		{
			continue;
		}

		FCortexNodeGroup Group;
		Group.ExecNodeId = Node.Id;

		TArray<FString> BfsQueue;
		if (const TArray<FString>* ReverseNeighbors = ReverseDataAdj.Find(Node.Id))
		{
			for (const FString& NeighborId : *ReverseNeighbors)
			{
				const FCortexLayoutNode* const* NeighborPtr = NodeMap.Find(NeighborId);
				if (NeighborPtr && !(*NeighborPtr)->bIsExecNode && !Claimed.Contains(NeighborId))
				{
					Claimed.Add(NeighborId);
					Group.DataNodeIds.Add(NeighborId);
					BfsQueue.Add(NeighborId);
				}
			}
		}

		for (int32 QueueIdx = 0; QueueIdx < BfsQueue.Num(); ++QueueIdx)
		{
			const FString& CurrentId = BfsQueue[QueueIdx];
			const TArray<FString>* RevNeighbors = ReverseDataAdj.Find(CurrentId);
			if (!RevNeighbors)
			{
				continue;
			}

			for (const FString& NeighborId : *RevNeighbors)
			{
				const FCortexLayoutNode* const* NeighborPtr = NodeMap.Find(NeighborId);
				if (NeighborPtr && !(*NeighborPtr)->bIsExecNode && !Claimed.Contains(NeighborId))
				{
					Claimed.Add(NeighborId);
					Group.DataNodeIds.Add(NeighborId);
					BfsQueue.Add(NeighborId);
				}
			}
		}

		if (Group.DataNodeIds.Num() > 0)
		{
			UE_LOG(LogCortexGraph, Log, TEXT("[DiscoverGroups] Group formed: ExecNode=%s DataNodes=%d"),
				*Group.ExecNodeId, Group.DataNodeIds.Num());
			const int32 GroupIndex = Groups.Num();
			OutNodeToGroupIndex.Add(Group.ExecNodeId, GroupIndex);
			for (const FString& DataId : Group.DataNodeIds)
			{
				OutNodeToGroupIndex.Add(DataId, GroupIndex);
			}
			Groups.Add(MoveTemp(Group));
		}
		else
		{
			UE_LOG(LogCortexGraph, Verbose, TEXT("[DiscoverGroups] ExecNode=%s: no data ancestors found"),
				*Node.Id);
		}
	}

	UE_LOG(LogCortexGraph, Log, TEXT("[DiscoverGroups] Total groups formed: %d"), Groups.Num());
	return Groups;
}

TArray<FCortexLayoutNode> FCortexGraphLayoutOps::BuildGroupProxyNodes(
	const TArray<FCortexLayoutNode>& OriginalNodes,
	const TArray<FCortexNodeGroup>& Groups,
	const TMap<FString, int32>& NodeToGroupIndex,
	const TMap<FString, const FCortexLayoutNode*>& NodeMap,
	const FCortexLayoutConfig& Config)
{
	if (Groups.Num() == 0)
	{
		return OriginalNodes;
	}

	const int32 InnerHSpacing = FMath::RoundToInt(
		Config.HorizontalSpacing * CortexGraphLayout::InnerGroupHorizontalSpacingRatio);
	const int32 InnerVSpacing = FMath::RoundToInt(
		Config.VerticalSpacing * CortexGraphLayout::InnerGroupVerticalSpacingRatio);

	TArray<FCortexLayoutNode> ProxyNodes;
	ProxyNodes.Reserve(OriginalNodes.Num());

	for (const FCortexNodeGroup& Group : Groups)
	{
		const FCortexLayoutNode* const* ExecPtr = NodeMap.Find(Group.ExecNodeId);
		if (!ExecPtr)
		{
			continue;
		}

		FCortexLayoutNode Proxy = **ExecPtr;

		int32 MaxDataWidth = 0;
		int32 MaxDataHeight = 0;
		for (const FString& DataId : Group.DataNodeIds)
		{
			const FCortexLayoutNode* const* DataPtr = NodeMap.Find(DataId);
			if (DataPtr)
			{
				MaxDataWidth = FMath::Max(MaxDataWidth, (*DataPtr)->Width);
				MaxDataHeight = FMath::Max(MaxDataHeight, (*DataPtr)->Height);
			}
		}

		// Compute chain structure for accurate proxy dimensions
		TSet<FString> GroupDataSet(Group.DataNodeIds);
		TMap<FString, TArray<FString>> InnerForward;
		TMap<FString, int32> InnerInDegree;
		for (const FString& DataId : Group.DataNodeIds)
		{
			InnerInDegree.FindOrAdd(DataId);
			const FCortexLayoutNode* const* DataPtr = NodeMap.Find(DataId);
			if (!DataPtr)
			{
				continue;
			}
			for (const FString& TargetId : (*DataPtr)->DataOutputs)
			{
				if (GroupDataSet.Contains(TargetId))
				{
					InnerForward.FindOrAdd(DataId).Add(TargetId);
					InnerInDegree.FindOrAdd(TargetId)++;
				}
			}
		}

		int32 ChainCount = 0;
		TMap<FString, int32> ChainDepth;
		TArray<FString> ChainQueue;
		for (const FString& DataId : Group.DataNodeIds)
		{
			if (InnerInDegree.FindRef(DataId) == 0)
			{
				ChainCount++;
				ChainQueue.Add(DataId);
				ChainDepth.Add(DataId, 1);
			}
		}
		ChainCount = FMath::Max(1, ChainCount);

		int32 LongestChainLength = 1;
		for (int32 Idx = 0; Idx < ChainQueue.Num(); ++Idx)
		{
			const FString& CurId = ChainQueue[Idx];
			const int32 CurDepth = ChainDepth.FindRef(CurId);
			LongestChainLength = FMath::Max(LongestChainLength, CurDepth);
			const TArray<FString>* Forward = InnerForward.Find(CurId);
			if (Forward)
			{
				for (const FString& NextId : *Forward)
				{
					int32& NextDepth = ChainDepth.FindOrAdd(NextId);
					NextDepth = FMath::Max(NextDepth, CurDepth + 1);
					LongestChainLength = FMath::Max(LongestChainLength, NextDepth);
					int32& Deg = InnerInDegree.FindOrAdd(NextId);
					Deg--;
					if (Deg == 0)
					{
						ChainQueue.Add(NextId);
					}
				}
			}
		}

		Proxy.Width = LongestChainLength * (MaxDataWidth + InnerHSpacing) + (*ExecPtr)->Width;
		Proxy.Height = FMath::Max(ChainCount * (MaxDataHeight + InnerVSpacing), (*ExecPtr)->Height);

		TArray<FString> FilteredDataOutputs;
		for (const FString& TargetId : Proxy.DataOutputs)
		{
			const int32* TargetGroup = NodeToGroupIndex.Find(TargetId);
			const int32* ProxyGroup = NodeToGroupIndex.Find(Proxy.Id);
			if (!TargetGroup || !ProxyGroup || *TargetGroup != *ProxyGroup)
			{
				FilteredDataOutputs.Add(TargetId);
			}
		}
		Proxy.DataOutputs = MoveTemp(FilteredDataOutputs);

		ProxyNodes.Add(MoveTemp(Proxy));
	}

	for (const FCortexLayoutNode& Node : OriginalNodes)
	{
		if (!NodeToGroupIndex.Contains(Node.Id))
		{
			ProxyNodes.Add(Node);
		}
	}

	return ProxyNodes;
}

void FCortexGraphLayoutOps::ExpandGroupPositions(
	const TArray<FCortexNodeGroup>& Groups,
	const TMap<FString, int32>& NodeToGroupIndex,
	const TMap<FString, const FCortexLayoutNode*>& NodeMap,
	const FCortexLayoutConfig& Config,
	FCortexLayoutResult& InOutResult)
{
	if (Groups.Num() == 0)
	{
		return;
	}

	const int32 InnerHSpacing = FMath::RoundToInt(
		Config.HorizontalSpacing * CortexGraphLayout::InnerGroupHorizontalSpacingRatio);
	const int32 InnerVSpacing = FMath::RoundToInt(
		Config.VerticalSpacing * CortexGraphLayout::InnerGroupVerticalSpacingRatio);

	for (const FCortexNodeGroup& Group : Groups)
	{
		const FIntPoint* GroupPosPtr = InOutResult.Positions.Find(Group.ExecNodeId);
		if (!GroupPosPtr || Group.DataNodeIds.Num() == 0)
		{
			continue;
		}
		const FIntPoint GroupPos = *GroupPosPtr;

		const FCortexLayoutNode* const* ExecPtr = NodeMap.Find(Group.ExecNodeId);
		if (!ExecPtr)
		{
			continue;
		}

		int32 MaxDataWidth = 0;
		for (const FString& DataId : Group.DataNodeIds)
		{
			const FCortexLayoutNode* const* DataPtr = NodeMap.Find(DataId);
			if (DataPtr)
			{
				MaxDataWidth = FMath::Max(MaxDataWidth, (*DataPtr)->Width);
			}
		}

		// Compute longest chain length via inner forward adjacency for accurate exec offset
		TSet<FString> GroupDataSetForExec(Group.DataNodeIds);
		TMap<FString, TArray<FString>> ExecInnerForward;
		TMap<FString, int32> ExecInnerInDegree;
		for (const FString& DataId : Group.DataNodeIds)
		{
			ExecInnerInDegree.FindOrAdd(DataId);
			const FCortexLayoutNode* const* DataPtr = NodeMap.Find(DataId);
			if (!DataPtr)
			{
				continue;
			}
			for (const FString& TargetId : (*DataPtr)->DataOutputs)
			{
				if (GroupDataSetForExec.Contains(TargetId))
				{
					ExecInnerForward.FindOrAdd(DataId).Add(TargetId);
					ExecInnerInDegree.FindOrAdd(TargetId)++;
				}
			}
		}

		TMap<FString, int32> Depth;
		TArray<FString> DepthQueue;
		for (const FString& DataId : Group.DataNodeIds)
		{
			if (ExecInnerInDegree.FindRef(DataId) == 0)
			{
				DepthQueue.Add(DataId);
				Depth.Add(DataId, 1);
			}
		}
		int32 LongestChain = FMath::Max(1, DepthQueue.Num() > 0 ? 1 : 0);
		for (int32 Idx = 0; Idx < DepthQueue.Num(); ++Idx)
		{
			const FString& CurId = DepthQueue[Idx];
			const int32 CurDepth = Depth.FindRef(CurId);
			LongestChain = FMath::Max(LongestChain, CurDepth);
			const TArray<FString>* Forward = ExecInnerForward.Find(CurId);
			if (Forward)
			{
				for (const FString& NextId : *Forward)
				{
					int32& NextDepth = Depth.FindOrAdd(NextId);
					NextDepth = FMath::Max(NextDepth, CurDepth + 1);
					LongestChain = FMath::Max(LongestChain, NextDepth);
					int32& Deg = ExecInnerInDegree.FindOrAdd(NextId);
					Deg--;
					if (Deg == 0)
					{
						DepthQueue.Add(NextId);
					}
				}
			}
		}

		const int32 DataRegionWidth = LongestChain * (MaxDataWidth + InnerHSpacing);

		FIntPoint ExecPos = GroupPos;
		ExecPos.X += DataRegionWidth;
		InOutResult.Positions[Group.ExecNodeId] = ExecPos;

		TSet<FString> GroupDataSet(Group.DataNodeIds);
		TMap<FString, TArray<FString>> InnerForward;
		TMap<FString, int32> InnerInDegree;
		int32 MaxDataHeight = 0;
		for (const FString& DataId : Group.DataNodeIds)
		{
			InnerInDegree.FindOrAdd(DataId, 0);
			const FCortexLayoutNode* const* DataPtr = NodeMap.Find(DataId);
			if (!DataPtr)
			{
				continue;
			}

			for (const FString& TargetId : (*DataPtr)->DataOutputs)
			{
				if (GroupDataSet.Contains(TargetId))
				{
					InnerForward.FindOrAdd(DataId).Add(TargetId);
					InnerInDegree.FindOrAdd(TargetId)++;
				}
			}
			MaxDataHeight = FMath::Max(MaxDataHeight, (*DataPtr)->Height);
		}

		TArray<FString> TopoOrder;
		TArray<FString> Queue;
		for (const FString& DataId : Group.DataNodeIds)
		{
			if (InnerInDegree.FindRef(DataId) == 0)
			{
				Queue.Add(DataId);
			}
		}
		const TArray<FString> RootNodes = Queue;

		for (int32 QueueIdx = 0; QueueIdx < Queue.Num(); ++QueueIdx)
		{
			const FString& CurId = Queue[QueueIdx];
			TopoOrder.Add(CurId);

			const TArray<FString>* Forward = InnerForward.Find(CurId);
			if (!Forward)
			{
				continue;
			}

			for (const FString& NextId : *Forward)
			{
				int32& Deg = InnerInDegree.FindOrAdd(NextId);
				Deg--;
				if (Deg == 0)
				{
					Queue.Add(NextId);
				}
			}
		}

		for (const FString& DataId : Group.DataNodeIds)
		{
			if (!TopoOrder.Contains(DataId))
			{
				TopoOrder.Add(DataId);
			}
		}

		TMap<FString, int32> NodeLaneIndex;
		int32 NextLane = 0;
		for (const FString& RootId : RootNodes)
		{
			if (NodeLaneIndex.Contains(RootId))
			{
				continue;
			}

			const int32 Lane = NextLane++;
			TArray<FString> LaneQueue;
			LaneQueue.Add(RootId);
			NodeLaneIndex.Add(RootId, Lane);

			for (int32 LaneQueueIdx = 0; LaneQueueIdx < LaneQueue.Num(); ++LaneQueueIdx)
			{
				const FString& CurId = LaneQueue[LaneQueueIdx];
				const TArray<FString>* Forward = InnerForward.Find(CurId);
				if (!Forward)
				{
					continue;
				}

				for (const FString& NextId : *Forward)
				{
					if (!NodeLaneIndex.Contains(NextId))
					{
						NodeLaneIndex.Add(NextId, Lane);
						LaneQueue.Add(NextId);
					}
				}
			}
		}

		const int32 LaneHeight = FMath::Max(1, MaxDataHeight + InnerVSpacing);

		// Center data lanes vertically at the exec node's midpoint.
		// NextLane = number of parallel data chains; each occupies LaneHeight pixels.
		const int32 ExecCenterY = ExecPos.Y + (*ExecPtr)->Height / 2;
		const int32 TotalDataHeight = NextLane > 0
			? (NextLane - 1) * LaneHeight + MaxDataHeight
			: 0;
		const int32 DataBaseY = ExecCenterY - TotalDataHeight / 2;

		// Per-lane X cursors so each chain starts independently from GroupPos.X
		TMap<int32, int32> LaneXCursor;
		for (int32 Lane = 0; Lane < NextLane; ++Lane)
		{
			LaneXCursor.Add(Lane, GroupPos.X);
		}

		for (const FString& DataId : TopoOrder)
		{
			const FCortexLayoutNode* const* DataPtr = NodeMap.Find(DataId);
			const int32 Width = DataPtr ? (*DataPtr)->Width : 150;
			const int32 Lane = NodeLaneIndex.FindRef(DataId);
			const int32 DataY = DataBaseY + Lane * LaneHeight;
			int32& LaneX = LaneXCursor.FindOrAdd(Lane);
			InOutResult.Positions.Add(DataId, FIntPoint(LaneX, DataY));
			LaneX += Width + InnerHSpacing;
		}
	}
}

void FCortexGraphLayoutOps::RefineYPositions(
	const TArray<FCortexLayoutNode>& Nodes,
	const TMap<FString, int32>& NodeToGroupIndex,
	const TArray<TArray<FString>>& Subgraphs,
	const FCortexLayoutConfig& Config,
	FCortexLayoutResult& InOutResult)
{
	TMap<FString, const FCortexLayoutNode*> NodeMap;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		NodeMap.Add(Node.Id, &Node);
	}

	TMap<FString, TArray<FString>> Neighbors;
	TMap<FString, int32> IncomingCount;
	TMap<FString, int32> OutgoingCount;
	for (const FCortexLayoutNode& Node : Nodes)
	{
		TArray<FString>& NodeNeighbors = Neighbors.FindOrAdd(Node.Id);
		OutgoingCount.FindOrAdd(Node.Id) += Node.ExecOutputs.Num() + Node.DataOutputs.Num();
		for (const FString& Target : Node.ExecOutputs)
		{
			NodeNeighbors.AddUnique(Target);
			Neighbors.FindOrAdd(Target).AddUnique(Node.Id);
			IncomingCount.FindOrAdd(Target)++;
		}

		for (const FString& Target : Node.DataOutputs)
		{
			NodeNeighbors.AddUnique(Target);
			Neighbors.FindOrAdd(Target).AddUnique(Node.Id);
			IncomingCount.FindOrAdd(Target)++;
		}
	}

	TSet<FString> SkipSet;
	for (const auto& Pair : NodeToGroupIndex)
	{
		if (!InOutResult.LayerAssignment.Contains(Pair.Key))
		{
			SkipSet.Add(Pair.Key);
		}
	}

	TMap<FString, int32> NodeToSubgraph;
	for (int32 SubgraphIndex = 0; SubgraphIndex < Subgraphs.Num(); ++SubgraphIndex)
	{
		for (const FString& Id : Subgraphs[SubgraphIndex])
		{
			NodeToSubgraph.Add(Id, SubgraphIndex);
		}
	}

	TMap<int32, TMap<int32, TArray<FString>>> SubgraphLayers;
	int32 RefinableCount = 0;
	for (const auto& Pair : InOutResult.LayerAssignment)
	{
		if (SkipSet.Contains(Pair.Key))
		{
			continue;
		}

		if (!InOutResult.Positions.Contains(Pair.Key))
		{
			continue;
		}

		const int32* SubgraphIndex = NodeToSubgraph.Find(Pair.Key);
		const int32 ResolvedSubgraph = SubgraphIndex ? *SubgraphIndex : 0;
		SubgraphLayers.FindOrAdd(ResolvedSubgraph).FindOrAdd(Pair.Value).Add(Pair.Key);
		++RefinableCount;
	}

	if (RefinableCount == 0)
	{
		return;
	}

	for (auto& SubgraphPair : SubgraphLayers)
	{
		for (auto& LayerPair : SubgraphPair.Value)
		{
			TArray<FString>& LayerNodes = LayerPair.Value;
			LayerNodes.Sort([&IncomingCount, &OutgoingCount](const FString& A, const FString& B)
			{
				const int32 AIncoming = IncomingCount.FindRef(A);
				const int32 AOutgoing = OutgoingCount.FindRef(A);
				const int32 BIncoming = IncomingCount.FindRef(B);
				const int32 BOutgoing = OutgoingCount.FindRef(B);
				const bool ATransit = (AIncoming > 0 && AOutgoing > 0);
				const bool BTransit = (BIncoming > 0 && BOutgoing > 0);
				if (ATransit != BTransit)
				{
					return ATransit;
				}

				const bool ASource = (AIncoming == 0 && AOutgoing > 0);
				const bool BSource = (BIncoming == 0 && BOutgoing > 0);
				if (ASource != BSource)
				{
					return !ASource;
				}

				return A < B;
			});
		}
	}

	const int32 SnapCeil = ((Config.VerticalSpacing + CortexGraphLayout::GridSnapSize - 1)
		/ CortexGraphLayout::GridSnapSize) * CortexGraphLayout::GridSnapSize;
	const int32 PassCount = (RefinableCount > 300) ? 4 : 8;

	for (int32 Pass = 0; Pass < PassCount; ++Pass)
	{
		const bool bForward = (Pass % 2 == 0);

		for (auto& SubgraphPair : SubgraphLayers)
		{
			TMap<int32, TArray<FString>>& LayerMap = SubgraphPair.Value;

			TArray<int32> LayerKeys;
			LayerMap.GetKeys(LayerKeys);
			LayerKeys.Sort();
			if (!bForward)
			{
				Algo::Reverse(LayerKeys);
			}

			for (int32 LayerIndex : LayerKeys)
			{
				TArray<FString>& LayerNodes = LayerMap[LayerIndex];
				if (LayerNodes.Num() == 0)
				{
					continue;
				}

				int32 OriginalTop = MAX_int32;
				int32 OriginalBottom = MIN_int32;
				for (const FString& Id : LayerNodes)
				{
					const int32 NodeY = InOutResult.Positions[Id].Y;
					const FCortexLayoutNode* const* NodePtr = NodeMap.Find(Id);
					const int32 NodeHeight = NodePtr ? (*NodePtr)->Height : 100;
					OriginalTop = FMath::Min(OriginalTop, NodeY);
					OriginalBottom = FMath::Max(OriginalBottom, NodeY + NodeHeight);
				}
				const int32 OriginalCenter = (OriginalTop + OriginalBottom) / 2;

				TArray<TPair<int32, FString>> Targets;
				for (const FString& NodeId : LayerNodes)
				{
					const FCortexLayoutNode* const* NodePtr = NodeMap.Find(NodeId);
					const int32 Height = NodePtr ? (*NodePtr)->Height : 100;

					TArray<FString> PrimaryNeighbors;
					TArray<FString> SecondaryNeighbors;
					const TArray<FString>* ConnectedNodes = Neighbors.Find(NodeId);
					if (ConnectedNodes)
					{
						for (const FString& NeighborId : *ConnectedNodes)
						{
							const int32* NeighborLayer = InOutResult.LayerAssignment.Find(NeighborId);
							const bool bIsPrimary = NeighborLayer &&
								((bForward && *NeighborLayer < LayerIndex) || (!bForward && *NeighborLayer > LayerIndex));
							if (bIsPrimary)
							{
								PrimaryNeighbors.Add(NeighborId);
							}
							else
							{
								SecondaryNeighbors.Add(NeighborId);
							}
						}
					}

					const TArray<FString>& SelectedNeighbors =
						PrimaryNeighbors.Num() > 0 ? PrimaryNeighbors : SecondaryNeighbors;

					TArray<int32> NeighborCenters;
					for (const FString& NeighborId : SelectedNeighbors)
					{
							const FIntPoint* NeighborPos = InOutResult.Positions.Find(NeighborId);
							if (!NeighborPos)
							{
								continue;
							}

						const FCortexLayoutNode* const* NeighborNode = NodeMap.Find(NeighborId);
						const int32 NeighborHeight = NeighborNode ? (*NeighborNode)->Height : 100;
						NeighborCenters.Add(NeighborPos->Y + NeighborHeight / 2);
					}

					int32 TargetY = InOutResult.Positions[NodeId].Y;
					if (NeighborCenters.Num() > 0)
					{
						NeighborCenters.Sort();
						const int32 Mid = NeighborCenters.Num() / 2;
						const int32 MedianCenter = (NeighborCenters.Num() % 2 == 1)
							? NeighborCenters[Mid]
							: (NeighborCenters[Mid - 1] + NeighborCenters[Mid]) / 2;
						TargetY = MedianCenter - Height / 2;
					}

					Targets.Add(TPair<int32, FString>(TargetY, NodeId));
				}

				for (int32 Index = 1; Index < Targets.Num(); ++Index)
				{
					const FCortexLayoutNode* const* PrevNodePtr = NodeMap.Find(Targets[Index - 1].Value);
					const int32 PrevHeight = PrevNodePtr ? (*PrevNodePtr)->Height : 100;
					const int32 PrevBottom = Targets[Index - 1].Key + PrevHeight;
					const int32 MinY = PrevBottom + SnapCeil;
					if (Targets[Index].Key < MinY)
					{
						Targets[Index].Key = MinY;
					}
				}

				const FCortexLayoutNode* const* LastNodePtr = NodeMap.Find(Targets.Last().Value);
				const int32 LastHeight = LastNodePtr ? (*LastNodePtr)->Height : 100;
				const int32 NewTop = Targets[0].Key;
				const int32 NewBottom = Targets.Last().Key + LastHeight;
				const int32 NewCenter = (NewTop + NewBottom) / 2;
				const int32 Shift = (OriginalCenter - NewCenter) / 2;

				for (auto& Target : Targets)
				{
					InOutResult.Positions[Target.Value].Y = Target.Key + Shift;
				}
			}
		}
	}
}
