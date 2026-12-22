#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"

class UCustomizableObjectNode;
class UEdGraph;

namespace CortexCO
{
	/** One entry of the editor's node menu for a graph. Templates are only valid within the current command. */
	struct FMenuNodeType
	{
		/** Opaque id accepted by add_node node_type. */
		FString NodeType;
		FString ClassName;
		FString Title;
		FString Category;
		FString Tooltip;
		UCustomizableObjectNode* Template = nullptr;
	};

	/**
	 * Run the engine's own graph context menu (UEdGraphSchema::GetGraphContextActions, no source pin) and collect the
	 * node templates it offers. The Paste action and non-CustomizableObject templates (comments) are skipped.
	 * Identical duplicates are removed and ids are assigned deterministically.
	 */
	bool EnumerateMenuNodeTypes(
		UEdGraph* Graph,
		TArray<FMenuNodeType>& OutEntries,
		FString& OutErrorCode,
		FString& OutError);

	/**
	 * Run the lifecycle the editor performs before showing or adding a node (BeginConstruct,
	 * PostBackwardsCompatibleFixup, ReconstructNode) and report whether the template exposes valid, categorized pins.
	 */
	void ConstructNodeTemplate(UCustomizableObjectNode* Template, bool& bOutRequiresConfiguration, FString& OutReason);

	/** True for a concrete, non-deprecated node class that is compatible with the graph. */
	bool IsInstantiableNodeClass(const UClass* Class, UEdGraph* Graph);

	FCortexCommandResult ListNodeTypes(const TSharedPtr<FJsonObject>& Params);
}
