#pragma once

#include "CoreMinimal.h"
#include "CortexAssetMutationGuard.h"
#include "Kismet2/KismetEditorUtilities.h"

class FJsonObject;
class UBlueprint;
struct FCortexCommandResult;

/**
 * Shared skeleton for guarded Blueprint migration commands.
 *
 * Sequence: refuse blocked assets, check expected_fingerprint, snapshot, then (unless dry_run) one transaction,
 * journal, Capture, Apply, optional VerifyBeforeCompile, at most one compile, Verify (readback). Any failure restores the Blueprint: an explicit undo of
 * the guarded transaction, then a reconcile from the generic journal (parent, NewVariables, interfaces, a DuplicateObject
 * copy of every graph and the SCS/ICH template properties), then the caller's Restore for operation-owned state, then
 * exactly one recovery compile (same options as the failed compile when the parent changed in the run).
 * "restored" is reported only when the #124 snapshot, the migration fingerprint (graph_authoring_hash included), the
 * generated-state digest (when compiling) and the caller's DigestExtra all equal the pre-call values; otherwise the asset
 * is blocked through FCortexAssetMutationGuard.
 *
 * FScopedTransaction::Cancel() only discards the undo record; it restores nothing, so it is never the recovery.
 *
 * The outcome object (Data on success, ErrorDetails on failure) carries: dry_run, apply_status
 * (dry_run|applied|failed), changed, compile_status, error_count, warning_count, diagnostics, readback_status
 * (matched|mismatched|skipped), rollback_status (not_needed|restored|unverified), saved, save_status, blocked,
 * dirty_before, dirty_after, fingerprint_before, fingerprint_after.
 */
class FCortexBPGuardedRun
{
public:
	struct FSpec
	{
		FString OpName;
		UBlueprint* Blueprint = nullptr;
		bool bDryRun = false;
		bool bCompile = true;
		bool bSave = false;
		EBlueprintCompileOptions CompileOptions = EBlueprintCompileOptions::None;
		/** Optional expected_fingerprint object, checked through FCortexBPMigrationGuard. */
		TSharedPtr<FJsonObject> Expected;
		/** Snapshot sections compared to prove a restoration; empty selects every section. */
		TSet<FString> SnapshotSections;

		/** Optional: records operation-owned state (binding paths, local variables, bound-event names, instance values) before Apply. */
		TFunction<bool(UBlueprint* Blueprint, FString& OutError)> Capture;

		/** Mutates the Blueprint. Returns false with OutError to fail the run. Not called on dry_run. */
		TFunction<bool(UBlueprint* Blueprint, FString& OutError)> Apply;

		/**
		 * Optional: reads the mutation back from the live objects before the compile (compile can rebuild or discard what the
		 * prediction was made on). A failure is a readback mismatch (READBACK_MISMATCH) and restores like any other failure.
		 */
		TFunction<bool(UBlueprint* Blueprint, FString& OutError)> VerifyBeforeCompile;

		/** Reads the result back; bCompiled tells whether the compiled state may be inspected. Not called on dry_run. */
		TFunction<bool(UBlueprint* Blueprint, bool bCompiled, FString& OutError)> Verify;

		/** Optional: puts the state recorded by Capture back; runs after the generic restore, before the recovery compile. */
		TFunction<bool(UBlueprint* Blueprint, FString& OutError)> Restore;

		/**
		 * Whether a failure first undoes the guarded transaction in the editor (default). A migration whose pre-state is not a
		 * state the engine can rebuild through the undo (a variable declared next to a native property of the same name: the
		 * skeleton rebuild logs an internal compiler error) restores from the generic journal alone and discards the record.
		 */
		bool bUndoOnFailure = true;

		/**
		 * With bUndoOnFailure=false: still record the guarded transaction, so a successful run is one editor undo step, and drop
		 * the record on failure (Cancel() restores nothing; the generic journal does the restoring). For a mutation the engine
		 * itself performs in nested transactions whose undo can leave a half-restored pin graph (MovePinLinks onto a node the
		 * mutation created): the failure path must not run that undo, but a success is a normal undoable step.
		 */
		bool bRecordUndoStep = false;

		/**
		 * Optional: puts back state that only exists once the recovery compile has rebuilt the class (CDO defaults and loaded
		 * instance values under the old member names). Runs after the recovery compile, before the restoration is verified.
		 */
		TFunction<bool(UBlueprint* Blueprint, FString& OutError)> PostRecovery;

		/** Optional: digest of operation-owned state, compared before the run and after a restoration. */
		TFunction<FString(UBlueprint* Blueprint)> DigestExtra;

		/**
		 * Journals the values of the generated class's default object (properties the #124 snapshot tracks, declared by a native or parent
		 * class, without strong object references) as owned copies and writes back, with FProperty::Identical/CopyCompleteValue, every value
		 * that differs after the recovery compile. The compile after a mutation regenerates the CDO and can leave a value different from the
		 * pre-call state; the editor undo and the generic journal do not cover it. Values of the Blueprint's own variables are restored by the
		 * journaled variable defaults and the recovery compile, not by this flag.
		 */
		bool bJournalCdo = false;

		/**
		 * A run reports the other loaded packages it marked dirty as dirty_packages [{package, file}] (newly dirty only:
		 * clean before the first mark, dirty now) plus dirty_instruction on success, and as reload_packages
		 * [{package, file, was_dirty_before}] with a reload_instruction on failure (a compile reinstances dependents and
		 * embedded widget instances, which neither the undo nor the journal restore). The target Blueprint's own package
		 * is never listed in either array.
		 */
		bool bReportDirtiedPackages = false;
	};

	static FCortexCommandResult Execute(const FSpec& Spec);

	/**
	 * True when the recorded block can be cleared without a reload: a recovery proof was stored and every failed
	 * check is a compiled-state check (generated_state, recovery_compile). The clear command still re-verifies the proof.
	 */
	static bool IsBlockClearableWithoutReload(const FCortexAssetBlockInfo& Info);

	/**
	 * blueprint_cmd clear_recovery_block: re-verifies the recorded pre-call snapshot, migration fingerprint and graph
	 * authoring hash, then clears the failed-recovery block. Params: asset_path (required), dry_run (default false).
	 */
	static FCortexCommandResult ClearRecoveryBlock(const TSharedPtr<FJsonObject>& Params);

#if WITH_DEV_AUTOMATION_TESTS
	/** Test hook run after the restoration and before it is verified (fault injection). */
	static void SetPostRestoreHookForTest(TFunction<void(UBlueprint*)> Hook);
	static void ClearPostRestoreHookForTest();

	/** Test hook: skip the editor undo so the generic journal alone has to restore. */
	static void SetSkipUndoForTest(bool bSkip);

	/** Test hook: the save step answers SAVE_FAILED without touching the disk (the engine treats a real save failure as fatal). */
	static void SetForceSaveFailureForTest(bool bForce);
#endif
};
