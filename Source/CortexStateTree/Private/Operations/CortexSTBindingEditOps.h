#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

/**
 * statetree.add_binding / remove_binding: author editor property and delegate bindings. Both sides are validated with the rules
 * of the editor and the compiler before anything is written; each call is one transaction (CortexSTEdit).
 */
class FCortexSTBindingEditOps
{
public:
	static FCortexCommandResult AddBinding(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult RemoveBinding(const TSharedPtr<FJsonObject>& Params);
};
