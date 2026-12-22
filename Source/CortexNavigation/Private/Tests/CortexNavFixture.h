#pragma once

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS

class ANavigationData;
class ANavMeshBoundsVolume;
class UNavigationSystemV1;
class UWorld;

namespace CortexNavTest
{
	/**
	 * Transient editor-type world for navigation tests. Geometry (cm), all tops at the listed Z:
	 *  - Floor: x/y in [-2000, 2000], top z = 0
	 *  - Wall: x in [-50, 50], y in [-1500, 1500], z in [0, 500] (splits the floor; gaps at |y| > 1500)
	 *  - Island: x/y in [1250, 1750] x [-1750, -1250], top z = 1000, disconnected from the floor
	 * The nav bounds volume covers x/y in [-2200, 2200], z in [-300, 1300].
	 * Build(true) adds the volume and synchronously builds a Recast navmesh (the tests build; the commands never do).
	 */
	class FNavWorld
	{
	public:
		enum class EMode
		{
			/** No navigation system at all (world created with CreateNavigation(false)). */
			NoNavSystem,
			/** Editor-mode navigation system, no nav bounds volume and therefore no nav data. */
			NavSystemOnly,
			/** Floor, wall, island, volume, and a built navmesh. */
			Built,
		};

		explicit FNavWorld(EMode InMode);
		~FNavWorld();

		FNavWorld(const FNavWorld&) = delete;
		FNavWorld& operator=(const FNavWorld&) = delete;

		/** True when the fixture reached its mode; Error explains a fixture (not product) failure. */
		bool IsReady() const { return Error.IsEmpty(); }

		UWorld* World = nullptr;
		UNavigationSystemV1* NavSys = nullptr;
		ANavigationData* NavData = nullptr;
		ANavMeshBoundsVolume* Volume = nullptr;
		FString Error;

		/** Sorted (x, y, layer) of every populated tile; used by the no-mutation assertions. */
		TArray<FIntVector> PopulatedTileSet() const;
		int32 CountPopulatedTiles() const { return PopulatedTileSet().Num(); }

	private:
		void Create(EMode Mode);
		void SpawnCube(const FVector& Center, const FVector& Scale);
		void Destroy();
	};
}

#endif // WITH_DEV_AUTOMATION_TESTS
