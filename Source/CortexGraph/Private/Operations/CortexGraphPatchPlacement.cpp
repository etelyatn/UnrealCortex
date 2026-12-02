#include "Operations/CortexGraphPatchPlacement.h"

#include "Operations/CortexGraphNodeOps.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"

namespace
{
	constexpr int32 PlacementHorizontalSpacing = 80;
	constexpr int32 PlacementVerticalSpacing = 40;
	constexpr int32 PlacementPinRowHeight = 24;
	constexpr int32 PlacementPinFirstRow = 32;
	constexpr int32 PlacementMaxCandidates = 64;
	constexpr int32 PlacementMaxPasses = 128;

	struct FPlacementBody
	{
		FIntPoint Position = FIntPoint::ZeroValue;
		FIntPoint Size = FIntPoint::ZeroValue;
	};

	bool PlacementBodiesOverlap(const FPlacementBody& A, const FPlacementBody& B)
	{
		return A.Position.X < B.Position.X + B.Size.X && B.Position.X < A.Position.X + A.Size.X
			&& A.Position.Y < B.Position.Y + B.Size.Y && B.Position.Y < A.Position.Y + A.Size.Y;
	}

	bool PlacementHasClearance(const FPlacementBody& A, const FPlacementBody& B)
	{
		return A.Position.X >= B.Position.X + B.Size.X + PlacementHorizontalSpacing
			|| B.Position.X >= A.Position.X + A.Size.X + PlacementHorizontalSpacing
			|| A.Position.Y >= B.Position.Y + B.Size.Y + PlacementVerticalSpacing
			|| B.Position.Y >= A.Position.Y + A.Size.Y + PlacementVerticalSpacing;
	}

	/** Ordinal row of one visible input pin; used to sit a pure source near the consumed header row. */
	int32 PlacementPinRowOffset(UEdGraphNode* Node, const FName PinName)
	{
		if (!Node)
		{
			return PlacementPinFirstRow;
		}
		int32 VisibleIndex = 0;
		for (const UEdGraphPin* Pin : Node->Pins)
		{
			if (!Pin || Pin->Direction != EGPD_Input || Pin->bHidden)
			{
				continue;
			}
			if (Pin->PinName == PinName)
			{
				return PlacementPinFirstRow + VisibleIndex * PlacementPinRowHeight;
			}
			++VisibleIndex;
		}
		return PlacementPinFirstRow;
	}

	bool ComputeBeside(const FIntPoint& AnchorPosition, const FIntPoint& AnchorSize,
		const FIntPoint& NewNodeSize, const FCortexNodePlacementRequest& Placement, FIntPoint& OutPosition)
	{
		int64 X = static_cast<int64>(AnchorPosition.X) + Placement.Offset.X;
		int64 Y = static_cast<int64>(AnchorPosition.Y) + Placement.Offset.Y;
		switch (Placement.Side)
		{
		case ECortexNodePlacementSide::Left:
			X -= static_cast<int64>(Placement.Gap) + NewNodeSize.X;
			break;
		case ECortexNodePlacementSide::Right:
			X += static_cast<int64>(AnchorSize.X) + Placement.Gap;
			break;
		case ECortexNodePlacementSide::Above:
			Y -= static_cast<int64>(Placement.Gap) + NewNodeSize.Y;
			break;
		case ECortexNodePlacementSide::Below:
			Y += static_cast<int64>(AnchorSize.Y) + Placement.Gap;
			break;
		}
		if (X < MIN_int32 || X > MAX_int32 || Y < MIN_int32 || Y > MAX_int32)
		{
			return false;
		}
		OutPosition = FIntPoint(static_cast<int32>(X), static_cast<int32>(Y));
		return true;
	}

	TSharedPtr<FJsonObject> MakePositionJson(const FIntPoint& Position)
	{
		TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetNumberField(TEXT("x"), Position.X);
		Object->SetNumberField(TEXT("y"), Position.Y);
		return Object;
	}
}

