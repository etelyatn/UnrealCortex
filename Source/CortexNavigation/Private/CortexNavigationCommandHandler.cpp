#include "CortexNavigationCommandHandler.h"

#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Operations/CortexNavInfoOps.h"
#include "Operations/CortexNavQueryOps.h"
#include "Operations/CortexNavTarget.h"

FCortexCommandResult FCortexNavigationCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	(void)DeferredCallback;

	using FOp = FCortexCommandResult (*)(UWorld&, const FString&, const TSharedPtr<FJsonObject>&);
	FOp Op = nullptr;
	if (Command == TEXT("get_info"))
	{
		Op = &FCortexNavInfoOps::GetInfo;
	}
	else if (Command == TEXT("project_point"))
	{
		Op = &FCortexNavQueryOps::ProjectPoint;
	}
	else if (Command == TEXT("find_path"))
	{
		Op = &FCortexNavQueryOps::FindPath;
	}
	else if (Command == TEXT("random_point"))
	{
		Op = &FCortexNavQueryOps::RandomPoint;
	}
	else if (Command == TEXT("test_reachable"))
	{
		Op = &FCortexNavQueryOps::TestReachable;
	}
	else
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::UnknownCommand,
			FString::Printf(TEXT("Unknown nav command: %s"), *Command));
	}

	FCortexNavWorld NavWorld;
	FCortexCommandResult Error;
	if (!FCortexNavTargetResolver::ResolveWorld(Params, NavWorld, Error))
	{
		return Error;
	}
	return Op(*NavWorld.World, NavWorld.Label, Params);
}

TArray<FCortexCommandInfo> FCortexNavigationCommandHandler::GetSupportedCommands() const
{
	const FString WorldDescription = TEXT("auto (default: PIE world when active, else editor), editor, or pie");
	const FString AgentDescription = TEXT("Agent name from nav.get_info supported_agents; default is the default nav data");
	const FString FilterDescription = TEXT("UNavigationQueryFilter class: native class name, /Script/ path or Blueprint generated class path; default engine filter");

	TArray<FCortexCommandInfo> Commands;

	Commands.Add(
		FCortexCommandInfo{
			TEXT("get_info"),
			TEXT("Report the navigation system: build state, supported agents, nav data with bounds and populated tile count, and nav bounds volumes with their bounds. Read-only; never builds.")
		}
			.Optional(TEXT("world"), TEXT("string"), WorldDescription)
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("project_point"),
			TEXT("Project a location onto the navmesh. valid=false with reason no_nav_data or no_navmesh_at_point instead of an error. Read-only.")
		}
			.Required(TEXT("point"), TEXT("array"), TEXT("[x, y, z] world location"))
			.Optional(TEXT("extent"), TEXT("array"), TEXT("[x, y, z] search extent, each > 0; default is the agent's default query extent"))
			.Optional(TEXT("agent"), TEXT("string"), AgentDescription)
			.Optional(TEXT("query_filter"), TEXT("string"), FilterDescription)
			.Optional(TEXT("world"), TEXT("string"), WorldDescription)
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("find_path"),
			TEXT("Synchronous navmesh path between two locations (both projected first). reachable is true only for a complete path; partial paths return their points with partial=true. Read-only.")
		}
			.Required(TEXT("start"), TEXT("array"), TEXT("[x, y, z] start location"))
			.Required(TEXT("end"), TEXT("array"), TEXT("[x, y, z] goal location"))
			.Optional(TEXT("extent"), TEXT("array"), TEXT("[x, y, z] projection extent for start/end, each > 0"))
			.Optional(TEXT("agent"), TEXT("string"), AgentDescription)
			.Optional(TEXT("query_filter"), TEXT("string"), FilterDescription)
			.Optional(TEXT("world"), TEXT("string"), WorldDescription)
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("random_point"),
			TEXT("Random navigable point within a horizontal radius of an origin (reachable from the origin unless navigable_radius=true). Not seeded. Read-only.")
		}
			.Required(TEXT("origin"), TEXT("array"), TEXT("[x, y, z] center location"))
			.Required(TEXT("radius"), TEXT("number"), TEXT("Horizontal radius > 0"))
			.Optional(TEXT("navigable_radius"), TEXT("boolean"), TEXT("true: any navigable point in the radius; false (default): a point reachable from the origin"))
			.Optional(TEXT("agent"), TEXT("string"), AgentDescription)
			.Optional(TEXT("query_filter"), TEXT("string"), FilterDescription)
			.Optional(TEXT("world"), TEXT("string"), WorldDescription)
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("test_reachable"),
			TEXT("Reachability and path length between two locations. radius accepts a partial path whose end is within radius of the goal. Read-only.")
		}
			.Required(TEXT("from"), TEXT("array"), TEXT("[x, y, z] start location"))
			.Required(TEXT("to"), TEXT("array"), TEXT("[x, y, z] goal location"))
			.Optional(TEXT("radius"), TEXT("number"), TEXT("Acceptance radius >= 0 for partial paths; default 0"))
			.Optional(TEXT("extent"), TEXT("array"), TEXT("[x, y, z] projection extent for from/to, each > 0"))
			.Optional(TEXT("agent"), TEXT("string"), AgentDescription)
			.Optional(TEXT("query_filter"), TEXT("string"), FilterDescription)
			.Optional(TEXT("world"), TEXT("string"), WorldDescription)
			.StrictParams()
	);

	return Commands;
}
