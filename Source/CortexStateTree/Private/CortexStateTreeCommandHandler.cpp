#include "CortexStateTreeCommandHandler.h"

#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Operations/CortexSTAssetOps.h"
#include "Operations/CortexSTBindingEditOps.h"
#include "Operations/CortexSTBindingOps.h"
#include "Operations/CortexSTInspectOps.h"
#include "Operations/CortexSTNodeEditOps.h"
#include "Operations/CortexSTNodePropertyOps.h"
#include "Operations/CortexSTReplaceNodeOps.h"
#include "Operations/CortexSTRuntimeOps.h"
#include "Operations/CortexSTStateOps.h"
#include "Operations/CortexSTTransitionOps.h"
#include "Operations/CortexSTValidationOps.h"

FCortexCommandResult FCortexStateTreeCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	(void)DeferredCallback;

	if (Command == TEXT("list_assets"))
	{
		return FCortexSTAssetOps::ListAssets(Params);
	}
	if (Command == TEXT("create_asset"))
	{
		return FCortexSTAssetOps::CreateAsset(Params);
	}
	if (Command == TEXT("duplicate_asset"))
	{
		return FCortexSTAssetOps::DuplicateAsset(Params);
	}
	if (Command == TEXT("delete_asset"))
	{
		return FCortexSTAssetOps::DeleteAsset(Params);
	}
	if (Command == TEXT("dump_tree"))
	{
		return FCortexSTInspectOps::DumpTree(Params);
	}
	if (Command == TEXT("get_state"))
	{
		return FCortexSTInspectOps::GetState(Params);
	}
	if (Command == TEXT("check_structure"))
	{
		return FCortexSTValidationOps::CheckStructure(Params);
	}
	if (Command == TEXT("validate_asset"))
	{
		return FCortexSTValidationOps::ValidateAsset(Params);
	}
	if (Command == TEXT("compile"))
	{
		return FCortexSTValidationOps::Compile(Params);
	}
	if (Command == TEXT("add_state"))
	{
		return FCortexSTStateOps::AddState(Params);
	}
	if (Command == TEXT("remove_state"))
	{
		return FCortexSTStateOps::RemoveState(Params);
	}
	if (Command == TEXT("rename_state"))
	{
		return FCortexSTStateOps::RenameState(Params);
	}
	if (Command == TEXT("move_state"))
	{
		return FCortexSTStateOps::MoveState(Params);
	}
	if (Command == TEXT("set_state_properties"))
	{
		return FCortexSTStateOps::SetStateProperties(Params);
	}
	if (Command == TEXT("add_transition"))
	{
		return FCortexSTTransitionOps::AddTransition(Params);
	}
	if (Command == TEXT("remove_transition"))
	{
		return FCortexSTTransitionOps::RemoveTransition(Params);
	}
	if (Command == TEXT("set_transition_properties"))
	{
		return FCortexSTTransitionOps::SetTransitionProperties(Params);
	}
	if (Command == TEXT("get_node_bindings"))
	{
		return FCortexSTBindingOps::GetNodeBindings(Params);
	}
	if (Command == TEXT("add_binding"))
	{
		return FCortexSTBindingEditOps::AddBinding(Params);
	}
	if (Command == TEXT("remove_binding"))
	{
		return FCortexSTBindingEditOps::RemoveBinding(Params);
	}
	if (Command == TEXT("describe_node_class"))
	{
		return FCortexSTNodeEditOps::DescribeNodeClass(Params);
	}
	if (Command == TEXT("add_node"))
	{
		return FCortexSTNodeEditOps::AddNode(Params);
	}
	if (Command == TEXT("move_node"))
	{
		return FCortexSTNodeEditOps::MoveNode(Params);
	}
	if (Command == TEXT("remove_node"))
	{
		return FCortexSTNodeEditOps::RemoveNode(Params);
	}
	if (Command == TEXT("replace_node"))
	{
		return FCortexSTReplaceNodeOps::ReplaceNode(Params);
	}
	if (Command == TEXT("set_node_properties"))
	{
		return FCortexSTNodePropertyOps::SetNodeProperties(Params);
	}
	if (Command == TEXT("get_runtime_state"))
	{
		return FCortexSTRuntimeOps::GetRuntimeState(Params);
	}

	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown StateTree command: %s"), *Command));
}

