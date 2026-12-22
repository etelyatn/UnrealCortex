#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "NavigationData.h"
#include "NavigationSystem.h"
#include "Operations/CortexNavQueryOps.h"
#include "Tests/CortexNavFixture.h"
#include "Tests/CortexNavTestUtils.h"

using namespace CortexNavTest;

namespace CortexNavQueryTests
{
	const FString Editor = TEXT("editor");

	FCortexCommandResult Project(FNavWorld& Fixture, const TSharedPtr<FJsonObject>& Params)
	{
		return FCortexNavQueryOps::ProjectPoint(*Fixture.World, Editor, Params);
	}

	FCortexCommandResult Path(FNavWorld& Fixture, const TSharedPtr<FJsonObject>& Params)
	{
		return FCortexNavQueryOps::FindPath(*Fixture.World, Editor, Params);
	}

	TSharedPtr<FJsonObject> PointParams(const FVector& Point)
	{
		TSharedPtr<FJsonObject> Params = CortexNavTest::Params();
		Params->SetField(TEXT("point"), Vec(Point.X, Point.Y, Point.Z));
		return Params;
	}

	TSharedPtr<FJsonObject> PathParams(const FVector& Start, const FVector& End)
	{
		TSharedPtr<FJsonObject> Params = CortexNavTest::Params();
		Params->SetField(TEXT("start"), Vec(Start.X, Start.Y, Start.Z));
		Params->SetField(TEXT("end"), Vec(End.X, End.Y, End.Z));
		return Params;
	}

	TSharedPtr<FJsonObject> ReachParams(const FVector& From, const FVector& To)
	{
		TSharedPtr<FJsonObject> Params = CortexNavTest::Params();
		Params->SetField(TEXT("from"), Vec(From.X, From.Y, From.Z));
		Params->SetField(TEXT("to"), Vec(To.X, To.Y, To.Z));
		return Params;
	}

	const FVector WestOfWall(-1000.0, 0.0, 10.0);
	const FVector EastOfWall(1000.0, 0.0, 10.0);
	const FVector OnIsland(1500.0, -1500.0, 1010.0);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNavProjectPointTest,
	"Cortex.Navigation.ProjectPoint.BuiltNavmesh",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNavProjectPointTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FNavWorld Fixture(FNavWorld::EMode::Built);
	if (!TestTrue(*Fixture.Error, Fixture.IsReady()))
	{
		return false;
	}

	// Near the floor: valid, snapped onto the navmesh, within the search extent.
	const FCortexCommandResult Near = CortexNavQueryTests::Project(Fixture, CortexNavQueryTests::PointParams(FVector(-1000.0, 500.0, 40.0)));
	if (TestTrue(TEXT("near-floor query succeeds"), Near.bSuccess))
	{
		TestTrue(TEXT("near-floor point is valid"), BoolField(Near.Data, TEXT("valid")));
		const FVector Projected = ReadVec(Near.Data, TEXT("point"));
		TestTrue(TEXT("projected point sits on the floor"), FMath::Abs(Projected.Z) < 30.0);
		TestTrue(TEXT("distance reported"), NumberField(Near.Data, TEXT("distance")) >= 0.0);
		TestEqual(TEXT("world echoed"), StringField(Near.Data, TEXT("world")), FString(TEXT("editor")));
		TestFalse(TEXT("agent reported"), StringField(Near.Data, TEXT("agent")).IsEmpty());
		TestFalse(TEXT("not building"), BoolField(Near.Data, TEXT("is_building")));
	}

	// Far above the level: a negative answer, not an error.
	const FCortexCommandResult Above = CortexNavQueryTests::Project(Fixture, CortexNavQueryTests::PointParams(FVector(-1000.0, 500.0, 5000.0)));
	if (TestTrue(TEXT("far-above query succeeds"), Above.bSuccess))
	{
		TestFalse(TEXT("far-above point is invalid"), BoolField(Above.Data, TEXT("valid")));
		TestEqual(TEXT("far-above reason"), StringField(Above.Data, TEXT("reason")), FString(TEXT("no_navmesh_at_point")));
	}

