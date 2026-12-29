#include "CortexBPCommandHandler.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "Operations/CortexBPAssetOps.h"
#include "Operations/CortexBPAnalysisOps.h"
#include "Operations/CortexBPCleanupOps.h"
#include "Operations/CortexBPChangeVariableTypeOps.h"
#include "Operations/CortexBPClassDefaultsOps.h"
#include "Operations/CortexBPVariableReferencesOps.h"
#include "Operations/CortexBPCompileAllOps.h"
#include "Operations/CortexBPMigrationExportOps.h"
#include "Operations/CortexBPCompareOps.h"
#include "Operations/CortexBPComponentOps.h"
#include "Operations/CortexBPGraphCleanupOps.h"
#include "Operations/CortexBPAdoptMemberOps.h"
#include "Operations/CortexBPAdoptSCSOps.h"
#include "Operations/CortexBPSwapSCSClassOps.h"
#include "Operations/CortexBPGraphMetricsOps.h"
#include "CortexRedirectorOps.h"
#include "Operations/CortexBPReparentOps.h"
#include "Operations/CortexBPRenameMemberOps.h"
#include "Operations/CortexBPSearchOps.h"
#include "Operations/CortexBPStructureOps.h"
#include "Operations/CortexBPSnapshotOps.h"
#include "Operations/CortexBPTextInventoryOps.h"
#include "Operations/CortexBPTimelineOps.h"
#include "Operations/CortexBPClassSettingsOps.h"
#include "Operations/CortexBPReplaceInterfaceOps.h"
#include "Operations/CortexBPGuardedRun.h"
#include "CortexAssetMutationGuard.h"
#include "Engine/Blueprint.h"

namespace
{
bool RejectBlockedBlueprintMutation(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
{
	FString AssetPath;
	if (!Params.IsValid()
		|| (!Params->TryGetStringField(TEXT("asset_path"), AssetPath)
			&& !Params->TryGetStringField(TEXT("source_path"), AssetPath)
			&& !Params->TryGetStringField(TEXT("blueprint_path"), AssetPath)))
	{
		return false;
	}
	FCortexAssetBlockInfo BlockInfo;
	if (FCortexAssetMutationGuard::GetPathBlockInfo(AssetPath, BlockInfo))
	{
		// A blocked mutation is refused before the asset loads: nothing is saved.
		const bool bClearable = FCortexBPGuardedRun::IsBlockClearableWithoutReload(BlockInfo);
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetBoolField(TEXT("saved"), false);
		Details->SetBoolField(TEXT("blocked"), true);
		Details->SetStringField(TEXT("block_reason"), BlockInfo.Reason);
		Details->SetBoolField(TEXT("block_clearable_without_reload"), bClearable);
		TArray<TSharedPtr<FJsonValue>> FailedChecks;
		for (const FString& Check : BlockInfo.FailedChecks)
		{
			FailedChecks.Add(MakeShared<FJsonValueString>(Check));
		}
		Details->SetArrayField(TEXT("failed_checks"), FailedChecks);
		TArray<TSharedPtr<FJsonValue>> NextActions;
		NextActions.Add(MakeShared<FJsonValueString>(bClearable
			? TEXT("Clear the block without reloading with blueprint_cmd clear_recovery_block; it re-verifies the recorded pre-call state and refuses on any difference.")
			: TEXT("Reload the package with core.reload_asset (discards unsaved edits on that package) or close and reopen the asset; the block cannot be cleared without a reload.")));
		Details->SetArrayField(TEXT("next_actions"), NextActions);
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Asset is blocked after failed recovery: %s"), *BlockInfo.Reason), Details);
		return true;
	}
	return false;
}
}

FCortexCommandResult FCortexBPCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	(void)DeferredCallback;

	const bool bReadOnly = Command == TEXT("list") || Command == TEXT("get_info")
		|| Command == TEXT("get_class_defaults") || Command == TEXT("list_inherited_properties")
		|| Command == TEXT("list_settable_defaults") || Command == TEXT("list_scs_components")
		|| Command == TEXT("analyze_for_migration") || Command == TEXT("compare_blueprints")
		|| Command == TEXT("search") || Command == TEXT("find_variable_references") || Command == TEXT("graph_metrics") || Command == TEXT("export_text_inventory")
		|| Command == TEXT("export_snapshot") || Command == TEXT("compare_snapshots")
		|| Command == TEXT("get_timeline");
	// clear_recovery_block is the one mutating command allowed on a blocked asset: it re-verifies the recorded
	// pre-call state before lifting the block and refuses on any difference.
	const bool bBlockExempt = bReadOnly || Command == TEXT("clear_recovery_block");
	if (!bBlockExempt)
	{
		FCortexCommandResult GuardError;
		if (RejectBlockedBlueprintMutation(Params, GuardError)) return GuardError;
	}
	FCortexCommandResult Result = ExecuteCommand(Command, Params);
	if (bReadOnly)
	{
		FCortexEditorUtils::AddRedirectorProvenance(Params, Result);
	}
	return Result;
}

FCortexCommandResult FCortexBPCommandHandler::ExecuteCommand(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params)
{
	if (Command == TEXT("clear_recovery_block"))
	{
		return FCortexBPGuardedRun::ClearRecoveryBlock(Params);
	}
	if (Command == TEXT("create"))
	{
		return FCortexBPAssetOps::Create(Params);
	}

	if (Command == TEXT("list"))
	{
		return FCortexBPAssetOps::List(Params);
	}

	if (Command == TEXT("get_info"))
	{
		return FCortexBPAssetOps::GetInfo(Params);
	}

	if (Command == TEXT("delete"))
	{
		return FCortexBPAssetOps::Delete(Params);
	}

	if (Command == TEXT("duplicate"))
	{
		return FCortexBPAssetOps::Duplicate(Params);
	}

	if (Command == TEXT("compile"))
	{
		return FCortexBPAssetOps::Compile(Params);
	}

	if (Command == TEXT("save"))
	{
		return FCortexBPAssetOps::Save(Params);
	}

	if (Command == TEXT("rename"))
	{
		return FCortexBPAssetOps::Rename(Params);
	}

	// Structure operations
	if (Command == TEXT("add_variable"))
	{
		return FCortexBPStructureOps::AddVariable(Params);
	}

	if (Command == TEXT("remove_variable"))
	{
		return FCortexBPStructureOps::RemoveVariable(Params);
	}

	if (Command == TEXT("change_variable_type"))
	{
		return FCortexBPChangeVariableTypeOps::Execute(Params);
	}

	if (Command == TEXT("add_function"))
	{
		return FCortexBPStructureOps::AddFunction(Params);
	}

	if (Command == TEXT("add_function_override"))
	{
		return FCortexBPStructureOps::AddFunctionOverride(Params);
	}

	if (Command == TEXT("remove_graph"))
	{
		return FCortexBPStructureOps::RemoveGraph(Params);
	}

	if (Command == TEXT("get_class_defaults"))
	{
		return FCortexBPClassDefaultsOps::GetClassDefaults(Params);
	}

	if (Command == TEXT("list_inherited_properties"))
	{
		return FCortexBPClassDefaultsOps::ListInheritedProperties(Params);
	}

	if (Command == TEXT("list_settable_defaults"))
	{
		return FCortexBPClassDefaultsOps::ListSettableDefaults(Params);
	}

	if (Command == TEXT("set_class_defaults"))
	{
		return FCortexBPClassDefaultsOps::SetClassDefaults(Params);
	}

	if (Command == TEXT("configure_timeline"))
	{
		return FCortexBPTimelineOps::ConfigureTimeline(Params);
	}

	if (Command == TEXT("get_timeline"))
	{
		return FCortexBPTimelineOps::GetTimeline(Params);
	}

	if (Command == TEXT("extract_timeline_curve"))
	{
		return FCortexBPTimelineOps::ExtractTimelineCurve(Params);
	}

	if (Command == TEXT("set_component_defaults"))
	{
		return FCortexBPComponentOps::SetComponentDefaults(Params);
	}

	if (Command == TEXT("list_scs_components"))
	{
		return FCortexBPComponentOps::ListSCSComponents(Params);
	}

	if (Command == TEXT("add_scs_component"))
	{
		return FCortexBPComponentOps::AddSCSComponent(Params);
	}

	if (Command == TEXT("analyze_for_migration"))
	{
		return FCortexBPAnalysisOps::AnalyzeForMigration(Params);
	}

	if (Command == TEXT("graph_metrics"))
	{
		return FCortexBPGraphMetricsOps::GraphMetrics(Params);
	}

	if (Command == TEXT("cleanup_migration"))
	{
		return FCortexBPCleanupOps::CleanupMigration(Params);
	}

	if (Command == TEXT("remove_scs_component"))
	{
		return FCortexBPCleanupOps::RemoveSCSComponent(Params);
	}

	if (Command == TEXT("rename_scs_component"))
	{
		return FCortexBPCleanupOps::RenameSCSComponent(Params);
	}

	if (Command == TEXT("recompile_dependents"))
	{
		return FCortexBPCleanupOps::RecompileDependents(Params);
	}

	if (Command == TEXT("fixup_redirectors"))
	{
		return FCortexRedirectorOps::FixupRedirectors(Params);
	}

	if (Command == TEXT("compare_blueprints"))
	{
		return FCortexBPCompareOps::CompareBlueprints(Params);
	}

	if (Command == TEXT("delete_orphaned_nodes"))
	{
		return FCortexBPGraphCleanupOps::DeleteOrphanedNodes(Params);
	}

	if (Command == TEXT("search"))
	{
		return FCortexBPSearchOps::Search(Params);
	}

	if (Command == TEXT("find_variable_references"))
	{
		return FCortexBPVariableReferencesOps::FindVariableReferences(Params);
	}

	if (Command == TEXT("export_text_inventory"))
	{
		return FCortexBPTextInventoryOps::ExportTextInventory(Params);
	}

	if (Command == TEXT("export_snapshot"))
	{
		return FCortexBPSnapshotOps::ExportSnapshot(Params);
	}

	if (Command == TEXT("compare_snapshots"))
	{
		return FCortexBPSnapshotOps::CompareSnapshots(Params);
	}

	if (Command == TEXT("compile_all"))
	{
		return FCortexBPCompileAllOps::CompileAll(Params);
	}

	if (Command == TEXT("export_migration_analysis"))
	{
		return FCortexBPMigrationExportOps::ExportMigrationAnalysis(Params);
	}

	if (Command == TEXT("reparent"))
	{
		return FCortexBPReparentOps::Execute(Params);
	}

	if (Command == TEXT("rename_member"))
	{
		return FCortexBPRenameMemberOps::Execute(Params);
	}

	if (Command == TEXT("adopt_native_member"))
	{
		return FCortexBPAdoptMemberOps::Execute(Params);
	}

	if (Command == TEXT("adopt_scs_into_native"))
	{
		return FCortexBPAdoptSCSOps::Execute(Params);
	}

	if (Command == TEXT("swap_scs_component_class"))
	{
		return FCortexBPSwapSCSClassOps::Execute(Params);
	}

	if (Command == TEXT("add_interface"))
	{
		return FCortexBPClassSettingsOps::AddInterface(Params);
	}

	if (Command == TEXT("remove_interface"))
	{
		return FCortexBPClassSettingsOps::RemoveInterface(Params);
	}

	if (Command == TEXT("replace_interface"))
	{
		return FCortexBPReplaceInterfaceOps::Execute(Params);
	}

	if (Command == TEXT("set_tick_settings"))
	{
		return FCortexBPClassSettingsOps::SetTickSettings(Params);
	}

	if (Command == TEXT("set_replication_settings"))
	{
		return FCortexBPClassSettingsOps::SetReplicationSettings(Params);
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown bp command: %s"), *Command)
	);
}

