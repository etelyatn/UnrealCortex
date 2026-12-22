#pragma once

#include "CoreMinimal.h"
#include "CortexSTTypes.h"
#include "CortexTypes.h"

struct FStateTreeTransition;

class FCortexSTTransitionOps
{
public:
	/** Resolves Params' transition_id (optionally narrowed by state_id/state_path), the selector every transition-addressing command shares. */
	static bool FindTransition(
		const FCortexSTAssetContext& Context,
		const TSharedPtr<FJsonObject>& Params,
		FStateTreeTransition*& OutTransition,
		FCortexSTStateRef& OutSourceState,
		FString& OutTransitionId,
		FCortexCommandResult& OutError);
	static FCortexCommandResult AddTransition(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult RemoveTransition(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult SetTransitionProperties(const TSharedPtr<FJsonObject>& Params);
};
