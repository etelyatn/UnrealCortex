#include "CortexAICommandHandler.h"

#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Operations/CortexAIBlackboardOps.h"
#include "Operations/CortexAIQueryOps.h"
#include "Operations/CortexAITreeReadOps.h"
#include "Operations/CortexAITreeWriteOps.h"

namespace
{
FCortexCommandInfo& AddWriteParams(FCortexCommandInfo& Command)
{
	return Command
		.Optional(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint from get_tree/get_blackboard or a preview; required unless dry_run"))
		.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate and preview without changing the asset"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the package after applying (default false)"));
}

void AddKeyParams(FCortexCommandInfo& Command)
{
	Command
		.Optional(TEXT("base_class"), TEXT("string"), TEXT("Object/Class keys only: allowed base class (name or path)"))
		.Optional(TEXT("enum_type"), TEXT("string"), TEXT("Enum keys only: enum name or path"))
		.Optional(TEXT("description"), TEXT("string"), TEXT("Key description"))
		.Optional(TEXT("category"), TEXT("string"), TEXT("Key category"))
		.Optional(TEXT("instance_synced"), TEXT("boolean"), TEXT("Synchronize the value across blackboard instances"));
}
}

FCortexCommandResult FCortexAICommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	(void)DeferredCallback;

	using FOp = FCortexCommandResult (*)(const TSharedPtr<FJsonObject>&);
	static const TMap<FString, FOp> Ops = {
		{ TEXT("list_trees"), &FCortexAITreeReadOps::List },
		{ TEXT("get_tree"), &FCortexAITreeReadOps::Get },
		{ TEXT("validate"), &FCortexAITreeReadOps::Validate },
		{ TEXT("get_blackboard"), &FCortexAIBlackboardOps::Get },
		{ TEXT("add_key"), &FCortexAIBlackboardOps::AddKey },
		{ TEXT("update_key"), &FCortexAIBlackboardOps::UpdateKey },
		{ TEXT("remove_key"), &FCortexAIBlackboardOps::RemoveKey },
		{ TEXT("add_node"), &FCortexAITreeWriteOps::AddNode },
		{ TEXT("remove_node"), &FCortexAITreeWriteOps::RemoveNode },
		{ TEXT("move_node"), &FCortexAITreeWriteOps::MoveNode },
		{ TEXT("set_node_properties"), &FCortexAITreeWriteOps::SetNodeProperties },
		{ TEXT("list_queries"), &FCortexAIQueryOps::List },
		{ TEXT("get_query"), &FCortexAIQueryOps::Get },
	};

	if (const FOp* Op = Ops.Find(Command))
	{
		return (*Op)(Params.IsValid() ? Params : MakeShared<FJsonObject>().ToSharedPtr());
	}
	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown ai command: %s"), *Command));
}

