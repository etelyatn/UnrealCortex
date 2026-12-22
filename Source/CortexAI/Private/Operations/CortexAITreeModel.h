#pragma once

#include "CoreMinimal.h"
#include "BehaviorTree/BehaviorTreeTypes.h"
#include "Operations/CortexAIKeyRefs.h"

class FJsonObject;
class UBehaviorTree;
class UBehaviorTreeGraphNode;
class UBlackboardData;
class UBTCompositeNode;
class UBTNode;

enum class ECortexAINodeKind : uint8
{
	Composite,
	Task,
	Decorator,
	Service,
	CompositeDecorator
};

/** One node of a tree as read from its editor graph, or from the runtime tree when it has no graph. */
struct FCortexAINode
{
	UBehaviorTreeGraphNode* GraphNode = nullptr;
	/** Null when the node class is missing. */
	UBTNode* Instance = nullptr;
	ECortexAINodeKind Kind = ECortexAINodeKind::Task;
	bool bInjected = false;
	FString Id;
	/** For a composite decorator these are its inner decorators. */
	TArray<FCortexAINode> Decorators;
	/** Composite decorator only: the inner instances its logic graph links, which is what gets compiled. */
	TArray<UBTNode*> Linked;
	TArray<FCortexAINode> Services;
	/** Execution order. */
	TArray<FCortexAINode> Children;
};

struct FCortexAITreeView
{
	bool bHasGraph = false;
	bool bHasRoot = false;
	FCortexAINode Root;
	/** Graph nodes not reachable from the root. */
	TArray<FCortexAINode> Unconnected;
};

/** A key reference together with the node that holds it. */
struct FCortexAITreeRef
{
	FString NodeId;
	UBTNode* Node = nullptr;
	FCortexAIKeyRef Ref;
};

namespace CortexAI
{
	const TCHAR* KindName(ECortexAINodeKind Kind);
	FString NodeId(const UBehaviorTreeGraphNode* Node);
	/** Instances held by a decorator or service graph node; a composite decorator holds several. */
	TArray<UBTNode*> SubNodeInstances(const UBehaviorTreeGraphNode* Node);
	/** Only those the engine compiles and clamps: a composite decorator skips unlinked ones. */
	TArray<UBTNode*> CompiledSubNodeInstances(const UBehaviorTreeGraphNode* Node);
	FCortexAITreeView BuildTreeView(UBehaviorTree* Tree);
	/** Every node of the view, including unconnected ones; inner decorators of composite decorators included. */
	void ForEachNode(const FCortexAITreeView& View, TFunctionRef<void(const FCortexAINode&)> Visit);
	int32 CountNodes(const FCortexAINode& Node);
	/** bChildren false stops at the node itself with its decorators and services. */
	TSharedRef<FJsonObject> NodeToJson(const FCortexAINode& Node, bool bProperties = true, bool bChildren = true);
	/** Key references of all non-injected nodes; injected ones belong to the subtree asset. */
	void CollectTreeRefs(const FCortexAITreeView& View, TArray<FCortexAITreeRef>& Out);
	/** Empty when the reference is None or names an accepted key of Blackboard, otherwise what is wrong with it. */
	FString DescribeBrokenRef(const FCortexAIKeyRef& Ref, const UBlackboardData* Blackboard);
	TSharedRef<FJsonObject> RefToJson(const UBehaviorTree* Tree, const FCortexAITreeRef& Ref);
	bool IsRuntimeInSync(const UBehaviorTree* Tree, const FCortexAITreeView& View);
	/** The abort mode the engine keeps for a decorator under this composite (null: no parent). */
	EBTFlowAbortMode::Type ClampAbortMode(EBTFlowAbortMode::Type Mode, const UBTCompositeNode* Parent);
}
