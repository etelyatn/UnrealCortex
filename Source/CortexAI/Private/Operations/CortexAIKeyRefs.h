#pragma once

#include "CoreMinimal.h"

class UBehaviorTree;
class UBlackboardData;
class UBlackboardKeyType;
struct FBlackboardEntry;

/** One blackboard key name held by a node: a key selector or a value-or-key struct. */
struct FCortexAIKeyRef
{
	/** Property path on the node, for example BlackboardKey or Request.Keys[1]. */
	FString Property;
	/** Top-level node property that holds the reference. */
	FName RootProperty;
	FName Key;
	const void* Value = nullptr;
	bool bSelector = false;
};

namespace CortexAI
{
	void CollectKeyRefs(const UObject* Node, TArray<FCortexAIKeyRef>& Out);

	/** Whether the holder of Ref accepts a key of this type. */
	bool IsKeyTypeAccepted(const FCortexAIKeyRef& Ref, UBlackboardKeyType* KeyType);

	/** Looks the name up in the blackboard and its parents. */
	const FBlackboardEntry* FindKey(const UBlackboardData* Blackboard, FName Name, bool* bOutInherited = nullptr);

	/**
	 * The blackboard with every blackboard deriving from it, plus every tree that uses one of them.
	 * Loaded objects and asset-registry referencers (through redirectors) are both considered.
	 */
	void CollectBlackboardFamily(UBlackboardData* Blackboard, TArray<UBlackboardData*>& OutBlackboards, TArray<UBehaviorTree*>& OutTrees);
}
