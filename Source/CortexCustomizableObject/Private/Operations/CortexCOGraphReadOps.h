#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

class UCustomizableObject;
class UEdGraph;
class UEdGraphNode;
class UEdGraphPin;

namespace CortexCO
{
	FCortexCommandResult GetGraph(const TSharedPtr<FJsonObject>& Params);

	/** Whole-graph fingerprint (package + canonical graph content CRC). */
	TSharedPtr<FJsonObject> BuildGraphFingerprint(UCustomizableObject* Object);

	/** Verify expected_fingerprint param against the current graph fingerprint. */
	bool VerifyGraphFingerprint(
		UCustomizableObject* Object,
		const TSharedPtr<FJsonObject>& Params,
		TSharedPtr<FJsonObject>& OutCurrentFingerprint,
		FString& OutErrorCode,
		FString& OutError,
		TSharedPtr<FJsonObject>& OutDetails);

	/** Node JSON shared by get_graph and add_node. */
	TSharedPtr<FJsonObject> BuildNodeJson(
		UEdGraph* Graph,
		UEdGraphNode* Node,
		bool bIncludeProperties,
		bool bIncludePins,
		int32 PinOffset,
		int32 PinLimit);

	bool IsObjectGroupNode(const UEdGraphNode* Node);
	bool IsParameterNode(const UEdGraphNode* Node);
	FString GetNodeEditableName(const UEdGraphNode* Node);
	UEdGraphPin* FindRawPinByName(UEdGraphNode* Node, const FName& PinName);
}
