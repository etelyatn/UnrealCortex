#include "CortexGraphExecCascade.h"

#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "K2Node_Knot.h"

void FCortexGraphExecCascade::GatherOwnedChain(
	const TArray<UEdGraphNode*>& Seeds,
	TSet<UEdGraphNode*>& InOutRemovalSet,
	const TSet<UEdGraphNode*>& BlockedNodes)
{
	TArray<UEdGraphNode*> Queue;
	TSet<UEdGraphNode*> Queued;
	const auto Enqueue = [&Queue, &Queued](UEdGraphNode* Node)
	{
		if (Node != nullptr && !Queued.Contains(Node))
		{
			Queued.Add(Node);
			Queue.Add(Node);
		}
	};

	for (UEdGraphNode* Seed : Seeds)
	{
		if (Seed == nullptr || BlockedNodes.Contains(Seed))
		{
			continue;
		}
		InOutRemovalSet.Add(Seed);
		Enqueue(Seed);
	}

	int32 QueueIndex = 0;
	while (QueueIndex < Queue.Num())
	{
		UEdGraphNode* Current = Queue[QueueIndex++];
		if (Current == nullptr)
		{
			continue;
		}
		const bool bCurrentIsKnot = Cast<UK2Node_Knot>(Current) != nullptr;
		for (UEdGraphPin* Pin : Current->Pins)
		{
			if (Pin == nullptr || Pin->Direction != EGPD_Output)
			{
				continue;
			}
			const bool bPinIsExec = Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec;
			const bool bCurrentIsWildcardKnot = bCurrentIsKnot
				&& Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Wildcard;
			if (!bPinIsExec && !bCurrentIsWildcardKnot)
			{
				continue;
			}
			for (UEdGraphPin* LinkedPin : Pin->LinkedTo)
			{
				if (LinkedPin == nullptr)
				{
					continue;
				}
				UEdGraphNode* LinkedNode = LinkedPin->GetOwningNode();
				if (LinkedNode == nullptr || BlockedNodes.Contains(LinkedNode) || InOutRemovalSet.Contains(LinkedNode))
				{
					continue;
				}
				if (bCurrentIsKnot && !bPinIsExec)
				{
					// A wildcard reroute may still be settling onto an exec wire; a typed data reroute is not an
					// execution chain, so it is not expanded and the walk stops there.
					const bool bDestinationExecOrWildcardKnot =
						LinkedPin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec
						|| (Cast<UK2Node_Knot>(LinkedNode) != nullptr
							&& LinkedPin->PinType.PinCategory == UEdGraphSchema_K2::PC_Wildcard);
					if (!bDestinationExecOrWildcardKnot)
					{
						continue;
					}
				}
				bool bHasExternalExecInput = false;
				for (UEdGraphPin* NodePin : LinkedNode->Pins)
				{
					if (NodePin == nullptr || NodePin->Direction != EGPD_Input)
					{
						continue;
					}
					const bool bNodePinIsExec = NodePin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec;
					const bool bLinkedIsKnot = Cast<UK2Node_Knot>(LinkedNode) != nullptr;
					if (!bNodePinIsExec && !bLinkedIsKnot)
					{
						continue;
					}
					for (UEdGraphPin* IncomingPin : NodePin->LinkedTo)
					{
						if (IncomingPin == nullptr)
						{
							continue;
						}
						UEdGraphNode* IncomingNode = IncomingPin->GetOwningNode();
						if (IncomingNode != nullptr && !InOutRemovalSet.Contains(IncomingNode))
						{
							bHasExternalExecInput = true;
							break;
						}
					}
					if (bHasExternalExecInput)
					{
						break;
					}
				}
				if (!bHasExternalExecInput)
				{
					InOutRemovalSet.Add(LinkedNode);
					Enqueue(LinkedNode);
				}
			}
		}
	}
}
