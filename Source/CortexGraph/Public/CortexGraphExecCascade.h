#pragma once

#include "CoreMinimal.h"

class UEdGraphNode;

/**
 * Collects the execution chain exclusively owned by a set of graph entry nodes.
 *
 * The walk follows exec outputs and unresolved (wildcard) reroute knots. A downstream node is admitted only when every
 * exec input that reaches it comes from inside the removal set; a node driven from outside stays. Blocked nodes (graph
 * terminators, nodes the editor refuses to delete) are never admitted and stop the walk. A typed data reroute is not
 * an execution wire and stops the walk; pure data nodes are not followed: this is the exec chain, not the whole island.
 */
class CORTEXGRAPH_API FCortexGraphExecCascade
{
public:
	/**
	 * Adds the seeds and every exclusively owned downstream exec node to InOutRemovalSet. Every seed is traversed even
	 * when InOutRemovalSet already contains it (a caller that pre-seeded explicit nodes must still pass them as seeds).
	 * Seeds or neighbours in BlockedNodes are skipped.
	 */
	static void GatherOwnedChain(
		const TArray<UEdGraphNode*>& Seeds,
		TSet<UEdGraphNode*>& InOutRemovalSet,
		const TSet<UEdGraphNode*>& BlockedNodes);
};
