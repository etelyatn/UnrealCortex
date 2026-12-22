#include "Operations/CortexNavQueryOps.h"

#include "CortexCommandRouter.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "NavigationData.h"
#include "NavigationSystem.h"
#include "Operations/CortexNavParams.h"
#include "Operations/CortexNavTarget.h"

namespace
{
	/** The engine samplers try only a few polygons per call, so each query retries a bounded number of times. */
	constexpr int32 MaxSamplingAttempts = 16;
	/** Each projection retry grows the search box by this factor until the requested extent is reached. */
	constexpr double ExtentGrowthFactor = 4.0;

	namespace Reason
	{
		const TCHAR* const NoNavData = TEXT("no_nav_data");
		const TCHAR* const NoNavmeshAtPoint = TEXT("no_navmesh_at_point");
		const TCHAR* const PartialPath = TEXT("partial_path");
		const TCHAR* const SearchLimitReached = TEXT("search_limit_reached");
		const TCHAR* const PathNotFound = TEXT("path_not_found");
		const TCHAR* const WithinRadius = TEXT("within_radius");
		const TCHAR* const SamplingFailed = TEXT("sampling_failed");
	}

	TSharedPtr<FJsonObject> BaseReply(const FCortexNavTarget& Target)
	{
		TSharedPtr<FJsonObject> Reply = MakeShared<FJsonObject>();
		Reply->SetStringField(TEXT("world"), Target.WorldLabel);
		Reply->SetStringField(TEXT("agent"), Target.AgentName);
		Reply->SetBoolField(TEXT("is_building"), Target.NavSys != nullptr && FCortexNavTargetResolver::IsBuilding(*Target.NavSys));
		return Reply;
	}

	FVector EffectiveExtent(const FCortexNavTarget& Target, const TOptional<FVector>& Requested)
	{
		return Requested.IsSet() ? Requested.GetValue() : Target.NavData->GetConfig().DefaultQueryExtent;
	}

	/**
	 * Nearest navigable point within Extent. The engine collects at most 128 candidate polygons per query and silently
	 * keeps the partial set when a large box overflows, which can snap to a far polygon even though a nearer one exists.
	 * Starting from the agent's default extent and growing toward the requested one returns the first (nearest) hit with a
	 * small candidate set; the default call is a single query.
	 */
	bool Project(const FCortexNavTarget& Target, const FVector& Point, const FVector& Extent, FNavLocation& OutLocation)
	{
		FVector Current = Extent.ComponentMin(Target.NavData->GetConfig().DefaultQueryExtent);
		for (;;)
		{
			if (Target.NavSys->ProjectPointToNavigation(Point, OutLocation, Current, Target.NavData, Target.Filter))
			{
				return true;
			}
			if (Current.Equals(Extent, UE_KINDA_SMALL_NUMBER))
			{
				return false;
			}
			Current = (Current * ExtentGrowthFactor).ComponentMin(Extent);
		}
	}

	/** True when a complete (non-partial) path joins the two navmesh points. */
	bool HasCompletePath(const FCortexNavTarget& Target, const FVector& From, const FVector& To)
	{
		FPathFindingQuery Query(Target.NavSys, *Target.NavData, From, To, Target.Filter);
		Query.SetAllowPartialPaths(false);
		Query.SetNavAgentProperties(Target.NavData->GetConfig());
		const FPathFindingResult Result = Target.NavSys->FindPathSync(Query);
		return Result.IsSuccessful() && !Result.IsPartial();
	}

	/** Outcome of the shared project-then-path pipeline of find_path and test_reachable. */
	struct FPathOutcome
	{
		bool bReachable = false;
		bool bPartial = false;
		FString Reason;
		FString FailedPoint;
		TArray<FVector> Points;
		double Length = 0.0;
		FVector StartProjected = FVector::ZeroVector;
		FVector EndProjected = FVector::ZeroVector;
		bool bProjected = false;
	};

