#pragma once

#include "CoreMinimal.h"
#include "CortexCommandRouter.h"

/**
 * blueprint.change_variable_type: change the type of a member variable this Blueprint declares and
 * reconstruct every get/set node that names it, on the guarded-run skeleton (dry run, stale-write
 * fingerprint, one transaction, at most one compile, fail-closed readback and journaled recovery).
 *
 * Params: asset_path, variable, type, dry_run?, expected_fingerprint?, compile?=true, save?=false,
 *         acknowledged_losses?.
 */
class FCortexBPChangeVariableTypeOps
{
public:
	static FCortexCommandResult Execute(const TSharedPtr<FJsonObject>& Params);

#if WITH_DEV_AUTOMATION_TESTS
	/** Test hook: runs at the end of the apply step, after every node was reconstructed (fault injection). */
	static void SetPostApplyHookForTest(TFunction<void(class UBlueprint*)> Hook);
	static void ClearPostApplyHookForTest();
#endif
};