TArray<FCortexCommandInfo> FCortexAICommandHandler::GetSupportedCommands() const
{
	const FString TreeDescription = TEXT("Behavior Tree asset path");
	const FString BlackboardDescription = TEXT("Blackboard asset path");
	const FString NodeDescription = TEXT("Node id from get_tree");

	TArray<FCortexCommandInfo> Commands;

	auto Read = [&Commands](const TCHAR* Name, const TCHAR* Description) -> FCortexCommandInfo&
	{
		Commands.Add(FCortexCommandInfo{Name, Description});
		return Commands.Last().StrictParams();
	};

	Read(TEXT("list_trees"), TEXT("List Behavior Tree assets. Read-only."))
		.Optional(TEXT("path_filter"), TEXT("string"), TEXT("Content path prefix (default /Game)"))
		.Optional(TEXT("limit"), TEXT("number"), TEXT("Maximum entries (default 200, 0 = all)"));

	Read(TEXT("get_tree"), TEXT("Behavior Tree hierarchy with decorators, services, tasks, key references, node ids and fingerprint. Read-only."))
		.Required(TEXT("asset_path"), TEXT("string"), TreeDescription)
		.Optional(TEXT("node"), TEXT("string"), TEXT("Read only the subtree at this node id"))
		.Optional(TEXT("include_properties"), TEXT("boolean"), TEXT("Include non-default node properties (default true)"));

	Read(TEXT("validate"), TEXT("Check a Behavior Tree for missing classes, node errors, broken key references and runtime/graph drift. Read-only."))
		.Required(TEXT("asset_path"), TEXT("string"), TreeDescription);

	Read(TEXT("get_blackboard"), TEXT("Blackboard keys including inherited ones, parent and fingerprint. Read-only."))
		.Required(TEXT("asset_path"), TEXT("string"), BlackboardDescription);

	{
		FCortexCommandInfo& Command = Read(TEXT("add_key"), TEXT("Add a blackboard key."))
			.Required(TEXT("asset_path"), TEXT("string"), BlackboardDescription)
			.Required(TEXT("name"), TEXT("string"), TEXT("Key name, unique across the blackboard family"))
			.Required(TEXT("key_type"), TEXT("string"), TEXT("Object, Class, Enum, Bool, Int, Float, String, Name, Vector, Rotator, Struct or a UBlackboardKeyType class path"));
		AddKeyParams(Command);
		AddWriteParams(Command);
	}
	{
		FCortexCommandInfo& Command = Read(TEXT("update_key"), TEXT("Change a key's type or metadata; refuses a type that breaks node references unless force."))
			.Required(TEXT("asset_path"), TEXT("string"), BlackboardDescription)
			.Required(TEXT("name"), TEXT("string"), TEXT("Existing key declared in this blackboard"))
			.Optional(TEXT("key_type"), TEXT("string"), TEXT("New key type"))
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Apply even when node references become incompatible"));
		AddKeyParams(Command);
		AddWriteParams(Command);
	}
	{
		FCortexCommandInfo& Command = Read(TEXT("remove_key"), TEXT("Remove a key; refuses with HAS_REFERENCES while tree nodes use it unless force."))
			.Required(TEXT("asset_path"), TEXT("string"), BlackboardDescription)
			.Required(TEXT("name"), TEXT("string"), TEXT("Key declared in this blackboard"))
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Remove even when referenced; references are returned"));
		AddWriteParams(Command);
	}
	{
		FCortexCommandInfo& Command = Read(TEXT("add_node"), TEXT("Add a composite, task, decorator or service node (native or Blueprint class)."))
			.Required(TEXT("asset_path"), TEXT("string"), TreeDescription)
			.Required(TEXT("parent"), TEXT("string"), TEXT("Parent composite id (composite/task), host node id (decorator/service), or root"))
			.Required(TEXT("kind"), TEXT("string"), TEXT("composite, task, decorator or service"))
			.Required(TEXT("class"), TEXT("string"), TEXT("Node class name, /Script/ path or Blueprint asset path"))
			.Optional(TEXT("index"), TEXT("number"), TEXT("Position among siblings (default append)"))
			.Optional(TEXT("properties"), TEXT("object"), TEXT("Node properties to set"));
		AddWriteParams(Command);
	}
	{
		FCortexCommandInfo& Command = Read(TEXT("remove_node"), TEXT("Remove a node and its subtree; returns removed ids and the keys they referenced."))
			.Required(TEXT("asset_path"), TEXT("string"), TreeDescription)
			.Required(TEXT("node"), TEXT("string"), NodeDescription);
		AddWriteParams(Command);
	}
	{
		FCortexCommandInfo& Command = Read(TEXT("move_node"), TEXT("Move or reorder a node with its subtree."))
			.Required(TEXT("asset_path"), TEXT("string"), TreeDescription)
			.Required(TEXT("node"), TEXT("string"), NodeDescription)
			.Required(TEXT("new_parent"), TEXT("string"), TEXT("New parent/host node id or root"))
			.Optional(TEXT("index"), TEXT("number"), TEXT("Position among the new siblings (default append)"));
		AddWriteParams(Command);
	}
	{
		FCortexCommandInfo& Command = Read(TEXT("set_node_properties"), TEXT("Set editable node properties; node root sets BlackboardAsset."))
			.Required(TEXT("asset_path"), TEXT("string"), TreeDescription)
			.Required(TEXT("node"), TEXT("string"), NodeDescription)
			.Required(TEXT("properties"), TEXT("object"), TEXT("Property name to value; blackboard key selectors accept the key name"));
		AddWriteParams(Command);
	}

	Read(TEXT("list_queries"), TEXT("List Environment Query assets. Read-only."))
		.Optional(TEXT("path_filter"), TEXT("string"), TEXT("Content path prefix (default /Game)"))
		.Optional(TEXT("limit"), TEXT("number"), TEXT("Maximum entries (default 200, 0 = all)"));

	Read(TEXT("get_query"), TEXT("Environment Query options: generator, tests (including disabled ones), scoring and contexts. Read-only."))
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Environment Query asset path"));

	return Commands;
}
