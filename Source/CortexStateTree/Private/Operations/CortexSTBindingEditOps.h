#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;
struct FCortexSTAssetContext;

/**
 * statetree.add_binding / remove_binding: author editor property and delegate bindings. Both sides are validated with the rules
 * of the editor and the compiler before anything is written; each call is one transaction (CortexSTEdit).
 */
class FCortexSTBindingEditOps
{
public:
	static FCortexCommandResult AddBinding(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult RemoveBinding(const TSharedPtr<FJsonObject>& Params);
	/**
	 * add_binding's rules for a listener source on this stored OnDelegate transition, then replaces its DelegateListener
	 * binding. Writes nothing on refusal; the caller owns the transaction.
	 */
	static bool BindTransitionListener(
		const FCortexSTAssetContext& Context,
		const FGuid& TransitionId,
		const TSharedPtr<FJsonObject>& Source,
		FCortexCommandResult& OutError);
};
