#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

/**
 * statetree.describe_node_class: read-only check of one (slot, class) pair against a schema, by add_node's rules, so a caller can
 * refuse a bad plan before creating or changing anything.
 *
 * statetree.add_node / move_node / remove_node: create, reorder or reparent, and delete editor nodes in every node slot.
 * Each call is one transaction; a failed compile, readback or save restores the pre-call node and binding arrays.
 * A move keeps the node ID (the key of its bindings) and never drops a binding; a remove reports every binding it deletes.
 */
class FCortexSTNodeEditOps
{
public:
	static FCortexCommandResult DescribeNodeClass(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult AddNode(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult MoveNode(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult RemoveNode(const TSharedPtr<FJsonObject>& Params);
};
