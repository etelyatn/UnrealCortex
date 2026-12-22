#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Operations/CortexDirtyPackageOps.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "NavMesh/RecastNavMesh.h"
#include "NavigationData.h"
#include "NavigationSystem.h"
#include "Operations/CortexNavInfoOps.h"
#include "Operations/CortexNavQueryOps.h"
#include "Tests/CortexNavFixture.h"
#include "Tests/CortexNavTestUtils.h"
#include "UObject/Package.h"

using namespace CortexNavTest;

namespace CortexNavInfoTests
{
	const FString Editor = TEXT("editor");

	TSharedPtr<FJsonObject> ObjectField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Value = nullptr;
		return Object.IsValid() && Object->TryGetObjectField(Field, Value) && Value != nullptr ? *Value : nullptr;
	}

	const TArray<TSharedPtr<FJsonValue>>* ArrayField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		const TArray<TSharedPtr<FJsonValue>>* Value = nullptr;
		return Object.IsValid() && Object->TryGetArrayField(Field, Value) ? Value : nullptr;
	}

	struct FNavSnapshot
	{
		int32 NavDataCount = 0;
		const ANavigationData* DefaultNavData = nullptr;
		bool bDirtyAreas = false;
		int32 PendingBounds = 0;
		int32 RemainingTasks = 0;
		int32 RunningTasks = 0;
		TArray<FIntVector> Tiles;
		bool bWorldPackageDirty = false;
		TArray<FString> DirtyPackages;
	};

	FNavSnapshot Snapshot(const FNavWorld& Fixture)
	{
		FNavSnapshot Snapshot;
		if (Fixture.NavSys != nullptr)
		{
			Snapshot.NavDataCount = Fixture.NavSys->NavDataSet.Num();
			Snapshot.DefaultNavData = Fixture.NavSys->GetDefaultNavDataInstance(FNavigationSystem::DontCreate);
			Snapshot.bDirtyAreas = Fixture.NavSys->HasDirtyAreasQueued();
			Snapshot.PendingBounds = Fixture.NavSys->PendingNavBoundsUpdates.Num();
			Snapshot.RemainingTasks = Fixture.NavSys->GetNumRemainingBuildTasks();
			Snapshot.RunningTasks = Fixture.NavSys->GetNumRunningBuildTasks();
		}
		Snapshot.Tiles = Fixture.PopulatedTileSet();
		Snapshot.bWorldPackageDirty = Fixture.World->GetPackage()->IsDirty();
		for (const FCortexDirtyPackageEntry& Entry : FCortexDirtyPackageOps::CollectDirtyPackages())
		{
			Snapshot.DirtyPackages.Add(Entry.PackageName);
		}
		return Snapshot;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNavGetInfoBuiltTest,
	"Cortex.Navigation.GetInfo.BuiltNavmesh",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNavGetInfoBuiltTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FNavWorld Fixture(FNavWorld::EMode::Built);
	if (!TestTrue(*Fixture.Error, Fixture.IsReady()))
	{
		return false;
	}

	const FCortexCommandResult Info = FCortexNavInfoOps::GetInfo(*Fixture.World, CortexNavInfoTests::Editor, CortexNavTest::Params());
	if (!TestTrue(TEXT("get_info succeeds"), Info.bSuccess))
	{
		return false;
	}
	TestEqual(TEXT("world"), StringField(Info.Data, TEXT("world")), FString(TEXT("editor")));
	TestTrue(TEXT("navigation system present"), BoolField(Info.Data, TEXT("navigation_system_present")));
	TestFalse(TEXT("not building"), BoolField(Info.Data, TEXT("is_building")));
	TestFalse(TEXT("not locked"), BoolField(Info.Data, TEXT("build_locked")));
	TestFalse(TEXT("not dirty"), BoolField(Info.Data, TEXT("needs_rebuild")));

	const FString AgentName = Fixture.NavData->GetConfig().Name.ToString();
	TestEqual(TEXT("default agent"), StringField(Info.Data, TEXT("default_agent")), AgentName);

	const TArray<TSharedPtr<FJsonValue>>* Agents = CortexNavInfoTests::ArrayField(Info.Data, TEXT("supported_agents"));
	if (TestNotNull(TEXT("supported_agents present"), Agents) && TestTrue(TEXT("at least one agent"), Agents->Num() >= 1))
	{
		const TSharedPtr<FJsonObject> Agent = (*Agents)[0]->AsObject();
		TestFalse(TEXT("agent name"), StringField(Agent, TEXT("name")).IsEmpty());
		TestTrue(TEXT("agent radius"), NumberField(Agent, TEXT("radius")) > 0.0);
		TestTrue(TEXT("agent height"), NumberField(Agent, TEXT("height")) > 0.0);
		TestTrue(TEXT("agent default extent"), ReadVec(Agent, TEXT("default_query_extent")).X > 0.0);
	}

	const TArray<TSharedPtr<FJsonValue>>* NavData = CortexNavInfoTests::ArrayField(Info.Data, TEXT("nav_data"));
	if (TestNotNull(TEXT("nav_data present"), NavData) && TestEqual(TEXT("one nav data"), NavData->Num(), 1))
	{
		const TSharedPtr<FJsonObject> Entry = (*NavData)[0]->AsObject();
		TestTrue(TEXT("nav data class"), StringField(Entry, TEXT("class")).Contains(TEXT("RecastNavMesh")));
		TestEqual(TEXT("nav data agent"), StringField(Entry, TEXT("agent")), AgentName);
		TestTrue(TEXT("nav data is default"), BoolField(Entry, TEXT("is_default")));
		TestFalse(TEXT("editor world nav data is not PIE"), BoolField(Entry, TEXT("is_pie")));
		TestEqual(TEXT("populated tile count"), static_cast<int32>(NumberField(Entry, TEXT("tile_count"))), Fixture.CountPopulatedTiles());
		TestTrue(TEXT("tile count is positive"), NumberField(Entry, TEXT("tile_count")) > 0.0);
		const TSharedPtr<FJsonObject> Bounds = CortexNavInfoTests::ObjectField(Entry, TEXT("bounds"));
		if (TestNotNull(TEXT("nav data bounds"), Bounds.Get()))
		{
			const FVector Min = ReadVec(Bounds, TEXT("min"));
			const FVector Max = ReadVec(Bounds, TEXT("max"));
			TestTrue(TEXT("navmesh bounds cover the floor in X"), Min.X <= -1900.0 && Max.X >= 1900.0);
			TestTrue(TEXT("navmesh bounds cover the floor in Y"), Min.Y <= -1900.0 && Max.Y >= 1900.0);
		}
	}

	TestEqual(TEXT("volume count"), static_cast<int32>(NumberField(Info.Data, TEXT("bounds_volume_count"))), 1);
	TestFalse(TEXT("volumes not truncated"), BoolField(Info.Data, TEXT("bounds_volumes_truncated")));
	const TArray<TSharedPtr<FJsonValue>>* Volumes = CortexNavInfoTests::ArrayField(Info.Data, TEXT("bounds_volumes"));
	if (TestNotNull(TEXT("bounds_volumes present"), Volumes) && TestEqual(TEXT("one volume"), Volumes->Num(), 1))
	{
		const TSharedPtr<FJsonObject> Volume = (*Volumes)[0]->AsObject();
		TestFalse(TEXT("volume actor name"), StringField(Volume, TEXT("actor")).IsEmpty());
		const TSharedPtr<FJsonObject> Bounds = CortexNavInfoTests::ObjectField(Volume, TEXT("bounds"));
		if (TestNotNull(TEXT("volume bounds"), Bounds.Get()))
		{
			const FVector Min = ReadVec(Bounds, TEXT("min"));
			const FVector Max = ReadVec(Bounds, TEXT("max"));
			TestTrue(TEXT("volume spans the fixture floor"), Min.X <= -2000.0 && Max.X >= 2000.0 && Min.Y <= -2000.0 && Max.Y >= 2000.0);
		}
		const TArray<TSharedPtr<FJsonValue>>* VolumeAgents = CortexNavInfoTests::ArrayField(Volume, TEXT("supported_agents"));
		if (TestNotNull(TEXT("volume supported_agents"), VolumeAgents))
		{
			TestEqual(TEXT("volume supports the agent"), VolumeAgents->Num() >= 1 ? (*VolumeAgents)[0]->AsString() : FString(), AgentName);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNavGetInfoMissingTest,
	"Cortex.Navigation.GetInfo.MissingNavigation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNavGetInfoMissingTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	{
		FNavWorld Fixture(FNavWorld::EMode::NoNavSystem);
		if (!TestTrue(*Fixture.Error, Fixture.IsReady()))
		{
			return false;
		}
		const FCortexCommandResult Info = FCortexNavInfoOps::GetInfo(*Fixture.World, CortexNavInfoTests::Editor, nullptr);
		if (TestTrue(TEXT("no nav system: succeeds"), Info.bSuccess))
		{
			TestFalse(TEXT("no nav system: not present"), BoolField(Info.Data, TEXT("navigation_system_present")));
			TestFalse(TEXT("no nav system: not building"), BoolField(Info.Data, TEXT("is_building")));
			const TArray<TSharedPtr<FJsonValue>>* NavData = CortexNavInfoTests::ArrayField(Info.Data, TEXT("nav_data"));
			if (TestNotNull(TEXT("no nav system: nav_data array"), NavData))
			{
				TestEqual(TEXT("no nav system: no nav data"), NavData->Num(), 0);
			}
			const TArray<TSharedPtr<FJsonValue>>* Agents = CortexNavInfoTests::ArrayField(Info.Data, TEXT("supported_agents"));
			if (TestNotNull(TEXT("no nav system: agents array"), Agents))
			{
				TestEqual(TEXT("no nav system: no agents"), Agents->Num(), 0);
			}
		}
	}
	{
		FNavWorld Fixture(FNavWorld::EMode::NavSystemOnly);
		if (!TestTrue(*Fixture.Error, Fixture.IsReady()))
		{
			return false;
		}
		const FCortexCommandResult Info = FCortexNavInfoOps::GetInfo(*Fixture.World, CortexNavInfoTests::Editor, nullptr);
		if (TestTrue(TEXT("nav system only: succeeds"), Info.bSuccess))
		{
			TestTrue(TEXT("nav system only: present"), BoolField(Info.Data, TEXT("navigation_system_present")));
			const TArray<TSharedPtr<FJsonValue>>* NavData = CortexNavInfoTests::ArrayField(Info.Data, TEXT("nav_data"));
			if (TestNotNull(TEXT("nav system only: nav_data array"), NavData))
			{
				TestEqual(TEXT("nav system only: no nav data"), NavData->Num(), 0);
			}
			TestEqual(TEXT("nav system only: no volumes"), static_cast<int32>(NumberField(Info.Data, TEXT("bounds_volume_count"))), 0);
			TestEqual(TEXT("nav system only: no nav data was created"), Fixture.NavSys->NavDataSet.Num(), 0);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNavReadOnlyTest,
	"Cortex.Navigation.ReadOnly.NoMutation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNavReadOnlyTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	for (const FNavWorld::EMode Mode : { FNavWorld::EMode::Built, FNavWorld::EMode::NavSystemOnly })
	{
		FNavWorld Fixture(Mode);
		if (!TestTrue(*Fixture.Error, Fixture.IsReady()))
		{
			return false;
		}
		const TCHAR* Label = Mode == FNavWorld::EMode::Built ? TEXT("built") : TEXT("nav system only");
		const bool bBuilt = Mode == FNavWorld::EMode::Built;

		// Spawning the fixture dirtied its package; the commands must not dirty anything further.
		Fixture.World->GetPackage()->ClearDirtyFlag();
		const CortexNavInfoTests::FNavSnapshot Before = CortexNavInfoTests::Snapshot(Fixture);
		TestFalse(FString::Printf(TEXT("%s: baseline world package is clean"), Label), Before.bWorldPackageDirty);

		// Every command must actually succeed (an error would make the no-mutation comparison vacuous) and answer
		// positively on the built navmesh.
		TestTrue(FString::Printf(TEXT("%s: get_info succeeds"), Label), FCortexNavInfoOps::GetInfo(*Fixture.World, CortexNavInfoTests::Editor, nullptr).bSuccess);
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			TSharedPtr<FJsonObject> Project = CortexNavTest::Params();
			Project->SetField(TEXT("point"), Vec(-1000.0, 500.0, 40.0));
			if (Pass == 1)
			{
				Project->SetStringField(TEXT("query_filter"), TEXT("NavigationQueryFilter"));
			}
			const FCortexCommandResult Projected = FCortexNavQueryOps::ProjectPoint(*Fixture.World, CortexNavInfoTests::Editor, Project);
			TestTrue(FString::Printf(TEXT("%s: project succeeds"), Label), Projected.bSuccess);
			TestEqual(FString::Printf(TEXT("%s: project valid"), Label), BoolField(Projected.Data, TEXT("valid")), bBuilt);

			TSharedPtr<FJsonObject> Path = CortexNavTest::Params();
			Path->SetField(TEXT("start"), Vec(-1000.0, 0.0, 10.0));
			Path->SetField(TEXT("end"), Vec(1000.0, 0.0, 10.0));
			const FCortexCommandResult Routed = FCortexNavQueryOps::FindPath(*Fixture.World, CortexNavInfoTests::Editor, Path);
			TestTrue(FString::Printf(TEXT("%s: path succeeds"), Label), Routed.bSuccess);
			TestEqual(FString::Printf(TEXT("%s: path reachable"), Label), BoolField(Routed.Data, TEXT("reachable")), bBuilt);

			TSharedPtr<FJsonObject> Random = CortexNavTest::Params();
			Random->SetField(TEXT("origin"), Vec(-1000.0, 500.0, 10.0));
			Random->SetNumberField(TEXT("radius"), 500.0);
			const FCortexCommandResult Sampled = FCortexNavQueryOps::RandomPoint(*Fixture.World, CortexNavInfoTests::Editor, Random);
			TestTrue(FString::Printf(TEXT("%s: random succeeds"), Label), Sampled.bSuccess);

			TSharedPtr<FJsonObject> Reach = CortexNavTest::Params();
			Reach->SetField(TEXT("from"), Vec(-1000.0, 0.0, 10.0));
			Reach->SetField(TEXT("to"), Vec(1500.0, -1500.0, 1010.0));
			TestTrue(FString::Printf(TEXT("%s: reachable succeeds"), Label), FCortexNavQueryOps::TestReachable(*Fixture.World, CortexNavInfoTests::Editor, Reach).bSuccess);
		}

		const CortexNavInfoTests::FNavSnapshot After = CortexNavInfoTests::Snapshot(Fixture);
		TestEqual(FString::Printf(TEXT("%s: nav data count"), Label), After.NavDataCount, Before.NavDataCount);
		TestTrue(FString::Printf(TEXT("%s: default nav data pointer"), Label), After.DefaultNavData == Before.DefaultNavData);
		TestEqual(FString::Printf(TEXT("%s: dirty areas queued"), Label), After.bDirtyAreas, Before.bDirtyAreas);
		TestEqual(FString::Printf(TEXT("%s: pending bounds updates"), Label), After.PendingBounds, Before.PendingBounds);
		TestEqual(FString::Printf(TEXT("%s: remaining build tasks"), Label), After.RemainingTasks, Before.RemainingTasks);
		TestEqual(FString::Printf(TEXT("%s: running build tasks"), Label), After.RunningTasks, Before.RunningTasks);
		TestTrue(FString::Printf(TEXT("%s: populated tile set unchanged"), Label), After.Tiles == Before.Tiles);
		TestFalse(FString::Printf(TEXT("%s: world package stays clean"), Label), After.bWorldPackageDirty);
		TestTrue(FString::Printf(TEXT("%s: dirty package set unchanged"), Label), After.DirtyPackages == Before.DirtyPackages);
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
