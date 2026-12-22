#include "CortexCustomizableObjectCommandHandler.h"

#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Operations/CortexCOBakeOps.h"
#include "Operations/CortexCOCompileOps.h"
#include "Operations/CortexCOCreateOps.h"
#include "Operations/CortexCOGraphAuthorOps.h"
#include "Operations/CortexCOGraphReadOps.h"
#include "Operations/CortexCOInstanceOps.h"
#include "Operations/CortexCOJobs.h"
#include "Operations/CortexCONodeTypeOps.h"

FCortexCustomizableObjectCommandHandler::FCortexCustomizableObjectCommandHandler()
	: JobRegistry(MakeShared<CortexCO::FCortexCOJobRegistry>())
{
}

FCortexCustomizableObjectCommandHandler::~FCortexCustomizableObjectCommandHandler()
{
	Shutdown();
}

void FCortexCustomizableObjectCommandHandler::Shutdown()
{
	if (JobRegistry.IsValid())
	{
		JobRegistry->Clear();
	}
}

FCortexCommandResult FCortexCustomizableObjectCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	(void)DeferredCallback;

	if (Command == TEXT("list_instances"))
	{
		return CortexCO::ListInstances(Params);
	}
	if (Command == TEXT("get_instance"))
	{
		return CortexCO::GetInstance(Params);
	}
	if (Command == TEXT("set_parameter"))
	{
		return CortexCO::SetParameter(Params);
	}
	if (Command == TEXT("list_parameters"))
	{
		return CortexCO::ListParameters(Params);
	}
	if (Command == TEXT("set_instance_state"))
	{
		return CortexCO::SetInstanceState(Params);
	}
	if (Command == TEXT("create_object"))
	{
		return CortexCO::CreateObject(Params);
	}
	if (Command == TEXT("create_instance"))
	{
		return CortexCO::CreateInstance(Params);
	}
	if (Command == TEXT("list_node_types"))
	{
		return CortexCO::ListNodeTypes(Params);
	}
	if (Command == TEXT("remove_node"))
	{
		return CortexCO::RemoveNode(Params);
	}
	if (Command == TEXT("move_node"))
	{
		return CortexCO::MoveNode(Params);
	}
	if (Command == TEXT("update_instance"))
	{
		return CortexCO::UpdateInstance(Params, *JobRegistry);
	}
	if (Command == TEXT("bake"))
	{
		return CortexCO::Bake(Params, *JobRegistry);
	}
	if (Command == TEXT("get_graph"))
	{
		return CortexCO::GetGraph(Params);
	}
	if (Command == TEXT("add_node"))
	{
		return CortexCO::AddNode(Params);
	}
	if (Command == TEXT("link"))
	{
		return CortexCO::Link(Params);
	}
	if (Command == TEXT("set_node_props"))
	{
		return CortexCO::SetNodeProps(Params);
	}
	if (Command == TEXT("compile"))
	{
		return CortexCO::Compile(Params, *JobRegistry);
	}
	if (Command == TEXT("get_job"))
	{
		FString JobId;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("job_id"), JobId) || JobId.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("job_id is required"));
		}
		TSharedPtr<CortexCO::FCortexCOJob> Job = JobRegistry->FindJob(JobId);
		if (!Job.IsValid())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::JobNotFound,
				FString::Printf(TEXT("Job was not found: %s"), *JobId));
		}

		FString Field;
		if (Params->HasField(TEXT("field")))
		{
			if (!Params->TryGetStringField(TEXT("field"), Field) || Field.IsEmpty())
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("field must be a non-empty string"));
			}
		}
		int32 Offset = 0;
		int32 Limit = 50;
		if (Params->HasField(TEXT("offset")))
		{
			double Number = 0.0;
			if (!Params->TryGetNumberField(TEXT("offset"), Number) || FMath::FloorToDouble(Number) != Number
				|| Number < 0 || Number > MAX_int32)
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("offset must be a non-negative integer"));
			}
			Offset = static_cast<int32>(Number);
		}
		if (Params->HasField(TEXT("limit")))
		{
			double Number = 0.0;
			if (!Params->TryGetNumberField(TEXT("limit"), Number) || FMath::FloorToDouble(Number) != Number
				|| Number < 1 || Number > 200)
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("limit must be an integer between 1 and 200"));
			}
			Limit = static_cast<int32>(Number);
		}

		if (Field.IsEmpty())
		{
			return FCortexCommandRouter::Success(CortexCO::BuildJobSummary(*Job));
		}
		TSharedPtr<FJsonObject> Page;
		FString PageErrorCode;
		FString PageError;
		if (!CortexCO::BuildJobFieldPage(*Job, Field, Offset, Limit, Page, PageErrorCode, PageError))
		{
			return FCortexCommandRouter::Error(PageErrorCode, PageError);
		}
		return FCortexCommandRouter::Success(Page);
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown customizable_object command: %s"), *Command));
}

