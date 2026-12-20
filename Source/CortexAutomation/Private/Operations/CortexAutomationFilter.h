#pragma once

#include "CoreMinimal.h"
#include "CortexAutomationTypes.h"

namespace CortexAutomation
{
	/** Mirrors FAutomatedTestFilterBase::PassesFilter (case-insensitive FString defaults). */
	struct FNameFilterBase
	{
		FString Contains;
		bool bMatchFromStart = false;
		bool bMatchFromEnd = false;

		bool Passes(const FString& FullPath) const;
	};

	/** Mirrors FAutomatedTestFilter: base match plus Exclude predicates. */
	struct FNameFilter : public FNameFilterBase
	{
		TArray<FNameFilterBase> Exclude;

		bool Passes(const FString& FullPath) const;
	};

	struct FFilterSpec
	{
		TArray<FNameFilter> Include;
		TArray<FNameFilter> Exclude;
	};

	/** Parse engine commandline-style filter expressions into OR-ed predicates. */
	bool ParseFilterArray(
		const TArray<FString>& Expressions,
		FFilterSpec& OutSpec,
		FString& OutError);

	/** Parse one non-empty expression list (filters or exclude) into group-aware predicates. */
	bool ParseFilterList(
		const TArray<FString>& Expressions,
		TArray<FNameFilter>& OutFilters,
		FString& OutError);

	/** True when the test passes any Include filter and no Exclude filter. */
	bool FilterSpecMatches(const FFilterSpec& Spec, const FString& FullPath);

	/** Canonical active flag names (contexts, features, priority, filter tier, AutoRTFM, Disabled). */
	TArray<FString> FlagsToStrings(EAutomationTestFlags Flags);
}