	void RunPath(const FCortexNavTarget& Target, const FVector& Start, const FVector& End, const FVector& Extent, FPathOutcome& Out)
	{
		FNavLocation StartLocation;
		if (!Project(Target, Start, Extent, StartLocation))
		{
			Out.Reason = Reason::NoNavmeshAtPoint;
			Out.FailedPoint = TEXT("start");
			return;
		}
		FNavLocation EndLocation;
		if (!Project(Target, End, Extent, EndLocation))
		{
			Out.Reason = Reason::NoNavmeshAtPoint;
			Out.FailedPoint = TEXT("end");
			return;
		}
		Out.bProjected = true;
		Out.StartProjected = StartLocation.Location;
		Out.EndProjected = EndLocation.Location;

		FPathFindingQuery Query(Target.NavSys, *Target.NavData, StartLocation.Location, EndLocation.Location, Target.Filter);
		Query.SetAllowPartialPaths(true);
		Query.SetNavAgentProperties(Target.NavData->GetConfig());
		const FPathFindingResult Result = Target.NavSys->FindPathSync(Query);
		if (!Result.IsSuccessful() || !Result.Path.IsValid())
		{
			Out.Reason = Reason::PathNotFound;
			return;
		}

		const FNavigationPath& Path = *Result.Path;
		Out.bPartial = Path.IsPartial();
		Out.Length = Path.GetLength();
		Out.Points.Reserve(Path.GetPathPoints().Num());
		for (const FNavPathPoint& Point : Path.GetPathPoints())
		{
			Out.Points.Add(Point.Location);
		}
		if (Out.bPartial)
		{
			Out.Reason = Path.DidSearchReachedLimit() ? Reason::SearchLimitReached : Reason::PartialPath;
		}
		else
		{
			Out.bReachable = true;
		}
	}

	/** Pipeline outcome for a target with no nav data: nothing to project or search. */
	void MarkNoNavData(FPathOutcome& Out)
	{
		Out.Reason = Reason::NoNavData;
	}

	void SetPathOutcomeFields(const TSharedPtr<FJsonObject>& Reply, const FPathOutcome& Outcome)
	{
		Reply->SetBoolField(TEXT("reachable"), Outcome.bReachable);
		Reply->SetBoolField(TEXT("partial"), Outcome.bPartial);
		if (!Outcome.Reason.IsEmpty())
		{
			Reply->SetStringField(TEXT("reason"), Outcome.Reason);
		}
		if (!Outcome.FailedPoint.IsEmpty())
		{
			Reply->SetStringField(TEXT("failed_point"), Outcome.FailedPoint);
		}
		Reply->SetNumberField(TEXT("path_length"), CortexNavParams::Round3(Outcome.Length));
		if (Outcome.bProjected)
		{
			CortexNavParams::SetVector(Reply, TEXT("start_projected"), Outcome.StartProjected);
			CortexNavParams::SetVector(Reply, TEXT("end_projected"), Outcome.EndProjected);
		}
	}
}

FCortexCommandResult FCortexNavQueryOps::ProjectPoint(UWorld& World, const FString& WorldLabel, const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FVector Point;
	TOptional<FVector> RequestedExtent;
	if (!CortexNavParams::ParseRequiredVector(Params, TEXT("point"), Point, Error)
		|| !CortexNavParams::ParseOptionalExtent(Params, TEXT("extent"), RequestedExtent, Error))
	{
		return Error;
	}
	FCortexNavTarget Target;
	if (!FCortexNavTargetResolver::ResolveTarget(World, WorldLabel, Params, Target, Error))
	{
		return Error;
	}

	TSharedPtr<FJsonObject> Reply = BaseReply(Target);
	if (!Target.HasNavData())
	{
		Reply->SetBoolField(TEXT("valid"), false);
		Reply->SetStringField(TEXT("reason"), Reason::NoNavData);
		return FCortexCommandRouter::Success(Reply);
	}

	const FVector Extent = EffectiveExtent(Target, RequestedExtent);
	CortexNavParams::SetVector(Reply, TEXT("extent"), Extent);
	FNavLocation Projected;
	if (!Project(Target, Point, Extent, Projected))
	{
		Reply->SetBoolField(TEXT("valid"), false);
		Reply->SetStringField(TEXT("reason"), Reason::NoNavmeshAtPoint);
		return FCortexCommandRouter::Success(Reply);
	}

	Reply->SetBoolField(TEXT("valid"), true);
	CortexNavParams::SetVector(Reply, TEXT("point"), Projected.Location);
	Reply->SetNumberField(TEXT("distance"), CortexNavParams::Round3(FVector::Dist(Point, Projected.Location)));
	return FCortexCommandRouter::Success(Reply);
}

