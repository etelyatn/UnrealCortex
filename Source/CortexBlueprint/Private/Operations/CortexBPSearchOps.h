#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class UBlueprint;

class FCortexBPSearchOps
{
public:
	/** Search a Blueprint for matching values across pins, nodes, class defaults, and widget tree. */
	static FCortexCommandResult Search(const TSharedPtr<FJsonObject>& Params);

private:
	struct FSearchMatch
	{
		FString Location;
		FString NodeId;
		FString GraphName;
		/** Set only for a match inside a nested graph; root-graph matches keep their existing shape. */
		FString GraphGuid;
		FString Property;
		FString Type;
		FString Value;
		FString TableId;
		FString Key;
	};

	/** Pin defaults (pins) and node names/titles (nodes) of the graph tree, in one tree walk. */
	static void SearchGraphContents(
		UBlueprint* Blueprint,
		const FString& Query,
		bool bCaseSensitive,
		int32 MaxResults,
		bool bSearchPins,
		bool bSearchNodes,
		TArray<FSearchMatch>& OutMatches,
		TArray<FString>& OutCutParentGuids);

	static void SearchClassDefaults(
		UBlueprint* Blueprint,
		const FString& Query,
		bool bCaseSensitive,
		int32 MaxResults,
		TArray<FSearchMatch>& OutMatches);

	static void SearchWidgetTree(
		UBlueprint* Blueprint,
		const FString& Query,
		bool bCaseSensitive,
		int32 MaxResults,
		TArray<FSearchMatch>& OutMatches);

	static bool MatchesQuery(const FString& Value, const FString& Query, bool bCaseSensitive);
};