TArray<FCortexCommandInfo> FCortexCustomizableObjectCommandHandler::GetSupportedCommands() const
{
	TArray<FCortexCommandInfo> Commands;

	Commands.Add(
		FCortexCommandInfo{
			TEXT("list_instances"),
			TEXT("List CustomizableObjectInstance assets from the Asset Registry, sorted by asset path with a native limit/offset page. Read-only.")
		}
			.Optional(TEXT("path_filter"), TEXT("string"), TEXT("Mounted content path to search recursively; default /Game"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Page size 1..200; default 200"))
			.Optional(TEXT("offset"), TEXT("number"), TEXT("Page offset; default 0"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("get_instance"),
			TEXT("Read one CustomizableObjectInstance: owning object, compile state, stored/effective parameters with types, allowed options and values, and generated components. Read-only.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("CustomizableObjectInstance asset path"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Parameter page size 1..200; default 100"))
			.Optional(TEXT("offset"), TEXT("number"), TEXT("Parameter page offset; default 0"))
			.Optional(TEXT("parameter"), TEXT("string"), TEXT("Select one parameter by name"))
			.Optional(TEXT("option_offset"), TEXT("number"), TEXT("Enum option page offset; default 0"))
			.Optional(TEXT("option_limit"), TEXT("number"), TEXT("Enum option page size 1..200; default 200"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("set_parameter"),
			TEXT("Validate and write one instance parameter with readback (bool, enum, float, color, texture, skeletal mesh, material, transform {location,rotation,scale}, projector {position,direction,up,scale,angle,type?}, instanced_struct {struct fields as a JSON object; omitted fields keep their stored value, unknown fields are refused}). Invalid options are refused with INVALID_OPTION (and the rejected attempt is reported by the next update_instance); multidimensional parameters are refused with UNSUPPORTED_OPERATION. Mutating; save defaults to false.")
		}
			.Required(TEXT("instance"), TEXT("string"), TEXT("CustomizableObjectInstance asset path"))
			.Required(TEXT("name"), TEXT("string"), TEXT("Parameter name"))
			.Required(TEXT("value"), TEXT("any"), TEXT("Parameter value in its JSON representation"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the instance package after the write; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("update_instance"),
			TEXT("Validate/apply optional parameter values (invalid ones are reported in ignored, never applied), validate the stored descriptor, then regenerate the instance asynchronously and return a job_id pollable with get_job.")
		}
			.Required(TEXT("instance"), TEXT("string"), TEXT("CustomizableObjectInstance asset path"))
			.Optional(TEXT("parameters"), TEXT("object"), TEXT("Map of parameter name -> JSON value to apply before updating"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the instance package after applying valid values; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("bake"),
			TEXT("Bake an instance to real assets asynchronously and return a job_id. save must be literally true unless dry_run is true; packages written are reported by get_job. Skeletal-mesh output only (UE 5.8 has no static-mesh bake).")
		}
			.Required(TEXT("instance"), TEXT("string"), TEXT("CustomizableObjectInstance asset path"))
			.Required(TEXT("output_path"), TEXT("string"), TEXT("Writable long package folder, e.g. /Game/Baked/Character"))
			.Optional(TEXT("options"), TEXT("object"), TEXT("{generate_constant_material_instances?, replace_restricted_characters?, prefixes?: {skeletal_mesh, skeleton, physics_asset, texture, material, material_instance, material_dynamic_instance, material_constant_instance}} each prefix [A-Za-z0-9_]+; effective values are reported as bake_options"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Must be literally true to bake; absent/false returns SAVE_REQUIRED. dry_run does not require it"))
			.Optional(TEXT("base_name"), TEXT("string"), TEXT("Asset base name; default the instance asset name"))
			.Optional(TEXT("export_all_resources"), TEXT("boolean"), TEXT("Export all resources rather than only used ones; default false"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without saving or starting a job; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("get_graph"),
			TEXT("Read a CustomizableObject graph: a native limit/offset page of nodes with pins, links, groups, graph parameters and the whole-graph fingerprint. Supports node selection with pin paging and independent link paging. Read-only.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("CustomizableObject asset path"))
			.Optional(TEXT("include_properties"), TEXT("boolean"), TEXT("Include top-level editable node properties; default false"))
			.Optional(TEXT("include_pins"), TEXT("boolean"), TEXT("Include node pins; default true"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Node page size 1..200; default 50"))
			.Optional(TEXT("offset"), TEXT("number"), TEXT("Node page offset; default 0"))
			.Optional(TEXT("node"), TEXT("string"), TEXT("Select one node by its exposed name; ignores node offset/limit"))
			.Optional(TEXT("pin_offset"), TEXT("number"), TEXT("Selected node pin offset; default 0"))
			.Optional(TEXT("pin_limit"), TEXT("number"), TEXT("Per-node pin page size 1..200; default 100"))
			.Optional(TEXT("link_offset"), TEXT("number"), TEXT("Output-node link page offset; default 0"))
			.Optional(TEXT("link_limit"), TEXT("number"), TEXT("Output-node link page size 1..200; default 100"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("add_node"),
			TEXT("Add one node to a graph by node_type (a configured editor-menu entry from list_node_types) or by class (self-initializing classes only), optionally wiring its Object output into an Object Group; guarded by expected_fingerprint. Exactly one of class/node_type. dry_run validates without mutating; save defaults to false.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("CustomizableObject asset path"))
			.Optional(TEXT("class"), TEXT("string"), TEXT("Short class name or /Script/Module.Class of a non-abstract CustomizableObject node that needs no configuration"))
			.Optional(TEXT("node_type"), TEXT("string"), TEXT("Menu id returned by list_node_types; instantiates the engine's configured template"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from get_graph"))
			.Optional(TEXT("group"), TEXT("string"), TEXT("NodeName of an Object Group node to link the new node into"))
			.Optional(TEXT("position"), TEXT("array"), TEXT("Optional [x, y] graph position"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the Customizable Object package; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("link"),
			TEXT("Link one output pin to one input pin using exposed addresses Node.Pin[#k]; refuses silent rewiring unless replace_existing is true. Guarded by expected_fingerprint; dry_run validates, save defaults to false.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("CustomizableObject asset path"))
			.Required(TEXT("from"), TEXT("string"), TEXT("Output pin address Node.Pin[#k]"))
			.Required(TEXT("to"), TEXT("string"), TEXT("Input pin address Node.Pin[#k]"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from get_graph"))
			.Optional(TEXT("replace_existing"), TEXT("boolean"), TEXT("Allow breaking existing links reported as LINK_WOULD_REPLACE; default false"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the Customizable Object package; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("set_node_props"),
			TEXT("Edit safe reflected editable properties and/or editable pin names of one node in a guarded transaction. Group renames update same-CO root states or refuse CROSS_ASSET_EDIT. dry_run validates; save defaults to false.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("CustomizableObject asset path"))
			.Required(TEXT("node"), TEXT("string"), TEXT("NodeName from get_graph"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from get_graph"))
			.Optional(TEXT("props"), TEXT("object"), TEXT("Map of node property path -> JSON value"))
			.Optional(TEXT("pin_names"), TEXT("object"), TEXT("Map of exposed pin name -> editable name text"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the Customizable Object package; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("compile"),
			TEXT("Enqueue an asynchronous compile of a CustomizableObject (or its owning root) and return a job_id immediately; poll get_job for status and diagnostics. Optional options override the object's compilation settings; the applied values are reported as compile_options. Mutating (compiled data).")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("CustomizableObject asset path"))
			.Optional(TEXT("options"), TEXT("object"), TEXT("{optimization_level 0..2, texture_compression none|fast|high_quality, embedded_data_bytes_limit, min_disk_mips 0..16, gather_references (also writes ReferencedObjects on the asset)}"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("create_object"),
			TEXT("Create a CustomizableObject with its factory graph (base Object node). Refuses existing or non-writable targets. Not undoable; save defaults to false.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("New asset long package path, e.g. /Game/Characters/CO_Hero"))
			.Optional(TEXT("root_object_name"), TEXT("string"), TEXT("Name of the base Object node (the root object's exposed name)"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the new package; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("create_instance"),
			TEXT("Create a CustomizableObjectInstance owned by an existing CustomizableObject; parameters resolve once the object is compiled. Not undoable; save defaults to false and requires the owning object to be saved.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("New asset long package path, e.g. /Game/Characters/CO_Hero_Inst"))
			.Required(TEXT("customizable_object"), TEXT("string"), TEXT("Owning CustomizableObject asset path"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the new package; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("list_node_types"),
			TEXT("List the node types the editor menu offers for a graph, including configured variants (for example one Switch per pin type), with a native limit/offset page. Use node_type with add_node. recommended_only:false also lists concrete classes that have no menu entry. Read-only.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("CustomizableObject asset path"))
			.Optional(TEXT("recommended_only"), TEXT("boolean"), TEXT("Only editor-menu entries; default true"))
			.Optional(TEXT("search"), TEXT("string"), TEXT("Case-insensitive substring of class, title, category or node_type"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Page size 1..200; default 50"))
			.Optional(TEXT("offset"), TEXT("number"), TEXT("Page offset; default 0"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("remove_node"),
			TEXT("Remove one node and every link to it using the editor's delete sequence; guarded by expected_fingerprint and undoable. Also edits other nodes that refer to it: Import nodes of a removed Export are cleared (removed.cleared_imports) and a removed mesh section's tag is dropped from modifiers' RequiredTags (removed.cleared_tags; kept and reported in removed.kept_tags for modifiers that require all their tags). Refuses the base Object node and nodes other CustomizableObjects reference, including by modifier tag (CROSS_ASSET_EDIT). dry_run reports what would be removed; save defaults to false.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("CustomizableObject asset path"))
			.Required(TEXT("node"), TEXT("string"), TEXT("NodeName from get_graph"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from get_graph"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the Customizable Object package; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("move_node"),
			TEXT("Set a node's graph position and/or re-link its Object output into an Object Group (parent); every other link on that output is broken and reported in unlinked. Refuses re-parenting the base Object node and cycles (its position can be moved). Guarded by expected_fingerprint; dry_run validates; save defaults to false.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("CustomizableObject asset path"))
			.Required(TEXT("node"), TEXT("string"), TEXT("NodeName from get_graph"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Fingerprint object from get_graph"))
			.Optional(TEXT("position"), TEXT("array"), TEXT("New [x, y] graph position"))
			.Optional(TEXT("parent"), TEXT("string"), TEXT("NodeName of an Object Group whose Objects pin receives the node's Object output"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate without mutating; default false"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the Customizable Object package; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("list_parameters"),
			TEXT("List the compiled parameters of a CustomizableObject: name, type, default, enum options, allowed asset class, multidimensional. OBJECT_NOT_COMPILED until compiled. Read-only.")
		}
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("CustomizableObject asset path"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Parameter page size 1..200; default 100"))
			.Optional(TEXT("offset"), TEXT("number"), TEXT("Parameter page offset; default 0"))
			.Optional(TEXT("parameter"), TEXT("string"), TEXT("Select one parameter by name"))
			.Optional(TEXT("option_offset"), TEXT("number"), TEXT("Enum option page offset; default 0"))
			.Optional(TEXT("option_limit"), TEXT("number"), TEXT("Enum option page size 1..200; default 200"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("set_instance_state"),
			TEXT("Set the CustomizableObject state an instance will be generated into; the state must exist in the compiled object (INVALID_VALUE lists allowed). Undoable; run update_instance afterwards. save defaults to false.")
		}
			.Required(TEXT("instance"), TEXT("string"), TEXT("CustomizableObjectInstance asset path"))
			.Required(TEXT("state"), TEXT("string"), TEXT("State name"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the instance package after the write; default false"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("get_job"),
			TEXT("Poll a compile/update/bake job. Without field returns a compact scalar summary plus counts (and a bounded compile diagnostics preview); with field returns a native limit/offset page of diagnostics, saved_packages, applied, ignored or components. Read-only.")
		}
			.Required(TEXT("job_id"), TEXT("string"), TEXT("Job handle returned by compile, update_instance or bake"))
			.Optional(TEXT("field"), TEXT("string"), TEXT("diagnostics, saved_packages, applied, ignored or components"))
			.Optional(TEXT("offset"), TEXT("number"), TEXT("Field page offset; default 0"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Field page size 1..200; default 50"))
			.StrictParams()
	);

	return Commands;
}
