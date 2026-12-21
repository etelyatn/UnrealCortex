#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "NavigationSystemTypes.h"

class ANavigationData;
class UNavigationSystemV1;
class UWorld;

/** World a nav command runs against. Label is the resolved mode: "editor" or "pie". */
struct FCortexNavWorld
{
	UWorld* World = nullptr;
	FString Label;
};

/**
 * The navigation system, nav data and query filter a query runs against.
 * NavSys is null when the world has no navigation system; NavData is null when it has no nav data for the agent.
 * Neither is ever created by the resolver.
 */
struct FCortexNavTarget
{
	UWorld* World = nullptr;
	FString WorldLabel;
	UNavigationSystemV1* NavSys = nullptr;
	ANavigationData* NavData = nullptr;
	/** Requested agent name, else the resolved nav data's agent name, else empty. */
	FString AgentName;
	FSharedConstNavQueryFilter Filter;

	bool HasNavData() const { return NavSys != nullptr && NavData != nullptr; }
};

class FCortexNavTargetResolver
{
public:
	/** `world` param: "auto" (default; PIE when active, else editor), "editor" or "pie". */
	static bool ResolveWorld(const TSharedPtr<FJsonObject>& Params, FCortexNavWorld& OutWorld, FCortexCommandResult& OutError);

	/**
	 * Resolves navigation system, nav data (by agent name, else the default nav data without creating one) and the
	 * optional query filter class. Refuses unknown agents and unresolvable filters; a missing nav system or nav data is
	 * not an error (HasNavData() is false).
	 */
	static bool ResolveTarget(
		UWorld& World,
		const FString& WorldLabel,
		const TSharedPtr<FJsonObject>& Params,
		FCortexNavTarget& OutTarget,
		FCortexCommandResult& OutError);

	/** Dirty areas queued or a build in progress; unlike the static engine helper this is not masked by build locks. */
	static bool IsBuilding(UNavigationSystemV1& NavSys);
};