	// Outside the floor.
	const FCortexCommandResult Outside = CortexNavQueryTests::Project(Fixture, CortexNavQueryTests::PointParams(FVector(3000.0, 0.0, 0.0)));
	if (TestTrue(TEXT("outside query succeeds"), Outside.bSuccess))
	{
		TestFalse(TEXT("outside point is invalid"), BoolField(Outside.Data, TEXT("valid")));
	}

	// An explicit extent widens the search.
	TSharedPtr<FJsonObject> Wide = CortexNavQueryTests::PointParams(FVector(-1000.0, 500.0, 400.0));
	TestFalse(TEXT("default extent misses a point 400 above"), BoolField(CortexNavQueryTests::Project(Fixture, Wide).Data, TEXT("valid")));
	Wide->SetField(TEXT("extent"), Vec(100.0, 100.0, 500.0));
	const FCortexCommandResult WideResult = CortexNavQueryTests::Project(Fixture, Wide);
	if (TestTrue(TEXT("wide extent query succeeds"), WideResult.bSuccess))
	{
		TestTrue(TEXT("wide extent finds the floor"), BoolField(WideResult.Data, TEXT("valid")));
	}

	// A wide extent still snaps locally (the projection grows toward it instead of scanning one huge box).
	TSharedPtr<FJsonObject> Huge = CortexNavQueryTests::PointParams(FVector(-1000.0, 500.0, 40.0));
	Huge->SetField(TEXT("extent"), Vec(50000.0, 50000.0, 500.0));
	const FCortexCommandResult HugeResult = CortexNavQueryTests::Project(Fixture, Huge);
	if (TestTrue(TEXT("huge extent query succeeds"), HugeResult.bSuccess))
	{
		TestTrue(TEXT("huge extent stays valid"), BoolField(HugeResult.Data, TEXT("valid")));
		TestTrue(TEXT("huge extent snaps locally"), NumberField(HugeResult.Data, TEXT("distance")) < 40.0);
	}
	Huge->SetField(TEXT("extent"), Vec(100001.0, 10.0, 10.0));
	TestEqual(TEXT("extent above the cap"), CortexNavQueryTests::Project(Fixture, Huge).ErrorCode, CortexErrorCodes::InvalidValue);

	// Agent by configured name and the native base filter class.
	TSharedPtr<FJsonObject> Named = CortexNavQueryTests::PointParams(FVector(-1000.0, 500.0, 40.0));
	Named->SetStringField(TEXT("agent"), Fixture.NavData->GetConfig().Name.ToString());
	Named->SetStringField(TEXT("query_filter"), TEXT("NavigationQueryFilter"));
	const FCortexCommandResult NamedResult = CortexNavQueryTests::Project(Fixture, Named);
	if (TestTrue(TEXT("named agent + filter succeeds"), NamedResult.bSuccess))
	{
		TestTrue(TEXT("named agent + filter valid"), BoolField(NamedResult.Data, TEXT("valid")));
	}
	Named->SetStringField(TEXT("query_filter"), TEXT("/Script/NavigationSystem.NavigationQueryFilter"));
	TestTrue(TEXT("/Script filter path resolves"), BoolField(CortexNavQueryTests::Project(Fixture, Named).Data, TEXT("valid")));
	Named->SetStringField(TEXT("query_filter"), TEXT("/Game/DoesNotExist/NavFilter.NavFilter_C"));
	TestEqual(TEXT("missing Blueprint filter package"), CortexNavQueryTests::Project(Fixture, Named).ErrorCode, CortexErrorCodes::InvalidValue);

