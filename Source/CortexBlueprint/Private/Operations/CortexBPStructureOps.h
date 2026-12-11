#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

class FCortexBPStructureOps
{
public:
	static FCortexCommandResult AddVariable(const TSharedPtr<FJsonObject>& Params);

	/**
	 * blueprint.remove_variable: guarded removal with a dry_run, a stale-write fingerprint, the #125 reference list and
	 * the SaveGame guard. Refuses MEMBER_REFERENCED while a get/set node names the variable unless
	 * remove_referencing_nodes removes them; refuses POTENTIAL_DATA_LOSS for a SaveGame variable until
	 * acknowledged_losses carries exactly its save_game:<variable> keys.
	 * Params: asset_path, name, dry_run?, expected_fingerprint?, compile?=false, save?=false,
	 *         remove_referencing_nodes?, acknowledged_losses?.
	 */
	static FCortexCommandResult RemoveVariable(const TSharedPtr<FJsonObject>& Params);
	static FCortexCommandResult AddFunction(const TSharedPtr<FJsonObject>& Params);

	/**
	 * blueprint.add_function_override: create a function graph that overrides an overridable function
	 * inherited from a parent class or implemented interface. The entry and result terminators take
	 * the parent declaration's signature. Refuses a non-overridable/renamed declaration, a
	 * macro-library Blueprint, a same-named graph (existing override or shadow), and an existing
	 * event-node override. Does not run a full compile or save.
	 * Params: asset_path, name.
	 * Response: added, name, graph_name, override, parent_class, parent_function, is_interface,
	 *           entry_pins, result_pins.
	 */
	static FCortexCommandResult AddFunctionOverride(const TSharedPtr<FJsonObject>& Params);

	static FCortexCommandResult RemoveGraph(const TSharedPtr<FJsonObject>& Params);

#if WITH_DEV_AUTOMATION_TESTS
	/** Test hook: runs inside the apply step after the variable was removed (fault injection). */
	static void SetRemoveVariablePostApplyHookForTest(TFunction<void(class UBlueprint*)> Hook);
	static void ClearRemoveVariablePostApplyHookForTest();
#endif
};

