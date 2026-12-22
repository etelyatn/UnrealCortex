#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

/**
 * statetree.add_node / move_node / remove_node: create, reorder or reparent, and delete editor nodes in every node slot.
 * Each call is one transaction; a failed compile, readback or save restores the pre-call node and binding arrays.
 * A move keeps the node ID (the key of its bindings) and never drops a binding; a remove reports every binding it deletes.
 */
class FCortexSTNodeEditOps
{
public:
	static FCortexCommandResult AddNode(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult MoveNode(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult RemoveNode(const TSharedPtr<FJsonObject>& Params);
};