bool FCortexGraphPatchPlacement::Plan(
	UEdGraph* ExistingGraph,
	const TMap<FString, UEdGraphNode*>& ReservedNodes,
	const TArray<FCortexPatchPlacementNode>& Nodes,
	const TArray<FCortexPatchPlacementEdge>& Connections,
	const TArray<FCortexPatchPlacementEdge>& Disconnects,
	bool bMakeRoom,
	FCortexPatchLayoutPlan& OutPlan,
	FCortexCommandResult& OutError)
{
	OutPlan = FCortexPatchLayoutPlan();
	OutError = FCortexCommandResult();

	TMap<FString, const FCortexPatchPlacementNode*> RequestByClientId;
	TMap<UEdGraphNode*, const FCortexPatchPlacementNode*> RequestByNode;
	TMap<FString, UEdGraphNode*> IdentityToNode = ReservedNodes;
	for (const FCortexPatchPlacementNode& Request : Nodes)
	{
		RequestByClientId.Add(Request.ClientId, &Request);
		if (Request.PlannedNode)
		{
			RequestByNode.Add(Request.PlannedNode, &Request);
			IdentityToNode.Add(Request.ClientId, Request.PlannedNode);
		}
	}

	TArray<UEdGraphNode*> LiveNodes;
	TMap<FGuid, UEdGraphNode*> LiveByGuid;
	TMap<FString, UEdGraphNode*> LiveByName;
	if (ExistingGraph)
	{
		for (UEdGraphNode* Node : ExistingGraph->Nodes)
		{
			if (!Node) continue;
			LiveNodes.Add(Node);
			if (Node->NodeGuid.IsValid())
			{
				LiveByGuid.Add(Node->NodeGuid, Node);
			}
			LiveByName.Add(Node->GetName(), Node);
		}
	}

	auto ResolveIdentity = [&](const FString& Identity) -> UEdGraphNode*
	{
		if (UEdGraphNode* const* Found = IdentityToNode.Find(Identity))
		{
			return *Found;
		}
		FGuid Guid;
		if (FGuid::Parse(Identity, Guid))
		{
			if (UEdGraphNode* const* Found = LiveByGuid.Find(Guid))
			{
				return *Found;
			}
		}
		if (UEdGraphNode* const* Found = LiveByName.Find(Identity))
		{
			return *Found;
		}
		return nullptr;
	};

	TMap<UEdGraphNode*, FIntPoint> Sizes;
	auto SizeOf = [&Sizes](UEdGraphNode* Node) -> FIntPoint
	{
		if (!Node)
		{
			return FIntPoint(200, 100);
		}
		if (const FIntPoint* Found = Sizes.Find(Node))
		{
			return *Found;
		}
		FIntPoint Size;
		if (!FCortexGraphNodeOps::EstimateNodeBodySize(Node, Size))
		{
			Size = FIntPoint(200, 100);
		}
		Size.X = FMath::Max(1, Size.X);
		Size.Y = FMath::Max(1, Size.Y);
		Sizes.Add(Node, Size);
		return Size;
	};

	TMap<UEdGraphNode*, FIntPoint> Positions;
	TMap<UEdGraphNode*, FIntPoint> InitialPositions;
	for (const auto& Pair : ReservedNodes)
	{
		if (Pair.Value && !Positions.Contains(Pair.Value))
		{
			Positions.Add(Pair.Value, FIntPoint(Pair.Value->NodePosX, Pair.Value->NodePosY));
			InitialPositions.Add(Pair.Value, FIntPoint(Pair.Value->NodePosX, Pair.Value->NodePosY));
		}
	}
	for (UEdGraphNode* Node : LiveNodes)
	{
		const FIntPoint Position(Node->NodePosX, Node->NodePosY);
		Positions.Add(Node, Position);
		InitialPositions.Add(Node, Position);
	}
	for (const FCortexPatchPlacementNode& Request : Nodes)
	{
		if (Request.bCreated || !Request.PlannedNode) continue;
		Positions.Add(Request.PlannedNode, Request.ReusedPosition);
		InitialPositions.Add(Request.PlannedNode, Request.ReusedPosition);
		Request.PlannedNode->NodePosX = Request.ReusedPosition.X;
		Request.PlannedNode->NodePosY = Request.ReusedPosition.Y;
	}

	struct FResolvedEdge
	{
		UEdGraphNode* From = nullptr;
		FName FromPin;
		UEdGraphNode* To = nullptr;
		FName ToPin;
		bool bExec = false;
	};
	auto ResolveEdges = [&](const TArray<FCortexPatchPlacementEdge>& Source, TArray<FResolvedEdge>& Out) -> bool
	{
		for (const FCortexPatchPlacementEdge& Edge : Source)
		{
			UEdGraphNode* From = ResolveIdentity(Edge.FromId);
			UEdGraphNode* To = ResolveIdentity(Edge.ToId);
			if (!From || !To)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::NodeNotFound,
					FString::Printf(TEXT("patch layout could not resolve edge '%s' -> '%s'"), *Edge.FromId, *Edge.ToId));
				return false;
			}
			Out.Add({ From, FName(*Edge.FromPin), To, FName(*Edge.ToPin), Edge.bExec });
		}
		return true;
	};
	TArray<FResolvedEdge> ResolvedConnections;
	TArray<FResolvedEdge> ResolvedDisconnects;
	if (!ResolveEdges(Connections, ResolvedConnections) || !ResolveEdges(Disconnects, ResolvedDisconnects))
	{
		return false;
	}

	auto IsCreatedNode = [&RequestByNode](UEdGraphNode* Node) -> bool
	{
		const FCortexPatchPlacementNode* const* Request = RequestByNode.Find(Node);
		return Request && (*Request)->bCreated;
	};

	// `layout.make_room`: when an auto-placed exec insertion does not fit between its established
	// neighbours, shift the successor's established downstream exec closure (and any established body
	// that would overlap it) right by the needed width. Without the flag no established node moves.
	if (bMakeRoom && ExistingGraph)
	{
		TMap<UEdGraphNode*, FIntPoint> ShiftFrom;
		TMap<UEdGraphNode*, FIntPoint> ShiftTo;
		auto ShiftBody = [&](UEdGraphNode* Node, const int32 DeltaX)
		{
			if (!Node || DeltaX == 0) return;
			if (!ShiftFrom.Contains(Node))
			{
				ShiftFrom.Add(Node, InitialPositions.FindRef(Node));
				ShiftTo.Add(Node, Positions.FindRef(Node));
			}
			FIntPoint& Position = Positions.FindOrAdd(Node);
			Position.X += DeltaX;
			ShiftTo[Node] = Position;
		};
		auto LiveExecOutputs = [&](UEdGraphNode* Node, TArray<UEdGraphNode*>& Out)
		{
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				if (!Pin || Pin->Direction != EGPD_Output || Pin->PinType.PinCategory != UEdGraphSchema_K2::PC_Exec) continue;
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					UEdGraphNode* LinkedNode = Linked ? Linked->GetOwningNode() : nullptr;
					if (LinkedNode && LiveByGuid.Contains(LinkedNode->NodeGuid))
					{
						Out.AddUnique(LinkedNode);
					}
				}
			}
		};
		auto LiveExecInputs = [&](UEdGraphNode* Node, TArray<UEdGraphNode*>& Out)
		{
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				if (!Pin || Pin->Direction != EGPD_Input || Pin->PinType.PinCategory != UEdGraphSchema_K2::PC_Exec) continue;
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					UEdGraphNode* LinkedNode = Linked ? Linked->GetOwningNode() : nullptr;
					if (LinkedNode && LiveByGuid.Contains(LinkedNode->NodeGuid))
					{
						Out.AddUnique(LinkedNode);
					}
				}
			}
		};

		for (const FCortexPatchPlacementNode& Request : Nodes)
		{
			if (!Request.bCreated || !Request.PlannedNode || Request.bHasExplicitPosition || Request.bHasPlacement)
			{
				continue;
			}
			TArray<FResolvedEdge> Incoming;
			TArray<FResolvedEdge> Outgoing;
			for (const FResolvedEdge& Edge : ResolvedConnections)
			{
				if (Edge.To == Request.PlannedNode) Incoming.Add(Edge);
				if (Edge.From == Request.PlannedNode) Outgoing.Add(Edge);
			}
			for (const FResolvedEdge& In : Incoming)
			{
				if (!In.bExec || IsCreatedNode(In.From)) continue;
				for (const FResolvedEdge& Out : Outgoing)
				{
					if (!Out.bExec || IsCreatedNode(Out.To)) continue;
					bool bReplacedDirectLink = false;
					for (const FResolvedEdge& Disconnect : ResolvedDisconnects)
					{
						if (Disconnect.From == In.From && Disconnect.To == Out.To)
						{
							bReplacedDirectLink = true;
							break;
						}
					}
					if (!bReplacedDirectLink) continue;

					const FIntPoint AnchorPosition = Positions.FindRef(In.From);
					const FIntPoint AnchorSize = SizeOf(In.From);
					const FIntPoint NewSize = SizeOf(Request.PlannedNode);
					const FIntPoint SuccessorPosition = Positions.FindRef(Out.To);
					const int32 NeededRight = AnchorPosition.X + AnchorSize.X + PlacementHorizontalSpacing
						+ NewSize.X + PlacementHorizontalSpacing;
					const int32 DeltaX = NeededRight - SuccessorPosition.X;
					if (DeltaX <= 0) continue;

					// Protect the insertion's upstream chain: make-room never moves the nodes before it.
					TSet<UEdGraphNode*> Protected;
					TArray<UEdGraphNode*> UpstreamQueue;
					Protected.Add(In.From);
					UpstreamQueue.Add(In.From);
					while (UpstreamQueue.Num() > 0)
					{
						UEdGraphNode* Current = UpstreamQueue.Pop(EAllowShrinking::No);
						TArray<UEdGraphNode*> Inputs;
						LiveExecInputs(Current, Inputs);
						for (UEdGraphNode* Input : Inputs)
						{
							if (!Protected.Contains(Input))
							{
								Protected.Add(Input);
								UpstreamQueue.Add(Input);
							}
						}
					}
					TSet<UEdGraphNode*> ShiftSet;
					TArray<UEdGraphNode*> DownstreamQueue;
					DownstreamQueue.Add(Out.To);
					ShiftSet.Add(Out.To);
					while (DownstreamQueue.Num() > 0)
					{
						UEdGraphNode* Current = DownstreamQueue.Pop(EAllowShrinking::No);
						TArray<UEdGraphNode*> Outputs;
						LiveExecOutputs(Current, Outputs);
						for (UEdGraphNode* Output : Outputs)
						{
							if (!Protected.Contains(Output) && !ShiftSet.Contains(Output))
							{
								ShiftSet.Add(Output);
								DownstreamQueue.Add(Output);
							}
						}
					}
					// Any established body a shifted body would collide with is shifted too, so the
					// published shift set is exactly the set of established nodes that move.
					bool bExpanded = true;
					while (bExpanded)
					{
						bExpanded = false;
						for (UEdGraphNode* Candidate : LiveNodes)
						{
							if (ShiftSet.Contains(Candidate) || Protected.Contains(Candidate)) continue;
							const FPlacementBody CandidateBody{ Positions.FindRef(Candidate), SizeOf(Candidate) };
							for (UEdGraphNode* Shifted : ShiftSet)
							{
								FPlacementBody ShiftedBody{ Positions.FindRef(Shifted), SizeOf(Shifted) };
								ShiftedBody.Position.X += DeltaX;
								if (PlacementBodiesOverlap(CandidateBody, ShiftedBody))
								{
									ShiftSet.Add(Candidate);
									bExpanded = true;
									break;
								}
							}
						}
					}
					for (UEdGraphNode* Shifted : ShiftSet)
					{
						ShiftBody(Shifted, DeltaX);
					}
				}
			}
		}
		for (const auto& Pair : ShiftFrom)
		{
			FCortexPatchPlacementShift Shift;
			Shift.NodeGuid = Pair.Key->NodeGuid;
			Shift.NodeId = Pair.Key->GetName();
			Shift.From = Pair.Value;
			Shift.To = ShiftTo.FindRef(Pair.Key);
			OutPlan.Shifts.Add(Shift);
		}
		OutPlan.Shifts.Sort([](const FCortexPatchPlacementShift& A, const FCortexPatchPlacementShift& B)
		{
			return A.NodeId < B.NodeId;
		});
	}

	TMap<FString, FIntPoint> Resolved;
	auto TryGetNodePosition = [&](UEdGraphNode* Node, FIntPoint& OutPosition) -> bool
	{
		if (!Node) return false;
		if (const FCortexPatchPlacementNode* const* Request = RequestByNode.Find(Node))
		{
			if ((*Request)->bCreated)
			{
				if (const FIntPoint* Found = Resolved.Find((*Request)->ClientId))
				{
					OutPosition = *Found;
					return true;
				}
				return false;
			}
		}
		if (const FIntPoint* Found = Positions.Find(Node))
		{
			OutPosition = *Found;
			return true;
		}
		return false;
	};
	auto TryGetIdentityPosition = [&](const FString& Identity, FIntPoint& OutPosition, UEdGraphNode*& OutNode) -> bool
	{
		OutNode = ResolveIdentity(Identity);
		return OutNode && TryGetNodePosition(OutNode, OutPosition);
	};

	// Validate every explicit placement anchor before resolution, so an unknown anchor is always
	// NODE_NOT_FOUND and never masked by a dependency-cycle refusal.
	for (const FCortexPatchPlacementNode& Request : Nodes)
	{
		if (!Request.bCreated || !Request.bHasPlacement) continue;
		if (!ResolveIdentity(Request.Placement.AnchorId))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::NodeNotFound,
				FString::Printf(TEXT("placement.relative_to node not found in the resolved graph: %s"), *Request.Placement.AnchorId));
			return false;
		}
	}

	TSet<FString> Pending;
	for (const FCortexPatchPlacementNode& Request : Nodes)
	{
		if (!Request.bCreated) continue;
		if (Request.bHasExplicitPosition)
		{
			Resolved.Add(Request.ClientId, Request.ExplicitPosition);
			if (Request.PlannedNode)
			{
				Request.PlannedNode->NodePosX = Request.ExplicitPosition.X;
				Request.PlannedNode->NodePosY = Request.ExplicitPosition.Y;
			}
		}
		else
		{
			Pending.Add(Request.ClientId);
		}
	}

	auto TryAutoPlacement = [&](const FCortexPatchPlacementNode& Request, FIntPoint& OutPosition) -> bool
	{
		UEdGraphNode* Planned = Request.PlannedNode;
		if (!Planned)
		{
			return false;
		}
		// Exec insertion (or generally an exec successor): right of its producer, on the producer's row.
		for (const FResolvedEdge& Edge : ResolvedConnections)
		{
			FIntPoint ProducerPosition;
			if (Edge.To == Planned && Edge.bExec && TryGetNodePosition(Edge.From, ProducerPosition))
			{
				OutPosition = FIntPoint(ProducerPosition.X + SizeOf(Edge.From).X + PlacementHorizontalSpacing, ProducerPosition.Y);
				return true;
			}
		}
		// Pure source feeding a consumer input: left of the consumer, offset toward the consumed pin.
		for (const FResolvedEdge& Edge : ResolvedConnections)
		{
			FIntPoint ConsumerPosition;
			if (Edge.From == Planned && !Edge.bExec && TryGetNodePosition(Edge.To, ConsumerPosition))
			{
				OutPosition = FIntPoint(
					ConsumerPosition.X - SizeOf(Planned).X - PlacementHorizontalSpacing,
					ConsumerPosition.Y + PlacementPinRowOffset(Edge.To, Edge.ToPin));
				return true;
			}
		}
		// Any remaining incoming link: right of its producer.
		for (const FResolvedEdge& Edge : ResolvedConnections)
		{
			FIntPoint ProducerPosition;
			if (Edge.To == Planned && TryGetNodePosition(Edge.From, ProducerPosition))
			{
				OutPosition = FIntPoint(ProducerPosition.X + SizeOf(Edge.From).X + PlacementHorizontalSpacing, ProducerPosition.Y);
				return true;
			}
		}
		// Any remaining outgoing link: left of its consumer.
		for (const FResolvedEdge& Edge : ResolvedConnections)
		{
			FIntPoint ConsumerPosition;
			if (Edge.From == Planned && TryGetNodePosition(Edge.To, ConsumerPosition))
			{
				OutPosition = FIntPoint(
					ConsumerPosition.X - SizeOf(Planned).X - PlacementHorizontalSpacing,
					ConsumerPosition.Y + PlacementPinRowOffset(Edge.To, Edge.ToPin));
				return true;
			}
		}
		return false;
	};

	for (int32 Pass = 0; Pass < PlacementMaxPasses && Pending.Num() > 0; ++Pass)
	{
		bool bProgress = false;
		for (auto It = Pending.CreateIterator(); It; ++It)
		{
			const FString ClientId = *It;
			const FCortexPatchPlacementNode* const* RequestPtr = RequestByClientId.Find(ClientId);
			if (!RequestPtr) { It.RemoveCurrent(); continue; }
			const FCortexPatchPlacementNode& Request = **RequestPtr;
			FIntPoint Position;
			if (Request.bHasPlacement)
			{
				FIntPoint AnchorPosition;
				UEdGraphNode* Anchor = nullptr;
				if (!TryGetIdentityPosition(Request.Placement.AnchorId, AnchorPosition, Anchor))
				{
					continue;
				}
				if (!ComputeBeside(AnchorPosition, SizeOf(Anchor), SizeOf(Request.PlannedNode), Request.Placement, Position))
				{
					OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
						TEXT("placement puts the node outside the supported coordinate range; use a smaller gap"));
					return false;
				}
			}
			else if (!TryAutoPlacement(Request, Position))
			{
				continue;
			}
			Resolved.Add(ClientId, Position);
			if (Request.PlannedNode)
			{
				Request.PlannedNode->NodePosX = Position.X;
				Request.PlannedNode->NodePosY = Position.Y;
			}
			It.RemoveCurrent();
			bProgress = true;
		}
		if (!bProgress)
		{
			break;
		}
	}

	// What remains cannot be anchored: explicit placements that still wait on another unresolved
	// placement are a dependency cycle (authoring error); link-derived nodes with no resolved
	// neighbour are reported as unplaced and stay at the origin.
	for (const FString& ClientId : Pending)
	{
		const FCortexPatchPlacementNode* const* RequestPtr = RequestByClientId.Find(ClientId);
		if (!RequestPtr) continue;
		const FCortexPatchPlacementNode& Request = **RequestPtr;
		if (Request.bHasPlacement)
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("placement for client_id '%s' could not resolve its anchor: dependency cycle or unplaced anchor"),
					*ClientId));
			return false;
		}
		Resolved.Add(ClientId, FIntPoint::ZeroValue);
		OutPlan.UnplacedClientIds.Add(ClientId);
		if (Request.PlannedNode)
		{
			Request.PlannedNode->NodePosX = 0;
			Request.PlannedNode->NodePosY = 0;
		}
	}
	OutPlan.UnplacedClientIds.Sort();

	// Position every created body: explicit positions stay exact, auto/placement bodies keep their
	// planned spot when it has clearance and otherwise move to the nearest free body around it.
	TArray<FPlacementBody> Obstacles;
	Obstacles.Reserve(LiveNodes.Num() + Nodes.Num());
	for (UEdGraphNode* Live : LiveNodes)
	{
		Obstacles.Add({ Positions.FindRef(Live), SizeOf(Live) });
	}
	auto Fits = [&Obstacles](const FPlacementBody& Candidate)
	{
		for (const FPlacementBody& Obstacle : Obstacles)
		{
			if (!PlacementHasClearance(Candidate, Obstacle))
			{
				return false;
			}
		}
		return true;
	};

	for (const FCortexPatchPlacementNode& Request : Nodes)
	{
		if (!Request.bCreated) continue;
		const FIntPoint* Found = Resolved.Find(Request.ClientId);
		if (!Found) continue;
		const FIntPoint Size = SizeOf(Request.PlannedNode);
		FIntPoint Position = *Found;
		const bool bUnplaced = OutPlan.UnplacedClientIds.Contains(Request.ClientId);
		if (!Request.bHasExplicitPosition && !bUnplaced)
		{
			FPlacementBody Candidate{ Position, Size };
			if (!Fits(Candidate))
			{
				const int32 StepX = Size.X + PlacementHorizontalSpacing;
				const int32 StepY = Size.Y + PlacementVerticalSpacing;
				bool bPlaced = false;
				for (int32 Ring = 1; Ring <= PlacementMaxCandidates / 4 && !bPlaced; ++Ring)
				{
					const FIntPoint Candidates[] = {
						FIntPoint(Position.X, Position.Y + Ring * StepY),
						FIntPoint(Position.X, Position.Y - Ring * StepY),
						FIntPoint(Position.X + Ring * StepX, Position.Y),
						FIntPoint(Position.X - Ring * StepX, Position.Y)
					};
					for (const FIntPoint& Try : Candidates)
					{
						FPlacementBody Body{ Try, Size };
						if (Fits(Body))
						{
							Position = Try;
							bPlaced = true;
							break;
						}
					}
				}
				if (!bPlaced)
				{
					int32 MaxRight = Position.X;
					for (const FPlacementBody& Obstacle : Obstacles)
					{
						MaxRight = FMath::Max(MaxRight, Obstacle.Position.X + Obstacle.Size.X);
					}
					Position.X = MaxRight + PlacementHorizontalSpacing;
				}
			}
			Resolved[Request.ClientId] = Position;
			if (Request.PlannedNode)
			{
				Request.PlannedNode->NodePosX = Position.X;
				Request.PlannedNode->NodePosY = Position.Y;
			}
		}
		Obstacles.Add({ Position, Size });
	}

	for (const FCortexPatchPlacementNode& Request : Nodes)
	{
		if (const FIntPoint* Found = Resolved.Find(Request.ClientId))
		{
			OutPlan.Positions.Add(Request.ClientId, *Found);
		}
		else if (!Request.bCreated)
		{
			OutPlan.Positions.Add(Request.ClientId, Request.ReusedPosition);
		}
	}

	OutPlan.Inventory = MakeShared<FJsonObject>();
	OutPlan.Inventory->SetBoolField(TEXT("make_room"), bMakeRoom);
	TArray<TSharedPtr<FJsonValue>> Shifted;
	for (const FCortexPatchPlacementShift& Shift : OutPlan.Shifts)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("node_id"), Shift.NodeId);
		Entry->SetStringField(TEXT("node_guid"), Shift.NodeGuid.ToString());
		Entry->SetObjectField(TEXT("from"), MakePositionJson(Shift.From));
		Entry->SetObjectField(TEXT("to"), MakePositionJson(Shift.To));
		Shifted.Add(MakeShared<FJsonValueObject>(Entry));
	}
	OutPlan.Inventory->SetArrayField(TEXT("shifted_nodes"), Shifted);
	TArray<TSharedPtr<FJsonValue>> Unplaced;
	for (const FString& ClientId : OutPlan.UnplacedClientIds)
	{
		Unplaced.Add(MakeShared<FJsonValueString>(ClientId));
	}
	OutPlan.Inventory->SetArrayField(TEXT("unplaced_nodes"), Unplaced);
	return true;
}