FCortexCommandResult FCortexNavQueryOps::FindPath(UWorld& World, const FString& WorldLabel, const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FVector Start;
	FVector End;
	TOptional<FVector> RequestedExtent;
	if (!CortexNavParams::ParseRequiredVector(Params, TEXT("start"), Start, Error)
		|| !CortexNavParams::ParseRequiredVector(Params, TEXT("end"), End, Error)
		|| !CortexNavParams::ParseOptionalExtent(Params, TEXT("extent"), RequestedExtent, Error))
	{
		return Error;
	}
	FCortexNavTarget Target;
	if (!FCortexNavTargetResolver::ResolveTarget(World, WorldLabel, Params, Target, Error))
	{
		return Error;
	}

	FPathOutcome Outcome;
	if (Target.HasNavData())
	{
		RunPath(Target, Start, End, EffectiveExtent(Target, RequestedExtent), Outcome);
	}
	else
	{
		MarkNoNavData(Outcome);
	}

	TSharedPtr<FJsonObject> Reply = BaseReply(Target);
	SetPathOutcomeFields(Reply, Outcome);
	const int32 PointCount = Outcome.Points.Num();
	const int32 Returned = FMath::Min(PointCount, CortexNavParams::MaxPathPoints);
	TArray<TSharedPtr<FJsonValue>> PathPoints;
	PathPoints.Reserve(Returned);
	for (int32 Index = 0; Index < Returned; ++Index)
	{
		PathPoints.Add(CortexNavParams::VectorValue(Outcome.Points[Index]));
	}
	Reply->SetArrayField(TEXT("path"), PathPoints);
	Reply->SetNumberField(TEXT("point_count"), PointCount);
	Reply->SetBoolField(TEXT("path_truncated"), Returned < PointCount);
	return FCortexCommandRouter::Success(Reply);
}