TArray<FCortexCommandInfo> FCortexBPCommandHandler::GetSupportedCommands() const
{
	TArray<FCortexCommandInfo> Commands;

	Commands.Add({TEXT("create"), TEXT("Create a new Blueprint asset")});
	Commands.Last()
		.Required(TEXT("name"), TEXT("string"), TEXT("Blueprint asset name"))
		.Required(TEXT("path"), TEXT("string"), TEXT("Destination content path"))
		.Optional(TEXT("type"), TEXT("string"), TEXT("Actor, Component, Widget, Interface or FunctionLibrary; required without parent_class"))
		.Optional(TEXT("parent_class"), TEXT("string"), TEXT("Parent class name or path; when given it decides the parent and type is not needed"));
	Commands.Add(FCortexCommandInfo{TEXT("list"), TEXT("List Blueprint assets")}
		.Optional(TEXT("path"), TEXT("string"), TEXT("Optional content path filter"))
		.Optional(TEXT("type"), TEXT("string"),
			TEXT("Optional Blueprint type filter (case-insensitive): Interface, FunctionLibrary, MacroLibrary, AnimBlueprint, EditorUtility, Widget, Component, Actor, Object, Unknown"))
		.Optional(TEXT("exclude_types"), TEXT("array"),
			TEXT("Optional array of Blueprint types to omit (same vocabulary as type); combines with type"))
		.Optional(TEXT("name_filter"), TEXT("string"),
			TEXT("Optional case-insensitive substring of the Blueprint asset name; combines with path, type and exclude_types")));
	Commands.Add(FCortexCommandInfo{TEXT("get_info"), TEXT("Get Blueprint info: variables, functions, graphs and interfaces (the interfaces this Blueprint itself implements: {name, path, is_blueprint, implementation_graphs}; interfaces inherited from the parent are not listed). Widget Blueprints also carry the UMG compiler's tick prediction: tick_frequency (Auto|Never), tick_prediction (WontTick|OnDemand|WillTick) and tick_prediction_reason (empty, or Script|Native|Anim|Latent from the last compile); graph_metrics.has_tick only measures Blueprint Tick events")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("include_inherited"), TEXT("boolean"), TEXT("Include inherited C++ functions (default: false)"))
		.Optional(TEXT("compact"), TEXT("boolean"), TEXT("Omit empty inputs/outputs arrays (default: true); source is emitted when inherited functions are listed")));
	Commands.Add(FCortexCommandInfo{TEXT("delete"), TEXT("Delete a Blueprint asset")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("force"), TEXT("boolean"), TEXT("Delete without additional confirmation")));
	Commands.Add(FCortexCommandInfo{TEXT("duplicate"), TEXT("Duplicate a Blueprint asset")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Source Blueprint asset path"))
		.Required(TEXT("new_name"), TEXT("string"), TEXT("New Blueprint asset name"))
		.Required(TEXT("new_path"), TEXT("string"), TEXT("Destination content path")));
	Commands.Add(FCortexCommandInfo{TEXT("compile"), TEXT("Compile a Blueprint, or a batch of Blueprints with items. Single-target mode requires asset_path; batch mode takes items[{target, expected_fingerprint?}] and no asset_path")}
		.Optional(TEXT("asset_path"), TEXT("string"), TEXT("Single-target Blueprint asset path; required unless items is used"))
		.OptionalBatchItems(TEXT("Batch items, each {target: Blueprint asset path, expected_fingerprint?: object}; mutually exclusive with single-target mode"), TEXT("asset_path"))
		.OptionalExpectedFingerprint());
	Commands.Add(FCortexCommandInfo{TEXT("save"), TEXT("Save a Blueprint, or a batch of Blueprints with items. Single-target mode requires asset_path; batch mode takes items[{target, expected_fingerprint?}] and no asset_path")}
		.Optional(TEXT("asset_path"), TEXT("string"), TEXT("Single-target Blueprint asset path; required unless items is used"))
		.OptionalBatchItems(TEXT("Batch items, each {target: Blueprint asset path, expected_fingerprint?: object}; mutually exclusive with single-target mode"), TEXT("asset_path"))
		.OptionalExpectedFingerprint());
	Commands.Add(FCortexCommandInfo{TEXT("rename"), TEXT("Rename/move a Blueprint asset")}
		.Required(TEXT("source_path"), TEXT("string"), TEXT("Source Blueprint asset path"))
		.Required(TEXT("dest_path"), TEXT("string"), TEXT("Destination Blueprint asset path")));
	Commands.Add(FCortexCommandInfo{TEXT("add_variable"), TEXT("Add a variable to a Blueprint")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("name"), TEXT("string"), TEXT("Variable name"))
		.Required(TEXT("type"), TEXT("string"), TEXT("Variable type"))
		.Optional(TEXT("default_value"), TEXT("string"), TEXT("Optional default value"))
		.Optional(TEXT("is_exposed"), TEXT("boolean"), TEXT("Make the variable Instance Editable"))
		.Optional(TEXT("category"), TEXT("string"), TEXT("Variable category")));
	Commands.Add(FCortexCommandInfo{TEXT("remove_variable"),
		TEXT("Remove a Blueprint variable or event dispatcher on the guarded-run skeleton: a dry_run that lists the referencing nodes and the SaveGame findings, a stale-write fingerprint, an explicit compile/save and a fail-closed readback. Refuses MEMBER_REFERENCED while a get/set node or dispatcher binding names the member unless remove_referencing_nodes removes the nodes with it, and POTENTIAL_DATA_LOSS for a SaveGame variable until acknowledged_losses carries its save_game:<variable> keys. An event dispatcher is a multicast-delegate variable: its signature graph is conformed away by the requested compile, and its binding/call nodes are listed first as references")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("name"), TEXT("string"), TEXT("Variable or event dispatcher name"))
		.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("true = report the reference list and SaveGame findings, mutate and dirty nothing (default false)"))
		.OptionalExpectedFingerprint(TEXT("Stale-write guard {graph_authoring_version, migration_state_version, graph_authoring_hash, migration_state_hash}; pass a dry run's fingerprint_before as returned"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the removal (default false; required for save)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the package after a verified result (default false; requires compile)"))
		.Optional(TEXT("remove_referencing_nodes"), TEXT("boolean"), TEXT("Remove the graph nodes that name the variable or dispatcher together with it (default false = refuse)"))
		.Optional(TEXT("acknowledged_losses"), TEXT("array"), TEXT("Exactly the required_acknowledgment keys of a SaveGame variable (save_game:<variable>)"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("change_variable_type"),
		TEXT("Change the type of a member variable this Blueprint declares and reconstruct every get/set node that names it, on the guarded-run skeleton: a dry_run that lists the referencing nodes, the links that would stop being connectable and the SaveGame findings, a stale-write fingerprint, one transaction, one compile and a fail-closed readback. Objects whose class derives from AActor keep the no-default-edit flag the editor sets; a bool transition refreshes the display name; the old default is reset (default_value_before reports it). Refuses INVALID_OPERATION for an inherited/native property or SCS component variable, a dispatcher/delegate, other Blueprints that reference the variable (child get/set pins would keep the old type) and any link invalidated by the new type (invalid_links); POTENTIAL_DATA_LOSS for a SaveGame variable until acknowledged_losses carries save_game:<variable>")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("variable"), TEXT("string"), TEXT("Member variable this Blueprint declares"))
		.Required(TEXT("type"), TEXT("string"), TEXT("New type: a primitive, FVector/FRotator/FLinearColor, a struct name, or a native/Blueprint class name or full object path for an object reference"))
		.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("true = report the plan (referencing nodes, invalid links, dependents, SaveGame findings), mutate and dirty nothing (default false)"))
		.OptionalExpectedFingerprint(TEXT("Stale-write guard {graph_authoring_version, migration_state_version, graph_authoring_hash, migration_state_hash}; pass a dry run's fingerprint_before as returned"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the type change (default true; required for save)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the package after a verified result (default false; requires compile)"))
		.Optional(TEXT("acknowledged_losses"), TEXT("array"), TEXT("Exactly the required_acknowledgment keys of the dry run (save_game:<variable>)"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("add_function"), TEXT("Add a user function to a Blueprint; refuses a name that is an overridable function inherited from a parent class or implemented interface (FUNCTION_EXISTS with declaring_class and suggested_command), because that name needs blueprint.add_function_override instead of a shadowing graph")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("name"), TEXT("string"), TEXT("Function name"))
		.Optional(TEXT("inputs"), TEXT("array"), TEXT("Input parameter definitions"))
		.Optional(TEXT("outputs"), TEXT("array"), TEXT("Output parameter definitions")));
	Commands.Add(FCortexCommandInfo{TEXT("add_function_override"), TEXT("Add an override function graph for an overridable function inherited from a parent class or implemented interface; the entry and result terminators take the parent declaration's signature (entry_pins/result_pins). Refuses a non-overridable or renamed declaration, a macro-library Blueprint, any same-named graph (a shadow graph must be removed with blueprint.remove_graph), and an existing event-node override. Does not run a full compile or save")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("name"), TEXT("string"), TEXT("Overridable parent or interface function name")));
	Commands.Add(FCortexCommandInfo{
		TEXT("remove_graph"),
		TEXT("Preview or remove graphs, custom events and overridden parent events with explicit compile/save lifecycle. Pass name for one target or names for a set: the preview lists every graph and returns one fingerprint and one validation hash over the whole set, and apply removes all of them or none (one transaction, one compile, fail-closed readback and rollback). Apply needs only expected_validation_hash (the dry run's validation_hash field), which already commits to the live fingerprint; expected_fingerprint is optional and is still checked when supplied. A missing hash is STALE_PRECONDITION. The set response lists removed_graphs, targets and deletions; the single-name response keeps removed, removed_nodes, target and deletion. A custom event or overridden event cannot be listed together with the graph that contains it.") }
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("name"), TEXT("string"), TEXT("Graph, custom-event or overridden-event name selector; exactly one of name or names is required"))
		.Optional(TEXT("names"), TEXT("array"), TEXT("Non-empty array of unique graph, custom-event or overridden-event names removed as one atomic set; exactly one of name or names is required"))
		.Required(TEXT("dry_run"), TEXT("boolean"), TEXT("true=preview, false=apply"))
		.Required(TEXT("compile"), TEXT("boolean"), TEXT("Compile after apply"))
		.Required(TEXT("save"), TEXT("boolean"), TEXT("Persist the verified result after compile/readback"))
		.Optional(TEXT("cascade_exec_chain"), TEXT("boolean"), TEXT("Custom-event or overridden-event exec cascade, default false"))
		.OptionalExpectedFingerprint(TEXT("Optional stale-write guard: the dry run's fingerprint_before; checked when supplied (expected_validation_hash alone authorizes apply)"))
		.Optional(TEXT("expected_validation_hash"), TEXT("string"), TEXT("Apply-required validation hash: the dry run's validation_hash field")));
	Commands.Add(FCortexCommandInfo{TEXT("get_class_defaults"), TEXT("Read a Blueprint CDO's default properties (metadata-only discovery unless values requested); every entry carries editable_on_template, and a DisableEditOnTemplate property is listed with editable_on_template=false instead of being omitted")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("properties"), TEXT("array"), TEXT("Specific property paths to read; nonempty defaults to effective values"))
		.Optional(TEXT("include_values"), TEXT("boolean"), TEXT("Include effective values; default true for a selected read, false for discovery"))
		.Optional(TEXT("include_members"), TEXT("boolean"), TEXT("Expand one level of struct member metadata (values only with include_values)"))
		.Optional(TEXT("changed_only"), TEXT("boolean"), TEXT("Return only defaults differing from the parent class baseline (inherited delta); requires include_values and excludes include_members; an incomplete comparison is flagged, never reported as equal"))
		.Optional(TEXT("discovery_offset"), TEXT("number"), TEXT("Metadata discovery page offset; default 0"))
		.Optional(TEXT("discovery_limit"), TEXT("number"), TEXT("Metadata discovery page size; default 100, max 200"))
		.Optional(TEXT("blueprint_path"), TEXT("string"), TEXT("Optional alternate Blueprint path")));
	Commands.Add(FCortexCommandInfo{TEXT("list_inherited_properties"), TEXT("List inherited class-default property metadata (paged)")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("properties"), TEXT("array"), TEXT("Specific property paths to select"))
		.Optional(TEXT("include_values"), TEXT("boolean"), TEXT("Include effective values; default false"))
		.Optional(TEXT("include_members"), TEXT("boolean"), TEXT("Expand one level of struct member metadata (values only with include_values)"))
		.Optional(TEXT("discovery_offset"), TEXT("number"), TEXT("Metadata discovery page offset; default 0"))
		.Optional(TEXT("discovery_limit"), TEXT("number"), TEXT("Metadata discovery page size; default 100, max 200"))
		.Optional(TEXT("blueprint_path"), TEXT("string"), TEXT("Optional alternate Blueprint path")));
	Commands.Add(FCortexCommandInfo{TEXT("list_settable_defaults"), TEXT("List settable class-default property metadata (paged)")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("properties"), TEXT("array"), TEXT("Specific property paths to select"))
		.Optional(TEXT("include_values"), TEXT("boolean"), TEXT("Include effective values; default false"))
		.Optional(TEXT("include_members"), TEXT("boolean"), TEXT("Expand one level of struct member metadata (values only with include_values)"))
		.Optional(TEXT("discovery_offset"), TEXT("number"), TEXT("Metadata discovery page offset; default 0"))
		.Optional(TEXT("discovery_limit"), TEXT("number"), TEXT("Metadata discovery page size; default 100, max 200"))
		.Optional(TEXT("blueprint_path"), TEXT("string"), TEXT("Optional alternate Blueprint path")));
	Commands.Add(FCortexCommandInfo{TEXT("set_class_defaults"), TEXT("Set default property values on a Blueprint CDO. On a Widget Blueprint the response lists embedded_instances: templates of this class embedded in other loaded Widget Blueprints that still hold the old default of a changed property (asset_path, widget_name, properties, resynced); resync_embedded=true copies the new default into exactly those templates (never into an intentional override) and marks the outer Blueprints modified, saving them when save is true. FText values accept a plain string (literal), LOCTABLE(...)/NSLOCTEXT(...) export text imported the way the Editor imports text, or {source_kind: \"string_table\", string_table: {table_id, key}} with an optional value")}
		.OptionalBatchItems(
			TEXT("Batch items with target, properties, compile, save, echo, expected_fingerprint"),
			TEXT("asset_path"),
			{
				{TEXT("properties"), TEXT("object"), true, TEXT("Class default values to set")},
				{TEXT("compile"), TEXT("boolean"), false, TEXT("Compile after applying defaults (default true)")},
				{TEXT("save"), TEXT("boolean"), false, TEXT("Save the package after applying defaults (default false: the change stays in memory and the package dirty). Every response reports saved (a batch per item); a refusal never saves and, after a verified rollback, leaves the package as it was")},
				{TEXT("echo"), TEXT("string"), false, TEXT("Value echo mode: diff (default, changed leaves only) | full (complete previous/new) | none (outcome only)")}
			})
		.OptionalExpectedFingerprint()
		.Optional(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path; required unless items is used"))
		.Required(TEXT("properties"), TEXT("object"), TEXT("Class default values to set"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after applying defaults (default true)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the package after applying defaults (default false: the change stays in memory and the package dirty). Every response reports saved (a batch per item); a refusal never saves and, after a verified rollback, leaves the package as it was"))
		.Optional(TEXT("resync_embedded"), TEXT("boolean"), TEXT("Widget Blueprints only: copy the new class default into the embedded templates in other loaded Widget Blueprints that still followed the old default (default false; the response always lists them as embedded_instances). Covers the properties umg.get_embedded_widget_diff shows: editable properties declared below UserWidget (UserWidget/Widget members are excluded)"))
		.Optional(TEXT("echo"), TEXT("string"), TEXT("Value echo mode: diff (default, changed leaves only) | full (complete previous/new) | none (outcome only)"))
		.Optional(TEXT("blueprint_path"), TEXT("string"), TEXT("Optional alternate Blueprint path")));
	Commands.Add(FCortexCommandInfo{TEXT("configure_timeline"), TEXT("Configure a Timeline node's tracks and keyframes. Float track keys accept the full rich-curve fields: time, value, interp_mode, tangent_mode, tangent_weight_mode, arrive_tangent, leave_tangent, arrive_tangent_weight, leave_tangent_weight; a float track also accepts default_value, pre_infinity_extrap and post_infinity_extrap. Omitted key modes default to RCIM_Cubic/RCTM_Auto, so time+value-only keys keep the previous behavior. SetKeys re-derives RCTM_Auto tangents; use RCTM_User or RCTM_Break to author tangents. Vector keys keep time/x/y/z")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("timeline_name"), TEXT("string"), TEXT("Timeline variable name"))
		.Optional(TEXT("length"), TEXT("number"), TEXT("Timeline length in seconds"))
		.Optional(TEXT("loop"), TEXT("boolean"), TEXT("Loop the timeline"))
		.Optional(TEXT("tracks"), TEXT("array"), TEXT("Track and keyframe definitions")));
	Commands.Add(FCortexCommandInfo{TEXT("get_timeline"), TEXT("Read Timeline templates with full curve key data (interp/tangent modes, tangents, weights), default value and extrapolation for every float, vector, linear-color and event track. max_keys > 0 emits the first N keys of each curve and reports key_count, returned_keys and keys_truncated; 0 emits every key. Read-only")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("timeline_name"), TEXT("string"), TEXT("Timeline variable name; omitted reads every timeline"))
		.Optional(TEXT("max_keys"), TEXT("number"), TEXT("Maximum keys emitted per curve (default 0 = every key)"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("extract_timeline_curve"), TEXT("Create a standalone curve asset from a Timeline track, copying every key plus default value and extrapolation. dest_path must be a new asset under a writable mounted root. retarget=true points the track at the new asset and compiles the Blueprint; save=true saves the new asset (and the Blueprint when retargeted) and is false by default")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Source Blueprint asset path"))
		.Required(TEXT("timeline_name"), TEXT("string"), TEXT("Timeline variable name"))
		.Required(TEXT("track_name"), TEXT("string"), TEXT("Track name on the timeline"))
		.Required(TEXT("dest_path"), TEXT("string"), TEXT("New curve asset path, e.g. /Game/Curves/Curve_Bounce"))
		.Optional(TEXT("retarget"), TEXT("boolean"), TEXT("Point the track at the new asset (default false)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the new asset and the retargeted Blueprint (default false)")));
	Commands.Add(FCortexCommandInfo{TEXT("set_component_defaults"), TEXT("Set JSON-valued properties on an owned Blueprint SCS component template")}
		.OptionalBatchItems(
			TEXT("Batch items with target, component_name, properties, compile, save, expected_fingerprint"),
			TEXT("asset_path"),
			{
				{TEXT("component_name"), TEXT("string"), true, TEXT("Owned SCS component template name from this Blueprint")},
				{TEXT("properties"), TEXT("object"), true, TEXT("JSON property values. Supports StaticMesh object paths, OverrideMaterials[N], bools, numbers, enums, and structs such as RelativeLocation")},
				{TEXT("compile"), TEXT("boolean"), false, TEXT("Compile after applying successful property writes, default true")},
				{TEXT("save"), TEXT("boolean"), false, TEXT("Save after successful writes only when there are no partial failures, default false")}
			})
		.OptionalExpectedFingerprint()
		.Optional(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path; required unless items is used"))
		.Required(TEXT("component_name"), TEXT("string"), TEXT("Owned SCS component template name from this Blueprint"))
		.Required(TEXT("properties"), TEXT("object"), TEXT("JSON property values. Supports StaticMesh object paths, OverrideMaterials[N], bools, numbers, enums, and structs such as RelativeLocation"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after applying successful property writes, default true"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save after successful writes only when there are no partial failures, default false")));
	Commands.Add(FCortexCommandInfo{TEXT("list_scs_components"), TEXT("List Blueprint SCS components in writer-ready reference form")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path")));
	Commands.Add(FCortexCommandInfo{TEXT("add_scs_component"), TEXT("Add an SCS component to a Blueprint")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("component_class"), TEXT("string"), TEXT("Component class name (e.g. StaticMeshComponent)"))
		.Optional(TEXT("component_name"), TEXT("string"), TEXT("Variable name (auto-generated if omitted)"))
		.Optional(TEXT("parent_component"), TEXT("string"), TEXT("Parent SCS component variable name"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after adding")));
	Commands.Add(FCortexCommandInfo{TEXT("analyze_for_migration"), TEXT("Analyze a Blueprint for C++ migration")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("sections"), TEXT("array"),
			TEXT("Optional section names to return (omitted or empty = all). Identity fields name, asset_path, type, "
				"parent_class, native_parent_class, parent_class_path are always included. Valid: is_compiled, variables, functions, "
				"scs_components, scs_collisions, dynamic_components, graphs, per_graph_elements, latent_nodes, "
				"timelines, event_dispatchers, interfaces_implemented, input_bindings, construction_script, widgets, "
				"named_slots, widget_animations, widget_bindings, referenced_user_types, cdo_overrides, "
				"instanced_subobjects, widget_dependencies, entity_summary, complexity_metrics")));
	Commands.Add(FCortexCommandInfo{TEXT("graph_metrics"),
		TEXT("Reachability-aware logic metrics per entry node (events, custom/bound/input events, functions): functional node count, conditionals, variable getter fan-out, unreachable nodes (inner macro/collapsed-graph orphans carry a subgraph field), disabled nodes (disabled_nodes), ghost entries (unlinked or disabled), has_tick for live Tick events, and threshold violations. Counting rules: functional_nodes counts enabled reached logic; a reached macro or collapsed-graph instance is replaced by the functional nodes of its inner graph (a body node reached by two instances counts twice, a recursive instance contributes nothing, and an unresolved instance with no inner graph counts as one functional node instead), reroute knots and comments are never counted, structural tunnels and function result nodes are never functional, and disabled/unreachable nodes are reported in their own buckets (findings cover the Blueprint's own graphs and its own macro/collapsed bodies; nodes of a macro graph from another asset are counted by reachability but are not reported as findings). Each entry and totals carry direct_functional_nodes (the functional nodes counted in the entry's own graph), macro_instances (expanded macro/collapsed instances, recursive ones and instances inside another asset's macro graph included) and macro_expansion_nodes (the functional nodes counted inside those bodies), with functional_nodes = direct_functional_nodes + macro_expansion_nodes. totals also carries entry_nodes (enabled entry nodes), result_nodes (reached function result nodes) and all_nodes (the unique authored nodes of the Blueprint's own graphs, collapsed bodies and their tunnels included, never comments or reroute knots; each counted once). all_nodes is the authored unit: it equals direct_functional_nodes + entry_nodes + result_nodes + unreachable_nodes + disabled_nodes + macro_instances only when every counted instance is an authored node of the Blueprint's own measured graphs and there are no collapsed bodies or local macro graphs; a Blueprint's own macro/collapsed body nodes are counted once in all_nodes but per reached instance in macro_expansion_nodes, and an instance inside another asset's macro graph is not in all_nodes at all. Graphs nested below a function or event graph (nodes that publish graphs through GetSubGraphs, except composite bodies and animation graphs) are measured too and carry graph_guid in entries, ghost entries, violations and unreachable/disabled rows. Pass asset_paths (exclusive with asset_path) to measure several Blueprints in one call: the response is {assets: [per-asset payload identical to the single-asset response | {asset_path, error: {code, message}}], count}, in request order")}
		.Optional(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path (exactly one of asset_path or asset_paths)"))
		.Optional(TEXT("asset_paths"), TEXT("array"), TEXT("Blueprint asset paths measured in one call (exactly one of asset_path or asset_paths); an asset that cannot be loaded becomes an error row"))
		.Optional(TEXT("thresholds"), TEXT("object"), TEXT("{max_nodes_per_entry: int=10, max_nodes_per_blueprint: int=30}; positive integers")));
	Commands.Add(FCortexCommandInfo{TEXT("cleanup_migration"),
		TEXT("Clean up a Blueprint after C++ migration on the guarded-run skeleton: the reparent preflight, engine adoption of variables a native member replaces (adopted_by_engine, cdo_readback {before, after, preserved}, fail closed with READBACK_MISMATCH), explicit removals by the pre-captured variable GUID, a dry_run, the editor's reparent compile flags, and a finalize-only call that verifies the stage's cdo_expectations through expected_cdo_values and saves only after a clean compile. Refuses blocking collisions (NAME_COLLISION) and unacknowledged collisions or SaveGame losses (POTENTIAL_DATA_LOSS); a removal whose nodes would be destroyed refuses MEMBER_REFERENCED until remove_referencing_nodes is set. Every response carries blockers ({kind, error_code, subject, message}: every reason an apply would be refused, including compile_required when a renamed or added variable is not in the compiled class yet; a dry run's can_apply is exactly 'no blockers') and variables ({name, requested, outcome: removed|adopted_by_engine|not_found, native_member?}); removed_variables lists only real removals, adopted variables appear in adopted_by_engine. remove_functions graphs are removed first, so a variable referenced only inside them is removed in the same call (referencing_nodes resolution removed_with_function)")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("new_parent_class"), TEXT("string"), TEXT("New C++ parent class: Blueprint asset path, full class path or unique short name"))
		.Optional(TEXT("remove_variables"), TEXT("array"), TEXT("Variables to remove (a variable a native member replaces is adopted by the engine instead)"))
		.Optional(TEXT("remove_functions"), TEXT("array"), TEXT("Function graphs to remove"))
		.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("true = report the plan, the referencing nodes and the SaveGame findings, mutate and dirty nothing (default false)"))
		.OptionalExpectedFingerprint(TEXT("Stale-write guard {graph_authoring_version, migration_state_version, graph_authoring_hash, migration_state_hash}; pass a dry run's fingerprint_before as returned"))
		.Optional(TEXT("remove_referencing_nodes"), TEXT("boolean"), TEXT("Remove the graph nodes that name a variable removed explicitly (default false = refuse)"))
		.Optional(TEXT("acknowledged_collisions"), TEXT("array"), TEXT("Exactly the required_acknowledgment keys of the reparent plan (variable:<n>, scs:<n>)"))
		.Optional(TEXT("acknowledged_losses"), TEXT("array"), TEXT("Exactly the SaveGame keys of the findings (save_game:<variable>)"))
		.Optional(TEXT("expected_cdo_values"), TEXT("object"), TEXT("Stage cdo_expectations ({<member>: <value>}) to verify after the finalize compile; a difference fails closed"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after cleanup (default true; the compile carries the editor's reparent flags)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the whole package, including pre-existing dirty edits (default true); false stages changes in memory. Requires compile; compiler errors prevent saving."))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("remove_scs_component"), TEXT("Remove an SCS component node from a Blueprint (use after migrating to C++ UPROPERTY)")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("component_name"), TEXT("string"), TEXT("SCS component node name"))
		.Optional(TEXT("acknowledged_losses"), TEXT("array"), TEXT("Keys from required_acknowledgment to confirm sub-object loss"))
		.Optional(TEXT("force"), TEXT("boolean"), TEXT("Override dirty-state protection and remove anyway"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after removal")));
	Commands.Add(FCortexCommandInfo{TEXT("rename_scs_component"), TEXT("Rename an SCS component node on a Blueprint")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("old_name"), TEXT("string"), TEXT("Current SCS component node name"))
		.Required(TEXT("new_name"), TEXT("string"), TEXT("New SCS component node name"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after rename")));
	Commands.Add(FCortexCommandInfo{TEXT("recompile_dependents"), TEXT("Recompile Blueprints that depend on a target Blueprint; the response lists the packages the run newly dirtied in dirty_packages")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path")));
	Commands.Add(FCortexCommandInfo{TEXT("fixup_redirectors"), TEXT("Compatibility alias for core.fixup_redirectors: inspect or fix up redirectors under a content path. dry_run reports unreferenced/referenced counts and referencer packages without changing anything; real runs force-delete unreferenced redirectors and refuse referenced redirectors before mutation (interactive engine dialog).")}
		.Required(TEXT("path"), TEXT("string"), TEXT("Content path to scan"))
		.Optional(TEXT("recursive"), TEXT("boolean"), TEXT("Recurse into subfolders (default true)"))
		.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Report classification and referencer packages without changing anything (default false)"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("compare_blueprints"), TEXT("Compare two Blueprints and return structural differences")}
		.Required(TEXT("source_path"), TEXT("string"), TEXT("Source Blueprint asset path"))
		.Required(TEXT("target_path"), TEXT("string"), TEXT("Target Blueprint asset path"))
		.Optional(TEXT("sections"), TEXT("array"), TEXT("Sections to compare")));
	Commands.Add(FCortexCommandInfo{TEXT("delete_orphaned_nodes"), TEXT("Delete orphaned nodes from a Blueprint event graph")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("graph_name"), TEXT("string"), TEXT("Event graph name"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after cleanup")));
	Commands.Add(FCortexCommandInfo{TEXT("search"), TEXT("Search a Blueprint for values across graphs (including graphs nested below them; a match inside a nested graph carries graph_guid), node names/titles, class defaults, and widget tree. search_in areas: pins (pin defaults), nodes (variable get/set member name, call function name, multicast-delegate member name (add/assign/remove/clear/call delegate node types), macro/composite graph name, and the node title as node_title (the full title, so the 'Target is <Interface>' context line matches); one match per node, member before title), cdo, widgets; default all four. searched lists the areas actually inspected, so 0 is scoped. Node matches carry location = <graph>/<node>, node_id, graph_name and graph_guid for nested graphs")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("query"), TEXT("string"), TEXT("Search text"))
		.Optional(TEXT("search_in"), TEXT("array"), TEXT("Search areas: pins, nodes, cdo, widgets (default all)"))
		.Optional(TEXT("case_sensitive"), TEXT("boolean"), TEXT("Case-sensitive matching"))
		.Optional(TEXT("max_results"), TEXT("number"), TEXT("Maximum matches to return")));
	Commands.Add(FCortexCommandInfo{TEXT("find_variable_references"), TEXT("List every get and set node of one variable (a Blueprint variable or an inherited native property), matched by resolved member owner, not by name alone (a function-local variable of the same name is not this member). Response: variable, declared_in (owner class path, or the Blueprint), is_native, get_count, set_count and references [{kind get|set, node_id, node_guid, graph_name, graph_guid, subgraph_path, entries: [{name, node_guid}] (the live entries that reach the node, same reachability as graph_metrics), consumers: [{node_guid, node_class, title, pin}] (distinct nodes on the node's output links, through reroutes)}]. An unknown variable is INVALID_FIELD. Read-only")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("variable"), TEXT("string"), TEXT("Blueprint variable or inherited native property name (exactly one of variable, variable_name)"))
		.Optional(TEXT("variable_name"), TEXT("string"), TEXT("Alias for variable")));
	Commands.Add(FCortexCommandInfo{TEXT("export_text_inventory"), TEXT("Export every FText of a Blueprint (class defaults, widgets, text pin defaults) as a sorted inventory with source kind and string table identity (read-only)")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("out_path"), TEXT("string"), TEXT("Write the full inventory JSON to this file (under Project Saved, Content or Config) and return only asset_path, out_path and counts; required when the inline response would exceed 40000 characters"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("export_snapshot"), TEXT("Write a deterministic migration snapshot of a Blueprint (variables with their effective default read from the CDO, CDO with declaring class, components incl. this Blueprint's own overrides of inherited components, widgets, bindings, animations, text, interfaces, graph entries) to a file; returns only a compact summary (read-only)")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("out_path"), TEXT("string"), TEXT("File to write the snapshot JSON to (under Project Saved, Content or Config)"))
		.Optional(TEXT("sections"), TEXT("array"), TEXT("Sections to include (variables, cdo, components, widgets, bindings, animations, text, interfaces, graph_entries); default all"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("compare_snapshots"), TEXT("Diff two Blueprint snapshot files by section and record identity into added/removed/changed/moved; a CDO property whose declaring class changed with an equal value is moved (decided on the value alone; a type change such as double to float is attached as type_change, float/double compared at float precision); refuses an empty compared set and duplicate record keys (read-only)")}
		.Required(TEXT("before"), TEXT("string"), TEXT("Snapshot file written before the change"))
		.Required(TEXT("after"), TEXT("string"), TEXT("Snapshot file written after the change"))
		.Optional(TEXT("report_path"), TEXT("string"), TEXT("Write the full report to this file (under Project Saved, Content or Config) and omit the inline difference list; required when the inline report would exceed 40000 characters"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("compile_all"), TEXT("Compile every Blueprint of a folder (recursive) or an explicit asset list through the single-asset compile, write a per-asset report (status, error/warning counts, diagnostics) and return totals plus the first failing assets; read-only content and assets blocked after a failed recovery are skipped with a reason, level script Blueprints are not enumerated; synchronous, garbage is collected once at the end, large prefixes take minutes")}
		.Required(TEXT("out_path"), TEXT("string"), TEXT("File to write the full compile report JSON to (under Project Saved, Content or Config)"))
		.Optional(TEXT("path_prefix"), TEXT("string"), TEXT("Content folder compiled recursively (exactly one of path_prefix or paths)"))
		.Optional(TEXT("paths"), TEXT("array"), TEXT("Explicit Blueprint asset paths (exactly one of path_prefix or paths)"))
		.Optional(TEXT("types"), TEXT("array"), TEXT("Only compile these Blueprint types (case-insensitive, same vocabulary as list): Interface, FunctionLibrary, MacroLibrary, AnimBlueprint, EditorUtility, Widget, Component, Actor, Object, Unknown (from registry tags, no load)"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("export_migration_analysis"), TEXT("Analyze every Blueprint of a folder (recursive) or an explicit asset list in one call with the same builders as analyze_for_migration and graph_metrics; with out_path write a JSONL file (one {asset_path, analysis, graph_metrics} row per Blueprint, sorted by asset_path; error rows {asset_path, status, error_code, error_message} for failed, skipped and not found assets) plus <out_path without extension>.index.json (per exported Blueprint: name, asset_path, type, parent_class, native_parent_class, parent_chain = Blueprint ancestors immediate parent first ending before the first native class, metrics {functional_nodes, has_tick, unreachable_nodes, conditionals = sum over live entries}, violations, migration_confidence, unsupported_node_types, blockers = unsupported_nodes when unsupported_node_types is non-empty, latent_nodes, timelines, low_migration_confidence when migration_confidence is low; plus totals and by_type). Returns out_path, index_path in file mode; without out_path returns assets (the JSONL rows), the index and the same totals inline, refused with RESPONSE_TOO_LARGE above 40000 characters. In both modes returns totals {total, exported, failed, not_found, skipped, excluded_by_type, matched_assets (Blueprints found under path_prefix before the types filter)}, by_type, the first failures and warnings (a path_prefix that matched no Blueprint). Index violations always use the default graph_metrics thresholds (max_nodes_per_entry 10, max_nodes_per_blueprint 30); this command has no thresholds parameter, call graph_metrics on single assets for custom thresholds. Assets are loaded but never modified or saved (only the two report files are written in file mode; inline mode writes nothing), assets blocked after a failed recovery are skipped with a reason, level script Blueprints are not enumerated; synchronous, garbage is collected once at the end, large prefixes take minutes")}
		.Optional(TEXT("out_path"), TEXT("string"), TEXT("File to write the JSONL export to (under Project Saved, Content or Config); the index goes next to it as <name>.index.json under the same policy. Omit to return the JSONL rows as assets and the index inline; an inline response over 40000 characters is refused with RESPONSE_TOO_LARGE"))
		.Optional(TEXT("path_prefix"), TEXT("string"), TEXT("Content folder analysed recursively (exactly one of path_prefix or paths)"))
		.Optional(TEXT("paths"), TEXT("array"), TEXT("Explicit Blueprint asset paths (exactly one of path_prefix or paths); paths without a registered Blueprint become not_found rows"))
		.Optional(TEXT("types"), TEXT("array"), TEXT("Only export these Blueprint types (case-insensitive, same vocabulary as list): Interface, FunctionLibrary, MacroLibrary, AnimBlueprint, EditorUtility, Widget, Component, Actor, Object, Unknown (from registry tags, no load)"))
		.Optional(TEXT("sections"), TEXT("array"), TEXT("Documents to put in each row (omitted or empty = all): any analyze_for_migration section (identity fields are always present) plus graph_metrics; the index always carries its summary fields"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("reparent"), TEXT("Reparent a Blueprint to a new parent class with a collision preflight (variables the engine replaces or renames, native function clashes, SCS collisions, SaveGame findings, interface overlap), a dry_run, the editor's reparent compile flags (the new native parent's defaults win), compile diagnostics, a CDO delta and an explicit save. The plan also reports type_changing_call_sites (a non-blocking warning): graph nodes that call through a Blueprint variable or widget binding whose type becomes a base type under the new parent, with graph and node ids. Refuses an ambiguous class name (AMBIGUOUS_CLASS), a family change (INVALID_PARENT_CLASS), blocking collisions (NAME_COLLISION) and unacknowledged losses (POTENTIAL_DATA_LOSS with required_acknowledgment); a compile error or readback mismatch restores the Blueprint, including its class default values, and the failure lists reload_packages (other loaded packages the failed compile dirtied; reload them from disk). On a Widget Blueprint the result lists embedded_instances (templates in other loaded Widget Blueprints that still hold the old default of a changed property) and dropped_overrides (instance overrides of properties that no longer exist on the class). reparented is true only after readback.")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("new_parent"), TEXT("string"), TEXT("New parent class: Blueprint asset path, full class path or unique short name"))
		.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("true = report the plan, mutate and dirty nothing (default false)"))
		.OptionalExpectedFingerprint(TEXT("Stale-write guard {graph_authoring_version, migration_state_version, graph_authoring_hash, migration_state_hash}; pass a dry run's fingerprint_before as returned"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the parent change with the editor's reparent flags (default true; required for save)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the package after a verified result (default false; requires compile)"))
		.Optional(TEXT("acknowledged_collisions"), TEXT("array"), TEXT("Exactly the required_acknowledgment keys of the dry run (variable:<n>, scs:<n>, save_game:<n>)"))
		.Optional(TEXT("report_path"), TEXT("string"), TEXT("Write the full CDO delta to this file (under Project Saved, Content or Config) and omit the inline list"))
		.Optional(TEXT("resync_embedded"), TEXT("boolean"), TEXT("Widget Blueprints only: copy the new class default into the embedded templates in other loaded Widget Blueprints that still followed the old default; intentional overrides are kept (default false; save also saves the resynced outer Blueprints). Covers the properties umg.get_embedded_widget_diff shows: editable properties declared below UserWidget. With compile:false the class is not recompiled, so embedded_instances is omitted (embedded_report_pending_compile:true) and dropped_overrides is resolved against the new parent"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("rename_member"), TEXT("Rename a Blueprint variable, event dispatcher, function or function-local variable with its references, a dry_run listing the nodes that follow, an explicit compile/save and a fail-closed readback. Refuses (INVALID_OPERATION with the reference list) when another Blueprint (loaded, unsaved, a derived class or an Asset Registry referencer, Level Blueprints included) references the member, when the new name is taken in this Blueprint, its native parent or a child (NAME_COLLISION), for RepNotify/FieldNotify members, override/interface functions and component variables; a SaveGame variable needs acknowledged_losses=[save_game:<variable>] (POTENTIAL_DATA_LOSS). A Widget Blueprint variable rename reports embedded_instance_overrides: loaded embedded templates that override the old name, with embedded_stale_owners and an instruction; persist_embedded=true marks those outer Blueprints modified (save also saves them)")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("kind"), TEXT("string"), TEXT("variable | function | dispatcher | local"))
		.Required(TEXT("old"), TEXT("string"), TEXT("Current member name"))
		.Required(TEXT("new"), TEXT("string"), TEXT("New member name"))
		.Optional(TEXT("function"), TEXT("string"), TEXT("Function graph that owns the variable; required for kind=local, invalid otherwise"))
		.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("true = report the plan, mutate and dirty nothing (default false)"))
		.OptionalExpectedFingerprint(TEXT("Stale-write guard {graph_authoring_version, migration_state_version, graph_authoring_hash, migration_state_hash}; pass a dry run's fingerprint_before as returned"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the rename (default true; required for save)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the package after a verified result (default false; requires compile)"))
		.Optional(TEXT("persist_embedded"), TEXT("boolean"), TEXT("Widget Blueprints only: mark loaded Widget Blueprints that embed this class and override the renamed variable as modified, so saving them writes the override under the new name; save=true also saves them (default false; the response always lists embedded_instance_overrides). Without it the overrides stay in memory only and the response says so"))
		.Optional(TEXT("acknowledged_losses"), TEXT("array"), TEXT("Exactly the required_acknowledgment keys of the dry run (save_game:<variable>)"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("clear_recovery_block"), TEXT("Clear a failed-recovery block without reloading the asset when the recorded rollback proved that the authored state was restored and only the compiled state could not be verified. Re-verifies the pre-call snapshot, migration fingerprint and graph authoring hash recorded by the failed run and refuses (STALE_PRECONDITION) when the in-memory asset differs; a block without a recorded proof or with failed content checks refuses (INVALID_OPERATION) and needs core.reload_asset. dry_run reports the verification without clearing. Clearing never changes the package dirty flag or recompiles the class; the response says whether the generated class still matches the pre-call state.")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blocked Blueprint asset path"))
		.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("true = verify and report would_clear, clear nothing (default false)"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("adopt_native_member"), TEXT("Hand Blueprint variables over to properties the native parent already declares: every get/set node and AnimGraph binding is retargeted without being destroyed, the variable is removed, the Blueprint is compiled once, and the old default, loaded placed-instance values and loaded child CDOs are carried to the native property, then read back fail-closed (READBACK_MISMATCH restores the Blueprint). Handles state variable_present and engine_already_adopted; a native property that is not Blueprint visible is planned as engine_already_adopted once the Blueprint variable is gone (with a warning that nodes cannot resolve to it) and refused while the variable still exists. Refuses unknown or non-native properties, incompatible types (INVALID_FIELD), a Blueprint that is not compiled (STALE_PRECONDITION), unmapped variables the parent already declares (NAME_COLLISION), renames without a property redirect (MISSING_PROPERTY_REDIRECT with the exact [CoreRedirects] line unless instance_values:<variable> is acknowledged), dependents that reference a renamed variable (INVALID_OPERATION) and SaveGame variables until acknowledged_losses carries save_game:<variable> (POTENTIAL_DATA_LOSS). The engine conforms a same-named variable when a native parent gains the property and the Blueprint loads; the Blueprint's saved default is gone before this call. Record it first (export_snapshot or get_class_defaults) and pass mappings[].default, or acknowledge default_unverified:<variable> to keep the native value. The apply response lists the packages it newly dirtied in dirty_packages.")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("mappings"), TEXT("array"), TEXT("[{bp_variable, native_property, default?}]; default only for engine_already_adopted"))
		.Optional(TEXT("transfer_default"), TEXT("boolean"), TEXT("true = the old Blueprint default becomes the native default; false = the CDO takes the parent default (default true)"))
		.Optional(TEXT("retarget_nodes"), TEXT("boolean"), TEXT("Retarget nodes that name the variable (default true; false is refused for renames)"))
		.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("true = report the plan (state, type match, old default, nodes, loaded instances, SaveGame findings, redirect line), mutate and dirty nothing (default false)"))
		.OptionalExpectedFingerprint(TEXT("Stale-write guard {graph_authoring_version, migration_state_version, graph_authoring_hash, migration_state_hash}; pass a dry run's fingerprint_before as returned"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the adoption (default true; required for save, transfer_default=false and renames)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the package after a verified result (default false; requires compile)"))
		.Optional(TEXT("acknowledged_losses"), TEXT("array"), TEXT("save_game:<variable> keys equal to the dry run's required_acknowledgment, plus instance_values:<variable> for a rename without a property redirect"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("adopt_scs_into_native"), TEXT("Hand an SCS component of the Blueprint over to a component it inherits, with a dry_run plan and a fail-closed readback. A component of a native parent is a default subobject of the generated class CDO (route native_cdo); a component of a parent Blueprint's SCS is overridden through the InheritableComponentHandler (route ich). Copies the transform and properties that differ from the SCS template's archetype (instanced subobjects are duplicated), re-attaches the child SCS nodes, retargets every K2 variable node and component-bound event, and removes the SCS node on request (children promoted first). With copy attach and remove_scs, a child that the same call adopts is not re-attached; its inherited component has to be attached to the inherited component of its parent, or that needs acknowledgment. The attach parent and socket of both sides are reported, not copied; a different socket needs acknowledgment. Refuses a missing or stale target (STALE_PRECONDITION: compile against the native parent first), a class that is not the target's class or a child of it (INVALID_FIELD), dependents that reference a renamed component (INVALID_OPERATION), a same-named SCS node unless remove_scs=true, and data loss (POTENTIAL_DATA_LOSS with required_acknowledgment: child_override:<blueprint>, property:<name>, attach_socket:<scs_node>, attach_parent:<scs_node>, instanced sub-object keys). A Blueprint in error is accepted only when every error is the duplicate-name collision of a mapped node. A compile error or readback mismatch restores the Blueprint.")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("mappings"), TEXT("array"), TEXT("[{scs_node, native_component}]: the Blueprint's SCS node and the inherited component (native default subobject or parent Blueprint SCS node) that takes over"))
		.Optional(TEXT("copy"), TEXT("array"), TEXT("Any of transform, properties, attach (re-attach the child SCS nodes); default all three"))
		.Optional(TEXT("remove_scs"), TEXT("boolean"), TEXT("Remove the SCS node after its data and children moved (default false; required when the node has the name of the inherited component)"))
		.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("true = report the plan (route, per-property differences, instanced subobjects, attach parents and sockets, children, referencing nodes, dependents, child overrides), mutate and dirty nothing (default false)"))
		.OptionalExpectedFingerprint(TEXT("Stale-write guard {graph_authoring_version, migration_state_version, graph_authoring_hash, migration_state_hash}; pass a dry run's fingerprint_before as returned"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the adoption (default true; required for save)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the package after a verified result (default false; requires compile)"))
		.Optional(TEXT("acknowledged_losses"), TEXT("array"), TEXT("Exactly the dry run's required_acknowledgment keys (child_override:<blueprint>, property:<name>, attach_socket:<scs_node>, attach_parent:<scs_node>, instanced sub-object property names)"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("swap_scs_component_class"), TEXT("Replace the component class of one of the Blueprint's SCS nodes in place, with a dry_run plan and a fail-closed readback. The replacement node takes over the variable name, VariableGuid, category, metadata, attach name, parent link, children and position among its siblings; properties of the shared native ancestry are kept, Blueprint component variables with a same-named, same-typed property on the new class move their value, instanced subobjects are duplicated, and everything else is dropped. Refuses a class that is not an actor component or not derived from the old class's native ancestor (INVALID_FIELD), child Blueprints that override the node through an InheritableComponentHandler record, dependents that reference the component and component-bound events the new class cannot serve (INVALID_OPERATION), and dropped variables with a non-default value until acknowledged_losses carries property:<name> (POTENTIAL_DATA_LOSS). A compile error or readback mismatch restores the Blueprint.")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("component_name"), TEXT("string"), TEXT("SCS node (component variable) of this Blueprint"))
		.Required(TEXT("new_class"), TEXT("string"), TEXT("New component class: Blueprint asset path, full class path or unique short name"))
		.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("true = report the plan (kept, moved and dropped properties, instanced subobjects, children, referencing nodes, dependents, child overrides), mutate and dirty nothing (default false)"))
		.OptionalExpectedFingerprint(TEXT("Stale-write guard {graph_authoring_version, migration_state_version, graph_authoring_hash, migration_state_hash}; pass a dry run's fingerprint_before as returned"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the swap (default true; required for save)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the package after a verified result (default false; requires compile)"))
		.Optional(TEXT("acknowledged_losses"), TEXT("array"), TEXT("Exactly the dry run's required_acknowledgment keys (property:<name>)"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("add_interface"), TEXT("Add an interface implementation to a Blueprint")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("interface_path"), TEXT("string"), TEXT("Blueprint interface asset path (package path /Game/Dir/BPI_Foo, object path /Game/Dir/BPI_Foo.BPI_Foo, or generated class path /Game/Dir/BPI_Foo.BPI_Foo_C) or a native interface class name or path"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after adding (default: true)")));
	Commands.Add(FCortexCommandInfo{TEXT("remove_interface"), TEXT("Preview or remove an interface implementation from a Blueprint. preserve_implementations is required and states whether loss is accepted: true keeps interface function graphs as ordinary function graphs and turns interface events into same-named custom events with their pin links (engine bPreserveFunctions); false deletes the graphs and removes each interface event's island with it in the same guarded run: the exec chain driven by the event plus the pure/data nodes that only feed it. Conservative by design: a node that another live entry (an event, a function entry, an interface event that stays) also reaches, a node that a staying node still drives or consumes, a collapsed graph node, a macro instance, a timeline and an Add Component node are kept, and nothing behind a kept node is deleted; an event inside a collapsed graph deletes nothing (its body is kept). dry_run:true changes nothing and returns per function {implementation, node_count, disposition (promoted_to_function|converted_to_custom_event|deleted|removed_with_body), in_asset_callers; for an event removed with preserve_implementations false also removed_node_guids and retained_node_guids [{node_guid, reason: shared|collapsed_graph|macro_instance|timeline|component_template}], exactly what apply deletes and keeps}, validation_hash (it commits to the plan and the live fingerprint, not to execution flags such as compile) and fingerprint_before; apply (dry_run false) requires expected_validation_hash from the dry run (the validation_hash field; STALE_PRECONDITION otherwise); expected_fingerprint (= fingerprint_before) is optional and is still checked when supplied. Apply verifies the predicted disposition on the live graphs before compiling and restores the verified pre-state on a mismatch (READBACK_MISMATCH). A compile error also restores (COMPILE_FAILED). One editor undo restores the removed nodes and their links.")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Required(TEXT("interface_path"), TEXT("string"), TEXT("Blueprint interface asset path (package path /Game/Dir/BPI_Foo, object path /Game/Dir/BPI_Foo.BPI_Foo, or generated class path /Game/Dir/BPI_Foo.BPI_Foo_C) or a native interface class name or path"))
		.Required(TEXT("preserve_implementations"), TEXT("boolean"), TEXT("true=keep implementations as functions/custom events, false=delete them (an event is removed together with its island; nodes another live entry also reaches are kept)"))
		.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("true=preview only (default false)"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after removing (default: true)"))
		.OptionalExpectedFingerprint(TEXT("Optional stale-write guard {graph_authoring_version, migration_state_version, graph_authoring_hash, migration_state_hash}: the dry run's fingerprint_before as returned; checked when supplied (expected_validation_hash alone authorizes apply)"))
		.Optional(TEXT("expected_validation_hash"), TEXT("string"), TEXT("Apply-required validation hash: the dry run's validation_hash field"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("replace_interface"), TEXT("Move a Blueprint from an old interface to a new one in one guarded transaction (the issue-named thin entry over the graph.apply_patch replace_interface migration; both produce the same outcome for the same request). The graphs of the mapped function-style functions are adopted by a new description of the new interface so every body node keeps its GUID, each stale entry/terminator is replaced through the replace_entry path (pin_map is fail-closed, exactly as replace_entry), the old description and its unimplemented stubs are removed, and the Blueprint is compiled once with journaled recovery. It refuses an old interface that is not implemented, a new interface that is already implemented, an implemented old function missing from function_map, a to that is not a function of the new interface, an incomplete pin_map, an in-asset caller of the old interface (retarget it first) and a derived Blueprint that overrides a mapped function. dry_run is required: true returns the plan (functions, dropped_stubs, new_stubs), validation_hash and fingerprint_before and changes nothing; apply (false) requires expected_validation_hash (the dry run's validation_hash field, which commits to the live graph state; STALE_PRECONDITION when missing or stale); expected_fingerprint (= fingerprint_before) is optional and is still checked when supplied. An omitted patch_id is derived from the canonical request, so replaying an identical request is an unchanged no-op. Mutating: refused for an asset blocked after a failed recovery.")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path: the package path (/Game/X/BP_A) or the object path (/Game/X/BP_A.BP_A)"))
		.Required(TEXT("old_interface"), TEXT("string"), TEXT("The implemented interface to leave: Blueprint interface asset path or class path"))
		.Required(TEXT("new_interface"), TEXT("string"), TEXT("The interface to implement instead: class path (native /Script/Module.Name or Blueprint interface class)"))
		.Required(TEXT("function_map"), TEXT("array"), TEXT("One entry per implemented old function: {from, to (default = from), pin_map: [{entry: input|output, from_pin, to_pin}]}; every replacement pin is mapped exactly once. pin_map must cover every mappable pin of both replacement terminators, exec pins included: the entry's then (entry output, from_pin then, to_pin then) and the result's execute (entry input, from_pin execute, to_pin execute); a result value maps with entry \"input\", from_pin the old result parameter and to_pin \"ReturnValue\", so a one-value function needs three entries."))
		.Required(TEXT("dry_run"), TEXT("boolean"), TEXT("true=preview only; false=apply (needs expected_validation_hash)"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile once after the swap (default: true; required for save)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save the package after a verified result (default: false; requires compile and a clean starting package)"))
		.OptionalExpectedFingerprint(TEXT("Optional stale-write guard: the dry run's fingerprint_before; checked when supplied (expected_validation_hash alone authorizes apply)"))
		.Optional(TEXT("expected_validation_hash"), TEXT("string"), TEXT("Apply-required validation hash: the dry run's validation_hash field"))
		.Optional(TEXT("patch_id"), TEXT("string"), TEXT("Optional UUID; derived from the canonical request when omitted"))
		.StrictParams());
	Commands.Add(FCortexCommandInfo{TEXT("set_tick_settings"), TEXT("Set Actor tick settings on a Blueprint CDO")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("start_with_tick_enabled"), TEXT("boolean"), TEXT("Enable tick at start (also forces bCanEverTick=true when enabling)"))
		.Optional(TEXT("can_ever_tick"), TEXT("boolean"), TEXT("Whether actor can ever tick (independent of start_with_tick_enabled)"))
		.Optional(TEXT("tick_interval"), TEXT("number"), TEXT("Tick interval in seconds (0 = every frame)"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after setting (default: true)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save after setting (default: false)")));
	Commands.Add(FCortexCommandInfo{TEXT("set_replication_settings"), TEXT("Set replication settings on a Blueprint CDO")}
		.Required(TEXT("asset_path"), TEXT("string"), TEXT("Blueprint asset path"))
		.Optional(TEXT("replicates"), TEXT("boolean"), TEXT("Enable replication"))
		.Optional(TEXT("replicate_movement"), TEXT("boolean"), TEXT("Replicate movement"))
		.Optional(TEXT("net_dormancy"), TEXT("string"), TEXT("Net dormancy: DORM_Never|DORM_Awake|DORM_DormantAll|DORM_DormantPartial|DORM_Initial"))
		.Optional(TEXT("net_use_owner_relevancy"), TEXT("boolean"), TEXT("Use owner relevancy"))
		.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after setting (default: true)"))
		.Optional(TEXT("save"), TEXT("boolean"), TEXT("Save after setting (default: false)")));

	return Commands;
}