TArray<FCortexCommandInfo> FCortexStateTreeCommandHandler::GetSupportedCommands() const
{
	return {
		FCortexCommandInfo{ TEXT("list_assets"), TEXT("List StateTree assets") }
			.Optional(TEXT("path_filter"), TEXT("string"), TEXT("Content path prefix"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Maximum assets to return")),
		FCortexCommandInfo{ TEXT("create_asset"), TEXT("Create a StateTree asset") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Destination asset path"))
			.Required(TEXT("schema_class"), TEXT("string"), TEXT("StateTree schema class path or name"))
			.Optional(TEXT("root_name"), TEXT("string"), TEXT("Root state display name"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Check path, existence and schema without creating"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist package after creation")),
		FCortexCommandInfo{ TEXT("duplicate_asset"), TEXT("Duplicate a StateTree asset") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Source asset path"))
			.Required(TEXT("new_asset_path"), TEXT("string"), TEXT("Destination asset path"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist package after duplication")),
		FCortexCommandInfo{ TEXT("delete_asset"), TEXT("Delete a StateTree asset") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Report referencers without deleting"))
			.Optional(TEXT("force"), TEXT("boolean"), TEXT("Delete despite referencers"))
			.OptionalExpectedFingerprint(),
		FCortexCommandInfo{ TEXT("dump_tree"), TEXT("Serialize a StateTree") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Optional(TEXT("include_transitions"), TEXT("boolean"), TEXT("Include transitions"))
			.Optional(TEXT("include_nodes"), TEXT("boolean"), TEXT("Include read-only node metadata"))
			.Optional(TEXT("inspect_instances"), TEXT("boolean"), TEXT("Opt-in stored editor instance inspection; no compile/save. Bare true returns an explicit unpaged capture. Signed64 outside +/-9007199254740991 is a lossless decimal string; cpp_type identifies the stored type."))
			.Optional(TEXT("inspect_section"), TEXT("string"), TEXT("With inspect_instances=true, page root, states, nodes or bindings; all sections are required for a complete paged capture. Entry bounds are not byte bounds."))
			.Optional(TEXT("inspect_offset"), TEXT("number"), TEXT("Integral JSON number, default 0; requires enabled inspection and a named section. Offset equal to total returns an empty terminal page."))
			.Optional(TEXT("inspect_count"), TEXT("number"), TEXT("Integral JSON number 1..100, default 1; requires enabled inspection and a named section. Only selected entry bodies are serialized; total/offset/returned_count/has_more are explicit.")),
		FCortexCommandInfo{ TEXT("get_state"), TEXT("Get one StateTree state") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Optional(TEXT("state_id"), TEXT("string"), TEXT("State GUID"))
			.Optional(TEXT("state_path"), TEXT("string"), TEXT("State path")),
		FCortexCommandInfo{ TEXT("check_structure"), TEXT("Run read-only StateTree structure checks") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path")),
		FCortexCommandInfo{ TEXT("validate_asset"), TEXT("Run mutating StateTree validation fixups") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist package after validation"))
			.OptionalExpectedFingerprint(),
		FCortexCommandInfo{ TEXT("compile"), TEXT("Compile a StateTree") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist package after compile"))
			.OptionalExpectedFingerprint(),
		FCortexCommandInfo{ TEXT("add_state"), TEXT("Add a StateTree state") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Required(TEXT("name"), TEXT("string"), TEXT("New state display name"))
			.Optional(TEXT("parent_state_id"), TEXT("string"), TEXT("Parent state GUID"))
			.Optional(TEXT("parent_state_path"), TEXT("string"), TEXT("Parent state path"))
			.Optional(TEXT("type"), TEXT("string"), TEXT("State type"))
			.Optional(TEXT("tag"), TEXT("string"), TEXT("Gameplay Tag"))
			.Optional(TEXT("enabled"), TEXT("boolean"), TEXT("Enabled flag"))
			.Optional(TEXT("selection_behavior"), TEXT("string"), TEXT("Selection behavior"))
			.Optional(TEXT("index"), TEXT("number"), TEXT("Insert index under parent"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after mutation"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist package after mutation"))
			.OptionalExpectedFingerprint(),
		FCortexCommandInfo{ TEXT("remove_state"), TEXT("Remove a StateTree state") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Optional(TEXT("state_id"), TEXT("string"), TEXT("State GUID"))
			.Optional(TEXT("state_path"), TEXT("string"), TEXT("State path"))
			.Optional(TEXT("remove_children"), TEXT("boolean"), TEXT("Allow child deletion"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after mutation"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist package after mutation"))
			.OptionalExpectedFingerprint(),
		FCortexCommandInfo{ TEXT("rename_state"), TEXT("Rename a StateTree state") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Required(TEXT("name"), TEXT("string"), TEXT("New state display name"))
			.Optional(TEXT("state_id"), TEXT("string"), TEXT("State GUID"))
			.Optional(TEXT("state_path"), TEXT("string"), TEXT("State path"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after mutation"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist package after mutation"))
			.OptionalExpectedFingerprint(),
		FCortexCommandInfo{ TEXT("move_state"), TEXT("Move a StateTree state") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Optional(TEXT("state_id"), TEXT("string"), TEXT("State GUID"))
			.Optional(TEXT("state_path"), TEXT("string"), TEXT("State path"))
			.Optional(TEXT("new_parent_state_id"), TEXT("string"), TEXT("New parent state GUID"))
			.Optional(TEXT("new_parent_state_path"), TEXT("string"), TEXT("New parent state path"))
			.Optional(TEXT("index"), TEXT("number"), TEXT("Insert index under the new parent"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after mutation"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist package after mutation"))
			.OptionalExpectedFingerprint(),
		FCortexCommandInfo{ TEXT("set_state_properties"), TEXT("Set whitelisted StateTree state properties") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Optional(TEXT("state_id"), TEXT("string"), TEXT("State GUID"))
			.Optional(TEXT("state_path"), TEXT("string"), TEXT("State path"))
			.Required(TEXT("properties"), TEXT("object"), TEXT("State properties patch"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after mutation"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist package after mutation"))
			.OptionalExpectedFingerprint(),
		FCortexCommandInfo{ TEXT("add_transition"), TEXT("Add a StateTree transition: trigger, target link, required event, delay, delegate listener, reactivation, payloads") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Optional(TEXT("source_state_id"), TEXT("string"), TEXT("Source state GUID"))
			.Optional(TEXT("source_state_path"), TEXT("string"), TEXT("Source state path"))
			.Optional(TEXT("target_state_id"), TEXT("string"), TEXT("Target state GUID"))
			.Optional(TEXT("target_state_path"), TEXT("string"), TEXT("Target state path"))
			.Optional(TEXT("target"), TEXT("object"), TEXT("{kind: goto|succeeded|failed|parent|next_state|next_selectable_state|none, state_id?|state_path?}; instead of target_state_id/path"))
			.Optional(TEXT("trigger"), TEXT("string"), TEXT("Transition trigger enum name (default OnStateCompleted)"))
			.Optional(TEXT("event_tag"), TEXT("string"), TEXT("Optional Gameplay Tag for event transitions"))
			.Optional(TEXT("required_event"), TEXT("object"), TEXT("{payload_struct?, consume_on_select?}; trigger OnEvent only"))
			.Optional(TEXT("delegate"), TEXT("object"), TEXT("{kind: node, node_id, property_path|completion, struct_part?}; required for trigger OnDelegate (UE 5.8+)"))
			.Optional(TEXT("delay"), TEXT("object"), TEXT("{enabled? (default true), duration?, random_variance?} seconds 0..25; not on completion triggers"))
			.Optional(TEXT("reactivate_target_state"), TEXT("string"), TEXT("Default, ForceChanged or ForceSustained (UE 5.8+)"))
			.Optional(TEXT("payloads"), TEXT("array"), TEXT("[{struct, data?}] of FStateTreeTransitionPayloadBase structs (UE 5.9+)"))
			.Optional(TEXT("priority"), TEXT("string"), TEXT("Transition priority"))
			.Optional(TEXT("enabled"), TEXT("boolean"), TEXT("Transition enabled (default true)"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after mutation"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist package after mutation"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Required stale-write guard for transition mutation")),
		FCortexCommandInfo{ TEXT("remove_transition"), TEXT("Remove a StateTree transition") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Required(TEXT("transition_id"), TEXT("string"), TEXT("Transition GUID or index token"))
			.Optional(TEXT("state_id"), TEXT("string"), TEXT("Owning state GUID"))
			.Optional(TEXT("state_path"), TEXT("string"), TEXT("Owning state path"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after mutation"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist package after mutation"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Required stale-write guard for transition mutation")),
		FCortexCommandInfo{ TEXT("set_transition_properties"), TEXT("Set transition fields") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Required(TEXT("transition_id"), TEXT("string"), TEXT("Transition GUID or index token"))
			.Required(TEXT("properties"), TEXT("object"), TEXT("Any of trigger, event_tag, priority, enabled, target, target_state_id, target_state_path, required_event, delay, delegate, reactivate_target_state, payloads (shapes as in add_transition)"))
			.Optional(TEXT("state_id"), TEXT("string"), TEXT("Owning state GUID"))
			.Optional(TEXT("state_path"), TEXT("string"), TEXT("Owning state path"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after mutation"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist package after mutation"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Required stale-write guard for transition mutation")),
		FCortexCommandInfo{ TEXT("get_node_bindings"), TEXT("Report the stored property bindings of StateTree nodes (read-only; never validates, compiles or dirties the asset)") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Optional(TEXT("node_id"), TEXT("string"), TEXT("Editor node ID (the binding struct ID); selects one node"))
			.Optional(TEXT("state_id"), TEXT("string"), TEXT("State GUID; selects every node owned by the state, transition conditions included"))
			.Optional(TEXT("state_path"), TEXT("string"), TEXT("State path; selects every node owned by the state"))
			.Optional(TEXT("direction"), TEXT("string"), TEXT("target, source or both (default both)"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Nodes per page, default 50, maximum 200"))
			.Optional(TEXT("offset"), TEXT("number"), TEXT("Nodes to skip, default 0")),
		FCortexCommandInfo{ TEXT("set_node_properties"), TEXT("Set selected reflected properties of one StateTree node's stored instance data (value-only; keeps the node, its type and every binding)") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Editor node ID (the stable node GUID inspection reports)"))
			.Required(TEXT("properties"), TEXT("object"), TEXT("Dot-delimited instance property path -> JSON value; nested struct members only, no indexed paths or object references"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Stage and report old/new values without mutating (default false)"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after applying; a failure restores the old values (default false)"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist the package after a successful apply/compile (default false)"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Required stale-write guard")),
		FCortexCommandInfo{ TEXT("describe_node_class"), TEXT("Check a node class against a slot and schema by add_node's rules and list its property names (read-only, UE 5.8+)") }
			.Required(TEXT("slot"), TEXT("string"), TEXT("task, single_task, enter_condition, consideration, transition_condition, global_task or evaluator"))
			.Optional(TEXT("class"), TEXT("string"), TEXT("Node struct or class, as for add_node; omit to check only the schema slot"))
			.Optional(TEXT("schema_class"), TEXT("string"), TEXT("Schema of an asset to be created; exactly one of schema_class or asset_path"))
			.Optional(TEXT("asset_path"), TEXT("string"), TEXT("Existing asset whose schema applies")),
		FCortexCommandInfo{ TEXT("add_node"), TEXT("Add a task, condition, consideration, evaluator or global task node; returns the new node_id (UE 5.8+)") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Required(TEXT("slot"), TEXT("string"), TEXT("task, single_task, enter_condition, consideration, transition_condition, global_task or evaluator"))
			.Required(TEXT("class"), TEXT("string"), TEXT("Native node struct path, or a Blueprint (_C) or native class deriving the slot's StateTree Blueprint base"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Required stale-write guard"))
			.Optional(TEXT("state_id"), TEXT("string"), TEXT("Owning state GUID (task, single_task, enter_condition, consideration)"))
			.Optional(TEXT("state_path"), TEXT("string"), TEXT("Owning state path (task, single_task, enter_condition, consideration)"))
			.Optional(TEXT("transition_id"), TEXT("string"), TEXT("Owning transition (slot transition_condition)"))
			.Optional(TEXT("index"), TEXT("number"), TEXT("Insert position (default end; not for single_task)"))
			.Optional(TEXT("name"), TEXT("string"), TEXT("Node display name (not for single_task, which takes the state name)"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate and report the planned node without mutating (default false)"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after adding; a failure removes the node again (default false)"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist the package only on full success (default false)")),
		FCortexCommandInfo{ TEXT("move_node"), TEXT("Reorder a StateTree node or move it to a compatible slot or owner, keeping its ID and bindings (UE 5.8+)") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Editor node ID"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Required stale-write guard"))
			.Optional(TEXT("index"), TEXT("number"), TEXT("Final position in the destination (default end)"))
			.Optional(TEXT("new_slot"), TEXT("string"), TEXT("Destination slot with the same node base (default: current slot)"))
			.Optional(TEXT("new_state_id"), TEXT("string"), TEXT("Destination state GUID"))
			.Optional(TEXT("new_state_path"), TEXT("string"), TEXT("Destination state path"))
			.Optional(TEXT("new_transition_id"), TEXT("string"), TEXT("Destination transition (slot transition_condition)"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after moving; a failure restores the old place (default false)"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist the package only on full success (default false)")),
		FCortexCommandInfo{ TEXT("remove_node"), TEXT("Remove a StateTree node and the bindings that read from or write into it, reporting them (UE 5.8+)") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Required(TEXT("node_id"), TEXT("string"), TEXT("Editor node ID"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Required stale-write guard"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Report the node and the bindings that would be removed without mutating (default false)"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after removing; a failure restores node and bindings (default false)"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist the package only on full success (default false)")),
		FCortexCommandInfo{ TEXT("add_binding"), TEXT("Bind a node property or OnDelegate transition to a node output, parameter, context value or delegate dispatcher") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Required(TEXT("target"), TEXT("object"), TEXT("{node_id|transition_id, property_path, struct_part?}"))
			.Required(TEXT("source"), TEXT("object"), TEXT("{kind: node|state_parameter|tree_parameter|context, node_id?, struct_part?, state_id?|state_path?, context_name?, property_path?, completion?: Succeeds|Fails|Completes}"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Required stale-write guard"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Validate and report the binding without mutating (default false)"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after binding; a failure restores the previous bindings (default false)"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist the package only on full success (default false)")),
		FCortexCommandInfo{ TEXT("remove_binding"), TEXT("Remove a StateTree property binding by the binding_id get_node_bindings reports") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Required(TEXT("binding_id"), TEXT("string"), TEXT("<target struct GUID>:<target path>; an absent binding is a no-op"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Required stale-write guard"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Report the binding that would be removed (default false)"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after removing; a failure restores the binding (default false)"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist the package only on full success (default false)")),
		FCortexCommandInfo{ TEXT("replace_node"), TEXT("Replace Blueprint StateTree nodes by native ones in place, keeping the editor node ID and every binding keyed by it") }
			.Required(TEXT("asset_path"), TEXT("string"), TEXT("Asset path"))
			.Required(TEXT("expected_fingerprint"), TEXT("object"), TEXT("Required stale-write guard"))
			.Optional(TEXT("node_id"), TEXT("string"), TEXT("Editor node ID of the node to replace; mutually exclusive with blueprint_class"))
			.Optional(TEXT("blueprint_class"), TEXT("string"), TEXT("Replace every node of this Blueprint class in one transaction"))
			.Optional(TEXT("new_node_struct"), TEXT("string"), TEXT("Path of a native node struct deriving the slot's base; mutually exclusive with new_node_class"))
			.Optional(TEXT("new_node_class"), TEXT("string"), TEXT("Path of a native (non-Blueprint, concrete) Blueprint-base class; the wrapper is kept"))
			.Optional(TEXT("property_map"), TEXT("object"), TEXT("\"OldProperty\": \"NewProperty\" renames applied to the values and to the binding paths"))
			.Optional(TEXT("acknowledged_losses"), TEXT("array"), TEXT("Keys of the dry run's required_acknowledgment to drop on purpose"))
			.Optional(TEXT("dry_run"), TEXT("boolean"), TEXT("Plan only (default false)"))
			.Optional(TEXT("compile"), TEXT("boolean"), TEXT("Compile after the replacement (default true)"))
			.Optional(TEXT("save"), TEXT("boolean"), TEXT("Persist the package only on full success (default false)")),
		FCortexCommandInfo{ TEXT("get_runtime_state"), TEXT("Report the StateTree components of the running PIE world (read-only)") }
			.Optional(TEXT("asset_path"), TEXT("string"), TEXT("Only components using this StateTree asset"))
			.Optional(TEXT("actor"), TEXT("string"), TEXT("Only this actor's components")),
	};
}
