#include "CortexMetaSoundCommandHandler.h"

#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Operations/CortexMetaSoundAuditionOps.h"
#include "Operations/CortexMetaSoundAuthorOps.h"
#include "Operations/CortexMetaSoundCompileOps.h"
#include "Operations/CortexMetaSoundReadOps.h"

FCortexCommandResult FCortexMetaSoundCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	using namespace CortexMetaSound;

	if (Command == TEXT("create_source"))
	{
		return CreateSource(Params);
	}
	if (Command == TEXT("create_patch"))
	{
		return CreatePatch(Params);
	}
	if (Command == TEXT("get_graph"))
	{
		return GetGraph(Params);
	}
	if (Command == TEXT("add_node"))
	{
		return AddNode(Params);
	}
	if (Command == TEXT("connect"))
	{
		return Connect(Params);
	}
	if (Command == TEXT("set_input"))
	{
		return SetInput(Params);
	}
	if (Command == TEXT("add_graph_input"))
	{
		return AddGraphInput(Params);
	}
	if (Command == TEXT("add_graph_output"))
	{
		return AddGraphOutput(Params);
	}
	if (Command == TEXT("compile"))
	{
		return Compile(Params);
	}
	if (Command == TEXT("audition"))
	{
		return Audition(Params, MoveTemp(DeferredCallback));
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown metasound command: %s"), *Command));
}

TArray<FCortexCommandInfo> FCortexMetaSoundCommandHandler::GetSupportedCommands() const
{
	TArray<FCortexCommandInfo> Commands;

	Commands.Add(
		FCortexCommandInfo{
			TEXT("create_source"),
			TEXT("Create a MetaSound Source from the engine source builder with an explicit output format and one-shot/loop mode, then save it. Mutating.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("New source object or package path"))
			.Optional(TEXT("format"), TEXT("string"), TEXT("mono, stereo, quad, 5.1 or 7.1; default mono"))
			.Optional(TEXT("one_shot"), TEXT("boolean"), TEXT("Create a one-shot source; false creates a looping source. Default true"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the new package to disk; default true"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("create_patch"),
			TEXT("Create a MetaSound Patch from the engine patch builder, then save it. Mutating.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("New patch object or package path"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the new package to disk; default true"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("get_graph"),
			TEXT("Read one page of a MetaSound graph: nodes with pins and literals, edges, graph inputs/outputs, pages and the write fingerprint. Read-only.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("MetaSound source or patch asset path"))
			.Optional(TEXT("page"), TEXT("string"), TEXT("Page name or page GUID; required when the document has more than one page"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_node"),
			TEXT("Add nodes by registered class to one page and apply optional input literals. Mutating; inspect first, pass the current fingerprint; defaults dry_run=false, save=false.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("MetaSound source or patch asset path"))
			.Optional(TEXT("page"), TEXT("string"), TEXT("Page name or page GUID; required when the document has more than one page"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from metasound_cmd get_graph"))
			.Required(TEXT("nodes"), TEXT("array"), TEXT("Nodes to add: {class, inputs?}; class is Namespace.Name[.Variant] or a unique bare class name"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating, dirtying or saving; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("connect"),
			TEXT("Connect node outputs to node inputs on one page. Mutating; inspect first, pass the current fingerprint; defaults dry_run=false, save=false. An input that already has an edge is refused, never silently rewired.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("MetaSound source or patch asset path"))
			.Optional(TEXT("page"), TEXT("string"), TEXT("Page name or page GUID; required when the document has more than one page"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from metasound_cmd get_graph"))
			.Required(TEXT("connections"), TEXT("array"), TEXT("Connections: {from:{node,output}, to:{node,input}}; node is a node GUID or unique node name"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating, dirtying or saving; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("set_input"),
			TEXT("Set node input literals on one page. Mutating; inspect first, pass the current fingerprint; defaults dry_run=false, save=false.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("MetaSound source or patch asset path"))
			.Optional(TEXT("page"), TEXT("string"), TEXT("Page name or page GUID; required when the document has more than one page"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from metasound_cmd get_graph"))
			.Required(TEXT("inputs"), TEXT("array"), TEXT("Inputs: {node, input, value}; value must match the pin data type"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating, dirtying or saving; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_graph_input"),
			TEXT("Add graph inputs with a data type and default literal on one page. Mutating; inspect first, pass the current fingerprint; defaults dry_run=false, save=false.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("MetaSound source or patch asset path"))
			.Optional(TEXT("page"), TEXT("string"), TEXT("Page name or page GUID; required when the document has more than one page"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from metasound_cmd get_graph"))
			.Required(TEXT("inputs"), TEXT("array"), TEXT("Graph inputs: {name, type, default}"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating, dirtying or saving; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_graph_output"),
			TEXT("Add graph outputs with a data type and optional default on one page; a patch needs outputs to be callable. Mutating; inspect first, pass the current fingerprint; defaults dry_run=false, save=false.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("MetaSound source or patch asset path"))
			.Optional(TEXT("page"), TEXT("string"), TEXT("Page name or page GUID; required when the document has more than one page"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from metasound_cmd get_graph"))
			.Required(TEXT("outputs"), TEXT("array"), TEXT("Graph outputs: {name, type, default?}"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating, dirtying or saving; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the mutated package; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("compile"),
			TEXT("Run the structural compile check on one page and return diagnostics with node and pin names. Read-only; it does not build an operator.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("MetaSound source or patch asset path"))
			.Optional(TEXT("page"), TEXT("string"), TEXT("Page name or page GUID; required when the document has more than one page"))
			.Optional(TEXT("diagnostic_limit"), TEXT("number"), TEXT("Maximum diagnostics returned; default 200, max 1000"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("audition"),
			TEXT("Play a MetaSound Source for a bounded window on a real audio component and report whether a generator was created. The compile gate uses the document's default page. Answers after the window; never blocks the game thread.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("MetaSound Source asset path"))
			.Optional(TEXT("seconds"), TEXT("number"), TEXT("Playback window in seconds; default 1.0, max 10"))
			.StrictParams()
	);

	return Commands;
}
