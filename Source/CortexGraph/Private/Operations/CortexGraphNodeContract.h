#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

class UBlueprint;
class UEdGraph;
class UEdGraphNode;

struct FCortexNodeConstructionParam
{
	FString Name;
	FString Type;
	bool bRequired = false;
	FString Description;
};

struct FCortexNodePinPreview
{
	FString Name;
	FString Direction;
	FString Type;
};

struct FCortexNodeConstructionContract
{
	FString NodeClass;
	FString ResolvedClass;
	bool bSupported = false;
	TArray<FCortexNodeConstructionParam> RequiredParams;
	TArray<FCortexNodeConstructionParam> OptionalParams;
	TArray<FString> Selectors;
	TArray<FCortexNodePinPreview> ExpectedPins;
	bool bPinsAllocated = false;
	FString Prerequisites;
	FString NonRetryableErrors;

	TSharedRef<FJsonObject> ToJson() const;
};

class FCortexGraphNodeContract
{
public:
	static bool ResolveFamily(
		const FString& NodeClassOrAlias,
		FName& OutFamilyName,
		UClass*& OutNodeClass);
	static FCortexNodeConstructionContract Describe(const FString& NodeClassName);
	/** The class of the designer widget that fills a name, in this Widget Blueprint or the tree it inherits. */
	static UClass* FindDesignerWidgetClass(const UBlueprint* Blueprint, FName WidgetName);
	static bool Validate(
		const FString& NodeClassName,
		UBlueprint* Blueprint,
		const TSharedPtr<FJsonObject>& NodeParams,
		FCortexCommandResult& OutError);
	/**
	 * Node class that actually gets constructed for a resolved family class and construction params:
	 * a `CallFunction` with `call_kind: interface_message` is built as `UK2Node_Message`, every other
	 * request keeps the family class.
	 */
	static UClass* ResolveConstructionClass(
		UClass* FamilyClass,
		const TSharedPtr<FJsonObject>& NodeParams);
	static bool ApplyNodeConstructionParams(
		UEdGraph* Graph,
		UEdGraphNode* NewNode,
		UBlueprint* Blueprint,
		const TSharedPtr<FJsonObject>& NodeParams,
		FString& OutError);
	/**
	 * Refuses a second component-bound event for the same component property and delegate, the
	 * engine's own duplicate rule (`FindBoundEventForComponent`, used by the UMG details route and
	 * `UK2Node_ComponentBoundEvent::CanPasteHere`). Requests without both names are left to
	 * `Validate`; this helper never mutates.
	 */
	static bool RejectDuplicateComponentBoundEvent(
		UBlueprint* Blueprint,
		const TSharedPtr<FJsonObject>& NodeParams,
		FCortexCommandResult& OutError);
	static UEdGraph* ResolveMacroGraph(
		UBlueprint* Blueprint,
		const FString& MacroPath);
	/**
	 * Extracts the canonical family and construction params of a live, allowlisted authorable node.
	 * Returns false (with OutReason) for excluded/opaque classes or nodes whose identity cannot be
	 * expressed; callers then emit an opaque line instead of a node line.
	 */
	static bool DescribeLiveNode(
		UBlueprint* Blueprint,
		UEdGraphNode* LiveNode,
		FString& OutFamily,
		TSharedPtr<FJsonObject>& OutParams,
		FString& OutReason);
};
