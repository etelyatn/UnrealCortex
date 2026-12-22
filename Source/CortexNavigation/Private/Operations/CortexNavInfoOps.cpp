#include "Operations/CortexNavInfoOps.h"

#include "CortexCommandRouter.h"
#include "Dom/JsonValue.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "NavMesh/NavMeshBoundsVolume.h"
#include "NavMesh/RecastNavMesh.h"
#include "NavigationData.h"
#include "NavigationSystem.h"
#include "Operations/CortexNavParams.h"
#include "Operations/CortexNavTarget.h"

namespace
{
	/**
	 * Populated tiles only. ARecastNavMesh::GetNavMeshTilesCount() is the tile-pool capacity and GetNumActiveTiles() needs a
	 * generator (absent for static PIE navmesh), so neither says whether the navmesh actually covers an area.
	 */
	int32 CountPopulatedTiles(const ARecastNavMesh& NavMesh)
	{
		TArray<FNavTileRef> Refs;
		NavMesh.GetAllNavMeshTiles(Refs);
		int32 Count = 0;
		for (const FNavTileRef& Ref : Refs)
		{
			int32 X = 0;
			int32 Y = 0;
			int32 Layer = 0;
			if (NavMesh.GetNavMeshTileXY(Ref, X, Y, Layer))
			{
				++Count;
			}
		}
		return Count;
	}

	TSharedRef<FJsonValue> AgentJson(const FNavDataConfig& Config)
	{
		TSharedRef<FJsonObject> Agent = MakeShared<FJsonObject>();
		Agent->SetStringField(TEXT("name"), Config.Name.ToString());
		Agent->SetNumberField(TEXT("radius"), CortexNavParams::Round3(Config.AgentRadius));
		Agent->SetNumberField(TEXT("height"), CortexNavParams::Round3(Config.AgentHeight));
		Agent->SetNumberField(TEXT("step_height"), CortexNavParams::Round3(Config.AgentStepHeight));
		Agent->SetBoolField(TEXT("can_fly"), Config.bCanFly);
		CortexNavParams::SetVector(Agent, TEXT("default_query_extent"), Config.DefaultQueryExtent);
		const TSubclassOf<ANavigationData> NavDataClass = Config.GetNavDataClass<ANavigationData>();
		Agent->SetStringField(TEXT("nav_data_class"), NavDataClass != nullptr ? NavDataClass->GetPathName() : FString());
		return MakeShared<FJsonValueObject>(Agent);
	}

	TSharedRef<FJsonValue> NavDataJson(const ANavigationData& NavData, bool bIsDefault)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), NavData.GetName());
		Entry->SetStringField(TEXT("class"), NavData.GetClass()->GetPathName());
		Entry->SetStringField(TEXT("agent"), NavData.GetConfig().Name.ToString());
		Entry->SetBoolField(TEXT("is_default"), bIsDefault);
		const UWorld* NavWorld = NavData.GetWorld();
		Entry->SetBoolField(TEXT("is_pie"), NavWorld != nullptr && NavWorld->IsPlayInEditor());

		const FBox Bounds = NavData.GetBounds();
		if (Bounds.IsValid)
		{
			Entry->SetObjectField(TEXT("bounds"), CortexNavParams::BoundsObject(Bounds));
		}
		else
		{
			Entry->SetField(TEXT("bounds"), MakeShared<FJsonValueNull>());
		}

		if (const ARecastNavMesh* Recast = Cast<ARecastNavMesh>(&NavData))
		{
			Entry->SetNumberField(TEXT("tile_count"), CountPopulatedTiles(*Recast));
		}
		return MakeShared<FJsonValueObject>(Entry);
	}

	TSharedRef<FJsonValue> VolumeJson(const ANavMeshBoundsVolume& Volume, const UNavigationSystemV1* NavSys)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("actor"), Volume.GetName());
		Entry->SetStringField(TEXT("label"), Volume.GetActorLabel());
		Entry->SetObjectField(TEXT("bounds"), CortexNavParams::BoundsObject(Volume.GetComponentsBoundingBox(true)));

		TArray<TSharedPtr<FJsonValue>> AgentNames;
		if (NavSys != nullptr)
		{
			int32 Index = 0;
			for (const FNavDataConfig& Config : NavSys->GetSupportedAgents())
			{
				if (Config.IsValid() && Volume.SupportedAgents.Contains(Index))
				{
					AgentNames.Add(MakeShared<FJsonValueString>(Config.Name.ToString()));
				}
				++Index;
			}
		}
		Entry->SetArrayField(TEXT("supported_agents"), AgentNames);
		return MakeShared<FJsonValueObject>(Entry);
	}
}

FCortexCommandResult FCortexNavInfoOps::GetInfo(UWorld& World, const FString& WorldLabel, const TSharedPtr<FJsonObject>& Params)
{
	(void)Params;
	UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(&World);

	TSharedPtr<FJsonObject> Reply = MakeShared<FJsonObject>();
	Reply->SetStringField(TEXT("world"), WorldLabel);
	Reply->SetBoolField(TEXT("navigation_system_present"), NavSys != nullptr);
	Reply->SetBoolField(TEXT("is_building"), NavSys != nullptr && FCortexNavTargetResolver::IsBuilding(*NavSys));
	Reply->SetBoolField(TEXT("build_locked"), NavSys != nullptr && NavSys->IsNavigationBuildingLocked());
	Reply->SetBoolField(TEXT("needs_rebuild"), NavSys != nullptr && NavSys->IsNavigationDirty());

	TArray<TSharedPtr<FJsonValue>> Agents;
	TArray<TSharedPtr<FJsonValue>> NavDataEntries;
	const ANavigationData* DefaultNavData = nullptr;
	if (NavSys != nullptr)
	{
		for (const FNavDataConfig& Config : NavSys->GetSupportedAgents())
		{
			if (Config.IsValid())
			{
				Agents.Add(AgentJson(Config));
			}
		}
		DefaultNavData = NavSys->GetDefaultNavDataInstance(FNavigationSystem::DontCreate);
		for (const ANavigationData* NavData : NavSys->NavDataSet)
		{
			if (IsValid(NavData))
			{
				NavDataEntries.Add(NavDataJson(*NavData, NavData == DefaultNavData));
			}
		}
	}
	if (DefaultNavData != nullptr)
	{
		Reply->SetStringField(TEXT("default_agent"), DefaultNavData->GetConfig().Name.ToString());
	}
	else
	{
		Reply->SetField(TEXT("default_agent"), MakeShared<FJsonValueNull>());
	}
	Reply->SetArrayField(TEXT("supported_agents"), Agents);
	Reply->SetArrayField(TEXT("nav_data"), NavDataEntries);

	TArray<TSharedPtr<FJsonValue>> Volumes;
	int32 VolumeCount = 0;
	for (TActorIterator<ANavMeshBoundsVolume> It(&World); It; ++It)
	{
		++VolumeCount;
		if (Volumes.Num() < CortexNavParams::MaxBoundsVolumes)
		{
			Volumes.Add(VolumeJson(**It, NavSys));
		}
	}
	Reply->SetArrayField(TEXT("bounds_volumes"), Volumes);
	Reply->SetNumberField(TEXT("bounds_volume_count"), VolumeCount);
	Reply->SetBoolField(TEXT("bounds_volumes_truncated"), VolumeCount > Volumes.Num());
	return FCortexCommandRouter::Success(Reply);
}