FCortexCommandResult FCortexNavQueryOps::RandomPoint(UWorld& World, const FString& WorldLabel, const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FVector Origin;
	double Radius = 0.0;
	bool bNavigableRadius = false;
	if (!CortexNavParams::ParseRequiredVector(Params, TEXT("origin"), Origin, Error)
		|| !CortexNavParams::ParseRequiredNumber(Params, TEXT("radius"), /*bMustBePositive=*/true, Radius, Error, CortexNavParams::MaxQueryDistance)
		|| !CortexNavParams::ParseOptionalBool(Params, TEXT("navigable_radius"), false, bNavigableRadius, Error))
	{
		return Error;
	}
	FCortexNavTarget Target;
	if (!FCortexNavTargetResolver::ResolveTarget(World, WorldLabel, Params, Target, Error))
	{
		return Error;
	}

	TSharedPtr<FJsonObject> Reply = BaseReply(Target);
	if (!Target.HasNavData())
	{
		Reply->SetBoolField(TEXT("valid"), false);
		Reply->SetStringField(TEXT("reason"), Reason::NoNavData);
		return FCortexCommandRouter::Success(Reply);
	}

	FNavLocation ProjectedOrigin;
	if (!Project(Target, Origin, Target.NavData->GetConfig().DefaultQueryExtent, ProjectedOrigin))
	{
		Reply->SetBoolField(TEXT("valid"), false);
		Reply->SetStringField(TEXT("reason"), Reason::NoNavmeshAtPoint);
		return FCortexCommandRouter::Success(Reply);
	}

	for (int32 Attempt = 0; Attempt < MaxSamplingAttempts; ++Attempt)
	{
		FNavLocation Sample;
		const bool bSampled = bNavigableRadius
			? Target.NavSys->GetRandomPointInNavigableRadius(ProjectedOrigin.Location, Radius, Sample, Target.NavData, Target.Filter)
			: Target.NavSys->GetRandomReachablePointInRadius(ProjectedOrigin.Location, Radius, Sample, Target.NavData, Target.Filter);
		// The navigable sampler projects with an unbounded Z, so it can answer from another floor; keep samples inside the circle.
		if (bSampled && FVector::DistXY(Sample.Location, ProjectedOrigin.Location) <= Radius)
		{
			Reply->SetBoolField(TEXT("valid"), true);
			CortexNavParams::SetVector(Reply, TEXT("point"), Sample.Location);
			return FCortexCommandRouter::Success(Reply);
		}
	}

	// The reachable sampler picks whole polygons and rejects points outside the circle, so a small radius on open floor
	// often finds nothing. Fall back to navigable samples and keep the first one a complete path joins to the origin.
	if (!bNavigableRadius)
	{
		for (int32 Attempt = 0; Attempt < MaxSamplingAttempts; ++Attempt)
		{
			FNavLocation Sample;
			if (Target.NavSys->GetRandomPointInNavigableRadius(ProjectedOrigin.Location, Radius, Sample, Target.NavData, Target.Filter)
				&& FVector::DistXY(Sample.Location, ProjectedOrigin.Location) <= Radius
				&& HasCompletePath(Target, ProjectedOrigin.Location, Sample.Location))
			{
				Reply->SetBoolField(TEXT("valid"), true);
				CortexNavParams::SetVector(Reply, TEXT("point"), Sample.Location);
				return FCortexCommandRouter::Success(Reply);
			}
		}
	}

	Reply->SetBoolField(TEXT("valid"), false);
	Reply->SetStringField(TEXT("reason"), Reason::SamplingFailed);
	return FCortexCommandRouter::Success(Reply);
}

FCortexCommandResult FCortexNavQueryOps::TestReachable(UWorld& World, const FString& WorldLabel, const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FVector From;
	FVector To;
	double Radius = 0.0;
	TOptional<FVector> RequestedExtent;
	if (!CortexNavParams::ParseRequiredVector(Params, TEXT("from"), From, Error)
		|| !CortexNavParams::ParseRequiredVector(Params, TEXT("to"), To, Error)
		|| !CortexNavParams::ParseOptionalNonNegativeNumber(Params, TEXT("radius"), 0.0, Radius, Error)
		|| !CortexNavParams::ParseOptionalExtent(Params, TEXT("extent"), RequestedExtent, Error))
	{
		return Error;
	}
	FCortexNavTarget Target;
	if (!FCortexNavTargetResolver::ResolveTarget(World, WorldLabel, Params, Target, Error))
	{
		return Error;
	}

	FPathOutcome Outcome;
	if (Target.HasNavData())
	{
		RunPath(Target, From, To, EffectiveExtent(Target, RequestedExtent), Outcome);
		// An acceptance radius turns "stops short of the goal" into "close enough".
		if (Outcome.bPartial && Radius > 0.0 && Outcome.Points.Num() > 0
			&& FVector::Dist(Outcome.Points.Last(), Outcome.EndProjected) <= Radius)
		{
			Outcome.bReachable = true;
			Outcome.Reason = Reason::WithinRadius;
		}
	}
	else
	{
		MarkNoNavData(Outcome);
	}

	TSharedPtr<FJsonObject> Reply = BaseReply(Target);
	SetPathOutcomeFields(Reply, Outcome);
	return FCortexCommandRouter::Success(Reply);
}
