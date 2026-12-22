#include "Tests/CortexNavFixture.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ActorFactories/ActorFactory.h"
#include "Builders/CubeBuilder.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "Misc/PackageName.h"
#include "NavMesh/NavMeshBoundsVolume.h"
#include "NavMesh/RecastNavMesh.h"
#include "NavigationSystem.h"
#include "UObject/Package.h"

namespace CortexNavTest
{
	FNavWorld::FNavWorld(EMode InMode)
	{
		Create(InMode);
	}

	FNavWorld::~FNavWorld()
	{
		Destroy();
	}

	void FNavWorld::Create(EMode Mode)
	{
		UWorld::InitializationValues Values;
		Values.InitializeScenes(true)
			.AllowAudioPlayback(false)
			.RequiresHitProxies(false)
			.CreatePhysicsScene(true)
			.CreateNavigation(Mode != EMode::NoNavSystem)
			.CreateAISystem(false)
			.ShouldSimulatePhysics(false)
			.EnableTraceCollision(true)
			.SetTransactional(false)
			.CreateFXSystem(false);

		World = UWorld::CreateWorld(
			EWorldType::Editor,
			/*bInformEngineOfWorld=*/false,
			FName(TEXT("CortexNavFixtureWorld")),
			/*InWorldPackage=*/nullptr,
			/*bAddToRoot=*/true,
			ERHIFeatureLevel::Num,
			&Values);
		if (World == nullptr)
		{
			Error = TEXT("fixture: UWorld::CreateWorld failed");
			return;
		}

		if (Mode == EMode::NoNavSystem)
		{
			if (World->GetNavigationSystem() != nullptr)
			{
				Error = TEXT("fixture: world unexpectedly owns a navigation system");
			}
			return;
		}

		if (Mode == EMode::Built)
		{
			SpawnCube(FVector(0.0, 0.0, -50.0), FVector(40.0, 40.0, 1.0));
			SpawnCube(FVector(0.0, 0.0, 250.0), FVector(1.0, 30.0, 5.0));
			SpawnCube(FVector(1500.0, -1500.0, 950.0), FVector(5.0, 5.0, 1.0));
			if (!Error.IsEmpty())
			{
				return;
			}

			Volume = World->SpawnActor<ANavMeshBoundsVolume>(FVector(0.0, 0.0, 500.0), FRotator::ZeroRotator);
			if (Volume == nullptr)
			{
				Error = TEXT("fixture: could not spawn ANavMeshBoundsVolume");
				return;
			}
			UCubeBuilder* Builder = NewObject<UCubeBuilder>(GetTransientPackage());
			Builder->X = 100.0f;
			Builder->Y = 100.0f;
			Builder->Z = 100.0f;
			UActorFactory::CreateBrushForVolumeActor(Volume, Builder);
			Volume->SetActorScale3D(FVector(44.0, 44.0, 16.0));
		}

		// The crowd manager warns (LogCrowdFollowing) when it initializes before any nav data exists, which is the
		// fixture's normal order; the navigation queries under test never use it, so the fixture drops its class.
		if (UNavigationSystemV1* Uninitialized = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World))
		{
			if (const FProperty* CrowdClass = UNavigationSystemV1::StaticClass()->FindPropertyByName(TEXT("CrowdManagerClass")))
			{
				if (const FSoftClassProperty* SoftClass = CastField<FSoftClassProperty>(CrowdClass))
				{
					SoftClass->SetPropertyValue_InContainer(Uninitialized, FSoftObjectPtr());
				}
			}
		}

		FNavigationSystem::AddNavigationSystemToWorld(*World, FNavigationSystemRunMode::EditorMode);
		NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
		if (NavSys == nullptr)
		{
			Error = TEXT("fixture: no UNavigationSystemV1 after AddNavigationSystemToWorld");
			return;
		}
		if (Mode == EMode::NavSystemOnly)
		{
			return;
		}

		// Editor mode locks automatic updates while a map "loads"; the test releases the lock, then builds once.
		NavSys->RemoveNavigationBuildLock(
			ENavigationBuildLock::AsyncLoadLock | ENavigationBuildLock::InitialLock,
			UNavigationSystemV1::ELockRemovalRebuildAction::NoRebuild);
		NavSys->Build();

		NavData = NavSys->GetDefaultNavDataInstance(FNavigationSystem::DontCreate);
		if (NavData == nullptr)
		{
			Error = TEXT("fixture: Build() produced no nav data (volume not registered, or build locked)");
			return;
		}
		if (!NavData->GetBounds().IsValid)
		{
			Error = TEXT("fixture: nav data has invalid bounds after Build()");
			return;
		}
		if (NavSys->HasDirtyAreasQueued() || NavSys->IsNavigationBuildInProgress())
		{
			Error = TEXT("fixture: navigation still dirty/building after Build()");
			return;
		}
		if (CountPopulatedTiles() <= 0)
		{
			Error = TEXT("fixture: navmesh has no populated tiles after Build()");
		}
	}

	void FNavWorld::SpawnCube(const FVector& Center, const FVector& Scale)
	{
		if (!FPackageName::DoesPackageExist(TEXT("/Engine/BasicShapes/Cube")))
		{
			Error = TEXT("fixture: /Engine/BasicShapes/Cube is not available");
			return;
		}
		UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		AStaticMeshActor* Actor = Cube != nullptr ? World->SpawnActor<AStaticMeshActor>(Center, FRotator::ZeroRotator) : nullptr;
		if (Actor == nullptr)
		{
			Error = TEXT("fixture: could not spawn a cube static mesh actor");
			return;
		}
		Actor->GetStaticMeshComponent()->SetStaticMesh(Cube);
		Actor->SetActorScale3D(Scale);
	}

	TArray<FIntVector> FNavWorld::PopulatedTileSet() const
	{
		TArray<FIntVector> Tiles;
		const ARecastNavMesh* Recast = Cast<ARecastNavMesh>(NavData);
		if (Recast == nullptr)
		{
			return Tiles;
		}
		TArray<FNavTileRef> Refs;
		Recast->GetAllNavMeshTiles(Refs);
		for (const FNavTileRef& Ref : Refs)
		{
			int32 X = 0;
			int32 Y = 0;
			int32 Layer = 0;
			if (Recast->GetNavMeshTileXY(Ref, X, Y, Layer))
			{
				Tiles.Add(FIntVector(X, Y, Layer));
			}
		}
		Tiles.Sort([](const FIntVector& A, const FIntVector& B)
		{
			return A.X != B.X ? A.X < B.X : (A.Y != B.Y ? A.Y < B.Y : A.Z < B.Z);
		});
		return Tiles;
	}

	void FNavWorld::Destroy()
	{
		if (World != nullptr)
		{
			// Spawning actors dirties the world's (never saved) package; do not leave it listed as unsaved work.
			if (UPackage* WorldPackage = World->GetPackage())
			{
				WorldPackage->ClearDirtyFlag();
			}
			World->DestroyWorld(/*bInformEngineOfWorld=*/false);
			World->RemoveFromRoot();
			World = nullptr;
		}
		NavSys = nullptr;
		NavData = nullptr;
		Volume = nullptr;
	}
}

#endif // WITH_DEV_AUTOMATION_TESTS
