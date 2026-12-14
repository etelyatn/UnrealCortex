#pragma once

#include "CoreMinimal.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"

class UEdGraph;

namespace CortexCO
{
	struct FExposedPin
	{
		UEdGraphPin* Pin = nullptr;
		FString Name;
		FString Address;
	};

	struct FResolvedPin
	{
		UEdGraphNode* Node = nullptr;
		UEdGraphPin* Pin = nullptr;
		FString ExposedName;
	};

	/** Deterministic exposed pin names for one node: duplicate PinNames get #k suffixes. */
	void BuildExposedPins(const UEdGraphNode* Node, TArray<FExposedPin>& OutPins);

	/** Find a pin by its exposed name (exact). Returns null and sets error code/message otherwise. */
	UEdGraphPin* FindPinByExposedName(
		UEdGraphNode* Node,
		const FString& ExposedName,
		FString& OutErrorCode,
		FString& OutError,
		TArray<FString>* OutAvailable = nullptr);

	/** Find a node by its UObject name (exact). */
	UEdGraphNode* FindNodeByName(
		UEdGraph* Graph,
		const FString& NodeName,
		FString& OutErrorCode,
		FString& OutError,
		TArray<FString>* OutCandidates = nullptr);

	/** Resolve Node.Pin[#k] (split at the first '.'). */
	bool ResolvePinAddress(
		UEdGraph* Graph,
		const FString& Address,
		FResolvedPin& OutResolved,
		FString& OutErrorCode,
		FString& OutError,
		TArray<FString>* OutAvailable = nullptr);

	/** Compute the exposed address of a pin on its owning node. */
	FString MakePinAddress(const UEdGraphNode* Node, const UEdGraphPin* Pin);

	/** Case-insensitive substring matches for error details (bounded). */
	TArray<FString> FindNodeNameCandidates(UEdGraph* Graph, const FString& Query);
}
