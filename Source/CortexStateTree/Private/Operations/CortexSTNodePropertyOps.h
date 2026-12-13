#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

/**
 * Value-only authoring of the stored instance data of one StateTree editor node.
 * set_node_properties: plan/validate every requested property, then apply them in one
 * transaction, read back, and restore on an optional compile/save failure.
 */
class FCortexSTNodePropertyOps
{
public:
	static FCortexCommandResult SetNodeProperties(const TSharedPtr<FJsonObject>& Params);

	/** Where fault injection can intervene (test-only; same pattern as FCortexSTReplaceNodeOps). */
	enum class EFaultPoint : uint8
	{
		/** In place of the compile: true simulates a failed compile after the apply. */
		Compile,
		/** After the apply: true simulates a readback mismatch. */
		Readback,
		/** In place of the save: true simulates a failed save after a verified readback. */
		Save,
		/** Inside the rollback: the snapshot restore is skipped. */
		SkipRestore,
		/** After the snapshot restore, before its verification: true marks the restore as failed. */
		AfterRestore,
	};

#if WITH_AUTOMATION_TESTS
	static void SetFaultPointForTesting(EFaultPoint Point);
	static void ClearFaultPointForTesting();
#endif
};
