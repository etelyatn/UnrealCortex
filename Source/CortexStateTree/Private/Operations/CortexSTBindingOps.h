#pragma once

#include "CoreMinimal.h"
#include "CortexSTCompat.h"
#include "CortexSTNodeLocator.h"
#include "CortexSTTypes.h"
#include "CortexTypes.h"

class FJsonObject;
class FJsonValue;

/**
 * statetree.get_node_bindings: per-node binding inspection (read-only). Never validates, compiles or dirties the asset.
 *
 * Params: asset_path, node_id? | state_id? | state_path?, direction? ("target"|"source"|"both", default both), limit? (default 50, max 200), offset?.
 * With no selector it pages every node that has at least one binding. Bindings are selected by the editor node ID and by the node-struct
 * ID (FStateTreeEditorNode::GetNodeID, StateTreeEditorNode.h:104-107), which task-completion bindings use as their source.
 */
class FCortexSTBindingOps
{
public:
	static FCortexCommandResult GetNodeBindings(const TSharedPtr<FJsonObject>& Params);

	/**
	 * The unpaged whole-tree report used as content readback by replace_node: every node (slot, owner, node_type, instance type,
	 * as_target/as_source), every stored binding with its resolved owners, and the whole-tree binding count. Two reports of unchanged
	 * content are equal as JSON (FJsonValue::CompareEqual).
	 */
	static TSharedPtr<FJsonObject> BuildTreeReport(const FCortexSTAssetContext& Context);

	/** Number of stored editor bindings in the whole tree. */
	static int32 CountTreeBindings(const FCortexSTAssetContext& Context);

	/** Report of the named nodes (both directions, implicit context included) plus the whole-tree binding count; a node that no longer exists is reported {"node_id", "missing": true}. */
	static TSharedPtr<FJsonObject> BuildNodesReport(const FCortexSTAssetContext& Context, const TArray<FGuid>& NodeIds);

	/** A binding's identity: the engine stores one binding per exact target path and no ID of its own. */
	static FString MakeBindingId(const FGuid& TargetStructId, const FString& TargetPath);

	/** The get_node_bindings binding object of one stored or planned binding. */
	static TSharedPtr<FJsonObject> BuildBindingJson(const FCortexSTAssetContext& Context, const CortexSTCompat::FBindingInfo& Binding);

	/** Compact list of every stored binding (binding_id, kind, source/target paths and node IDs) for dump_tree. */
	static TArray<TSharedPtr<FJsonValue>> BuildBindingList(const FCortexSTAssetContext& Context);
};