	// Refusals are errors with the right code.
	TSharedPtr<FJsonObject> NoPoint = CortexNavTest::Params();
	TestEqual(TEXT("missing point"), CortexNavQueryTests::Project(Fixture, NoPoint).ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> ShortPoint = CortexNavTest::Params();
	TArray<TSharedPtr<FJsonValue>> Two;
	Two.Add(MakeShared<FJsonValueNumber>(1.0));
	Two.Add(MakeShared<FJsonValueNumber>(2.0));
	ShortPoint->SetArrayField(TEXT("point"), Two);
	TestEqual(TEXT("two-element point"), CortexNavQueryTests::Project(Fixture, ShortPoint).ErrorCode, CortexErrorCodes::InvalidValue);

	TSharedPtr<FJsonObject> ZeroExtent = CortexNavQueryTests::PointParams(FVector(0.0, 0.0, 0.0));
	ZeroExtent->SetField(TEXT("extent"), Vec(0.0, 10.0, 10.0));
	TestEqual(TEXT("zero extent component"), CortexNavQueryTests::Project(Fixture, ZeroExtent).ErrorCode, CortexErrorCodes::InvalidValue);

	TSharedPtr<FJsonObject> BadAgent = CortexNavQueryTests::PointParams(FVector(0.0, 0.0, 0.0));
	BadAgent->SetStringField(TEXT("agent"), TEXT("NoSuchAgent"));
	const FCortexCommandResult BadAgentResult = CortexNavQueryTests::Project(Fixture, BadAgent);
	TestEqual(TEXT("unknown agent code"), BadAgentResult.ErrorCode, CortexErrorCodes::InvalidValue);
	TestTrue(TEXT("unknown agent message lists supported agents"), BadAgentResult.ErrorMessage.Contains(Fixture.NavData->GetConfig().Name.ToString()));

	TSharedPtr<FJsonObject> BadFilter = CortexNavQueryTests::PointParams(FVector(0.0, 0.0, 0.0));
	BadFilter->SetStringField(TEXT("query_filter"), TEXT("StaticMeshActor"));
	TestEqual(TEXT("non-filter class"), CortexNavQueryTests::Project(Fixture, BadFilter).ErrorCode, CortexErrorCodes::InvalidValue);
	BadFilter->SetStringField(TEXT("query_filter"), TEXT("DefinitelyNotAClass"));
	TestEqual(TEXT("unknown filter class"), CortexNavQueryTests::Project(Fixture, BadFilter).ErrorCode, CortexErrorCodes::InvalidValue);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNavMissingNavDataTest,
	"Cortex.Navigation.Queries.MissingNavData",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNavMissingNavDataTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	for (const FNavWorld::EMode Mode : { FNavWorld::EMode::NoNavSystem, FNavWorld::EMode::NavSystemOnly })
	{
		FNavWorld Fixture(Mode);
		if (!TestTrue(*Fixture.Error, Fixture.IsReady()))
		{
			return false;
		}
		const TCHAR* Label = Mode == FNavWorld::EMode::NoNavSystem ? TEXT("no nav system") : TEXT("nav system without nav data");

		const FCortexCommandResult Project = CortexNavQueryTests::Project(Fixture, CortexNavQueryTests::PointParams(FVector::ZeroVector));
		if (TestTrue(FString::Printf(TEXT("%s: project succeeds"), Label), Project.bSuccess))
		{
			TestFalse(FString::Printf(TEXT("%s: project invalid"), Label), BoolField(Project.Data, TEXT("valid")));
			TestEqual(FString::Printf(TEXT("%s: project reason"), Label), StringField(Project.Data, TEXT("reason")), FString(TEXT("no_nav_data")));
		}

		const FCortexCommandResult Path = CortexNavQueryTests::Path(Fixture, CortexNavQueryTests::PathParams(FVector::ZeroVector, FVector(100.0, 0.0, 0.0)));
		if (TestTrue(FString::Printf(TEXT("%s: path succeeds"), Label), Path.bSuccess))
		{
			TestFalse(FString::Printf(TEXT("%s: path unreachable"), Label), BoolField(Path.Data, TEXT("reachable")));
			TestEqual(FString::Printf(TEXT("%s: path reason"), Label), StringField(Path.Data, TEXT("reason")), FString(TEXT("no_nav_data")));
		}

		TSharedPtr<FJsonObject> Random = CortexNavTest::Params();
		Random->SetField(TEXT("origin"), Vec(0.0, 0.0, 0.0));
		Random->SetNumberField(TEXT("radius"), 500.0);
		const FCortexCommandResult RandomResult = FCortexNavQueryOps::RandomPoint(*Fixture.World, CortexNavQueryTests::Editor, Random);
		if (TestTrue(FString::Printf(TEXT("%s: random succeeds"), Label), RandomResult.bSuccess))
		{
			TestFalse(FString::Printf(TEXT("%s: random invalid"), Label), BoolField(RandomResult.Data, TEXT("valid")));
			TestEqual(FString::Printf(TEXT("%s: random reason"), Label), StringField(RandomResult.Data, TEXT("reason")), FString(TEXT("no_nav_data")));
		}

		const FCortexCommandResult Reach = FCortexNavQueryOps::TestReachable(
			*Fixture.World, CortexNavQueryTests::Editor, CortexNavQueryTests::ReachParams(FVector::ZeroVector, FVector(100.0, 0.0, 0.0)));
		if (TestTrue(FString::Printf(TEXT("%s: reachable succeeds"), Label), Reach.bSuccess))
		{
			TestFalse(FString::Printf(TEXT("%s: not reachable"), Label), BoolField(Reach.Data, TEXT("reachable")));
			TestEqual(FString::Printf(TEXT("%s: reachable reason"), Label), StringField(Reach.Data, TEXT("reason")), FString(TEXT("no_nav_data")));
		}

		if (Fixture.NavSys != nullptr)
		{
			TestEqual(FString::Printf(TEXT("%s: queries created no nav data"), Label), Fixture.NavSys->NavDataSet.Num(), 0);
			TestNull(
				FString::Printf(TEXT("%s: no default nav data was created"), Label),
				Fixture.NavSys->GetDefaultNavDataInstance(FNavigationSystem::DontCreate));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNavFindPathTest,
	"Cortex.Navigation.FindPath.BuiltNavmesh",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNavFindPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FNavWorld Fixture(FNavWorld::EMode::Built);
	if (!TestTrue(*Fixture.Error, Fixture.IsReady()))
	{
		return false;
	}

	// Around the wall: longer than the 2000 cm straight line and close to the geometric detour (~3600 cm).
	const FCortexCommandResult Detour = CortexNavQueryTests::Path(
		Fixture, CortexNavQueryTests::PathParams(CortexNavQueryTests::WestOfWall, CortexNavQueryTests::EastOfWall));
	if (TestTrue(TEXT("detour query succeeds"), Detour.bSuccess))
	{
		TestTrue(TEXT("detour reachable"), BoolField(Detour.Data, TEXT("reachable")));
		TestFalse(TEXT("detour is complete"), BoolField(Detour.Data, TEXT("partial")));
		const double Length = NumberField(Detour.Data, TEXT("path_length"));
		TestTrue(FString::Printf(TEXT("detour length %.1f is the routed distance, not the straight line"), Length), Length >= 3500.0 && Length <= 4300.0);
		const int32 PointCount = static_cast<int32>(NumberField(Detour.Data, TEXT("point_count")));
		TestTrue(TEXT("detour bends around the wall"), PointCount >= 3);
		const TArray<TSharedPtr<FJsonValue>>* Points = nullptr;
		if (TestTrue(TEXT("path array present"), Detour.Data->TryGetArrayField(TEXT("path"), Points)) && Points != nullptr)
		{
			TestEqual(TEXT("path array matches point_count"), Points->Num(), PointCount);
			TestFalse(TEXT("path not truncated"), BoolField(Detour.Data, TEXT("path_truncated")));
		}
		const FVector Start = ReadVec(Detour.Data, TEXT("start_projected"));
		const FVector End = ReadVec(Detour.Data, TEXT("end_projected"));
		TestTrue(TEXT("start projected near the request"), FVector::DistXY(Start, CortexNavQueryTests::WestOfWall) < 5.0);
		TestTrue(TEXT("end projected near the request"), FVector::DistXY(End, CortexNavQueryTests::EastOfWall) < 5.0);
	}

	// A navigable but disconnected island: partial path toward it, never "reachable".
	const FCortexCommandResult Island = CortexNavQueryTests::Path(
		Fixture, CortexNavQueryTests::PathParams(CortexNavQueryTests::WestOfWall, CortexNavQueryTests::OnIsland));
	if (TestTrue(TEXT("island query succeeds"), Island.bSuccess))
	{
		TestFalse(TEXT("island unreachable"), BoolField(Island.Data, TEXT("reachable")));
		TestTrue(TEXT("island path is partial"), BoolField(Island.Data, TEXT("partial")));
		TestEqual(TEXT("island reason"), StringField(Island.Data, TEXT("reason")), FString(TEXT("partial_path")));
		TestTrue(TEXT("partial path has points"), NumberField(Island.Data, TEXT("point_count")) >= 2.0);
	}

	// Off-mesh endpoints name which end failed.
	const FCortexCommandResult BadStart = CortexNavQueryTests::Path(
		Fixture, CortexNavQueryTests::PathParams(FVector(-1000.0, 0.0, 5000.0), CortexNavQueryTests::EastOfWall));
	if (TestTrue(TEXT("off-mesh start succeeds"), BadStart.bSuccess))
	{
		TestFalse(TEXT("off-mesh start unreachable"), BoolField(BadStart.Data, TEXT("reachable")));
		TestEqual(TEXT("off-mesh start reason"), StringField(BadStart.Data, TEXT("reason")), FString(TEXT("no_navmesh_at_point")));
		TestEqual(TEXT("off-mesh start named"), StringField(BadStart.Data, TEXT("failed_point")), FString(TEXT("start")));
	}
	const FCortexCommandResult BadEnd = CortexNavQueryTests::Path(
		Fixture, CortexNavQueryTests::PathParams(CortexNavQueryTests::WestOfWall, FVector(1000.0, 0.0, 5000.0)));
	if (TestTrue(TEXT("off-mesh end succeeds"), BadEnd.bSuccess))
	{
		TestEqual(TEXT("off-mesh end named"), StringField(BadEnd.Data, TEXT("failed_point")), FString(TEXT("end")));
	}

	TSharedPtr<FJsonObject> NoEnd = CortexNavTest::Params();
	NoEnd->SetField(TEXT("start"), Vec(0.0, 0.0, 0.0));
	TestEqual(TEXT("missing end"), CortexNavQueryTests::Path(Fixture, NoEnd).ErrorCode, CortexErrorCodes::InvalidField);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNavTestReachableTest,
	"Cortex.Navigation.TestReachable.BuiltNavmesh",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNavTestReachableTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FNavWorld Fixture(FNavWorld::EMode::Built);
	if (!TestTrue(*Fixture.Error, Fixture.IsReady()))
	{
		return false;
	}
	auto Reach = [&Fixture](const TSharedPtr<FJsonObject>& Params)
	{
		return FCortexNavQueryOps::TestReachable(*Fixture.World, CortexNavQueryTests::Editor, Params);
	};

	const FCortexCommandResult Same = Reach(CortexNavQueryTests::ReachParams(CortexNavQueryTests::WestOfWall, CortexNavQueryTests::EastOfWall));
	if (TestTrue(TEXT("routable pair succeeds"), Same.bSuccess))
	{
		TestTrue(TEXT("routable pair reachable"), BoolField(Same.Data, TEXT("reachable")));
		const double Length = NumberField(Same.Data, TEXT("path_length"));
		TestTrue(FString::Printf(TEXT("routed length %.1f"), Length), Length >= 3500.0 && Length <= 4300.0);
	}

	const FCortexCommandResult Island = Reach(CortexNavQueryTests::ReachParams(CortexNavQueryTests::WestOfWall, CortexNavQueryTests::OnIsland));
	if (TestTrue(TEXT("island succeeds"), Island.bSuccess))
	{
		TestFalse(TEXT("island unreachable without radius"), BoolField(Island.Data, TEXT("reachable")));
		TestTrue(TEXT("island partial"), BoolField(Island.Data, TEXT("partial")));
		TestEqual(TEXT("island reason"), StringField(Island.Data, TEXT("reason")), FString(TEXT("partial_path")));
	}

	TSharedPtr<FJsonObject> Generous = CortexNavQueryTests::ReachParams(CortexNavQueryTests::WestOfWall, CortexNavQueryTests::OnIsland);
	Generous->SetNumberField(TEXT("radius"), 100000.0);
	const FCortexCommandResult Accepted = Reach(Generous);
	if (TestTrue(TEXT("island with radius succeeds"), Accepted.bSuccess))
	{
		TestTrue(TEXT("a huge acceptance radius accepts the partial path"), BoolField(Accepted.Data, TEXT("reachable")));
		TestTrue(TEXT("still reported partial"), BoolField(Accepted.Data, TEXT("partial")));
		TestEqual(TEXT("within_radius reason"), StringField(Accepted.Data, TEXT("reason")), FString(TEXT("within_radius")));
	}

	TSharedPtr<FJsonObject> OffMesh = CortexNavQueryTests::ReachParams(CortexNavQueryTests::WestOfWall, FVector(1000.0, 0.0, 5000.0));
	OffMesh->SetNumberField(TEXT("radius"), 100000.0);
	const FCortexCommandResult OffMeshResult = Reach(OffMesh);
	if (TestTrue(TEXT("off-mesh goal succeeds"), OffMeshResult.bSuccess))
	{
		TestFalse(TEXT("off-mesh goal is never accepted by radius"), BoolField(OffMeshResult.Data, TEXT("reachable")));
		TestEqual(TEXT("off-mesh goal reason"), StringField(OffMeshResult.Data, TEXT("reason")), FString(TEXT("no_navmesh_at_point")));
	}

	TSharedPtr<FJsonObject> Negative = CortexNavQueryTests::ReachParams(CortexNavQueryTests::WestOfWall, CortexNavQueryTests::EastOfWall);
	Negative->SetNumberField(TEXT("radius"), -1.0);
	TestEqual(TEXT("negative radius"), Reach(Negative).ErrorCode, CortexErrorCodes::InvalidValue);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexNavRandomPointTest,
	"Cortex.Navigation.RandomPoint.BuiltNavmesh",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexNavRandomPointTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FNavWorld Fixture(FNavWorld::EMode::Built);
	if (!TestTrue(*Fixture.Error, Fixture.IsReady()))
	{
		return false;
	}

	const FVector Origin(-1000.0, 500.0, 10.0);
	const double Radius = 800.0;
	for (const bool bNavigableRadius : { false, true })
	{
		int32 Valid = 0;
		for (int32 Attempt = 0; Attempt < 10; ++Attempt)
		{
			TSharedPtr<FJsonObject> Params = CortexNavTest::Params();
			Params->SetField(TEXT("origin"), Vec(Origin.X, Origin.Y, Origin.Z));
			Params->SetNumberField(TEXT("radius"), Radius);
			Params->SetBoolField(TEXT("navigable_radius"), bNavigableRadius);
			const FCortexCommandResult Result = FCortexNavQueryOps::RandomPoint(*Fixture.World, CortexNavQueryTests::Editor, Params);
			if (!TestTrue(TEXT("random query succeeds"), Result.bSuccess))
			{
				return false;
			}
			if (!BoolField(Result.Data, TEXT("valid")))
			{
				TestEqual(TEXT("a miss names its reason"), StringField(Result.Data, TEXT("reason")), FString(TEXT("sampling_failed")));
				continue;
			}
			++Valid;
			const FVector Point = ReadVec(Result.Data, TEXT("point"));
			TestTrue(TEXT("sample is within the radius"), FVector::DistXY(Point, Origin) <= Radius + 1.0);
			TestTrue(TEXT("sample is on the floor"), FMath::Abs(Point.Z) < 30.0);
			const FCortexCommandResult OnMesh = CortexNavQueryTests::Project(Fixture, CortexNavQueryTests::PointParams(Point));
			TestTrue(TEXT("sample projects back onto the navmesh"), BoolField(OnMesh.Data, TEXT("valid")));
		}
		TestTrue(FString::Printf(TEXT("navigable_radius=%d produced samples (%d/10)"), bNavigableRadius ? 1 : 0, Valid), Valid >= 9);
	}

	// A radius far smaller than a navmesh polygon: the engine's reachable sampler often finds nothing, the fallback must.
	int32 TinyValid = 0;
	for (int32 Attempt = 0; Attempt < 10; ++Attempt)
	{
		TSharedPtr<FJsonObject> Tiny = CortexNavTest::Params();
		Tiny->SetField(TEXT("origin"), Vec(Origin.X, Origin.Y, Origin.Z));
		Tiny->SetNumberField(TEXT("radius"), 20.0);
		const FCortexCommandResult TinyResult = FCortexNavQueryOps::RandomPoint(*Fixture.World, CortexNavQueryTests::Editor, Tiny);
		if (TestTrue(TEXT("tiny-radius query succeeds"), TinyResult.bSuccess) && BoolField(TinyResult.Data, TEXT("valid")))
		{
			++TinyValid;
			TestTrue(TEXT("tiny-radius sample is within the radius"), FVector::DistXY(ReadVec(TinyResult.Data, TEXT("point")), Origin) <= 21.0);
		}
	}
	TestTrue(FString::Printf(TEXT("tiny radius produced samples (%d/10)"), TinyValid), TinyValid >= 9);

	TSharedPtr<FJsonObject> HugeRadius = CortexNavTest::Params();
	HugeRadius->SetField(TEXT("origin"), Vec(0.0, 0.0, 0.0));
	HugeRadius->SetNumberField(TEXT("radius"), 100001.0);
	TestEqual(TEXT("radius above the cap"), FCortexNavQueryOps::RandomPoint(*Fixture.World, CortexNavQueryTests::Editor, HugeRadius).ErrorCode, CortexErrorCodes::InvalidValue);

	TSharedPtr<FJsonObject> OffMesh = CortexNavTest::Params();
	OffMesh->SetField(TEXT("origin"), Vec(-1000.0, 500.0, 5000.0));
	OffMesh->SetNumberField(TEXT("radius"), Radius);
	const FCortexCommandResult OffMeshResult = FCortexNavQueryOps::RandomPoint(*Fixture.World, CortexNavQueryTests::Editor, OffMesh);
	if (TestTrue(TEXT("off-mesh origin succeeds"), OffMeshResult.bSuccess))
	{
		TestFalse(TEXT("off-mesh origin invalid"), BoolField(OffMeshResult.Data, TEXT("valid")));
		TestEqual(TEXT("off-mesh origin reason"), StringField(OffMeshResult.Data, TEXT("reason")), FString(TEXT("no_navmesh_at_point")));
	}

	TSharedPtr<FJsonObject> ZeroRadius = CortexNavTest::Params();
	ZeroRadius->SetField(TEXT("origin"), Vec(0.0, 0.0, 0.0));
	ZeroRadius->SetNumberField(TEXT("radius"), 0.0);
	TestEqual(TEXT("zero radius"), FCortexNavQueryOps::RandomPoint(*Fixture.World, CortexNavQueryTests::Editor, ZeroRadius).ErrorCode, CortexErrorCodes::InvalidValue);

	TSharedPtr<FJsonObject> BadFlag = CortexNavTest::Params();
	BadFlag->SetField(TEXT("origin"), Vec(0.0, 0.0, 0.0));
	BadFlag->SetNumberField(TEXT("radius"), 100.0);
	BadFlag->SetStringField(TEXT("navigable_radius"), TEXT("yes"));
	TestEqual(TEXT("non-boolean navigable_radius"), FCortexNavQueryOps::RandomPoint(*Fixture.World, CortexNavQueryTests::Editor, BadFlag).ErrorCode, CortexErrorCodes::InvalidValue);

	TSharedPtr<FJsonObject> NoRadius = CortexNavTest::Params();
	NoRadius->SetField(TEXT("origin"), Vec(0.0, 0.0, 0.0));
	TestEqual(TEXT("missing radius"), FCortexNavQueryOps::RandomPoint(*Fixture.World, CortexNavQueryTests::Editor, NoRadius).ErrorCode, CortexErrorCodes::InvalidField);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
