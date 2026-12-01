#include "Misc/AutomationTest.h"

#include "CortexAdoptTestHelpers.h"
#include "CortexAssetMutationGuard.h"
#include "CortexBPCommandHandler.h"
#include "CortexBPRenameMemberTestSupport.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Misc/ScopeExit.h"
#include "Operations/CortexBPCompileSupport.h"
#include "Operations/CortexBPGuardedRun.h"

namespace CortexRecoveryBlockTest
{
	FCortexCommandResult RunBlueprint(FCortexCommandRouter& Router, const TCHAR* Command, const TSharedPtr<FJsonObject>& Params)
	{
		return Router.Execute(FString(TEXT("blueprint.")) + Command, Params);
	}

	TSharedPtr<FJsonObject> RenameVariableParams(UBlueprint* Blueprint, const TCHAR* Old, const TCHAR* New)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		Params->SetStringField(TEXT("kind"), TEXT("variable"));
		Params->SetStringField(TEXT("old"), Old);
		Params->SetStringField(TEXT("new"), New);
		return Params;
	}

	TSharedPtr<FJsonObject> ClearParams(UBlueprint* Blueprint)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
		return Params;
	}

	bool RecoveryBoolField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Name)
	{
		bool bValue = false;
		if (Object.IsValid())
		{
			Object->TryGetBoolField(Name, bValue);
		}
		return bValue;
	}

	FString RecoveryStringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Name)
	{
		FString Value;
		if (Object.IsValid())
		{
			Object->TryGetStringField(Name, Value);
		}
		return Value;
	}

	bool RecoveryActionsContain(const TSharedPtr<FJsonObject>& Object, const TCHAR* Needle)
	{
		const TArray<TSharedPtr<FJsonValue>>* Actions = nullptr;
		if (!Object.IsValid() || !Object->TryGetArrayField(TEXT("next_actions"), Actions) || Actions == nullptr)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Action : *Actions)
		{
			FString Text;
			if (Action.IsValid() && Action->TryGetString(Text) && Text.Contains(Needle))
			{
				return true;
			}
		}
		return false;
	}

	/** Reports the first CompilesToForce compiles as errors; the engine compile still runs. */
	struct FForcedCompileErrors
	{
		explicit FForcedCompileErrors(int32 CompilesToForce)
		{
			FCortexBPCompileSupport::SetCompileOutcomeOverrideForTest(
				[CompilesToForce](int32 Index, FCortexBPCompileOutcome& Outcome)
				{
					if (Index <= CompilesToForce)
					{
						Outcome.ErrorCount = 1;
						Outcome.Status = TEXT("error");
					}
				});
		}
		~FForcedCompileErrors()
		{
			FCortexBPCompileSupport::ClearCompileOutcomeOverrideForTest();
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPRecoveryBlockTest,
	"Cortex.Blueprint.RecoveryBlock",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPRecoveryBlockTest::RunTest(const FString& Parameters)
{
	using namespace CortexAdoptTest;
	using namespace CortexReparentTest;
	using namespace CortexRenameTest;
	using namespace CortexRecoveryBlockTest;

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("blueprint"), TEXT("Cortex Blueprint"), TEXT("1.0.0"), MakeShared<FCortexBPCommandHandler>());

	// --- a block whose only failed check is the recovery compile can be cleared without a reload ---
	UBlueprint* Blueprint = MakeBlueprint(TEXT("BP_RecoveryBlock"), AActor::StaticClass());
	if (!TestNotNull(TEXT("Blueprint"), Blueprint))
	{
		return false;
	}
	AddVariable(Blueprint, TEXT("Alpha"), BoolPin());
	AddVariable(Blueprint, TEXT("Beta"), BoolPin());
	FKismetEditorUtilities::CompileBlueprint(Blueprint);

	{
		const FForcedCompileErrors Errors(2);
		const FCortexCommandResult Failed = RunBlueprint(Router, TEXT("rename_member"), RenameVariableParams(Blueprint, TEXT("Alpha"), TEXT("Gamma")));
		TestFalse(TEXT("The forced compile failure fails the command"), Failed.bSuccess);
		TestEqual(TEXT("Compile failure code"), Failed.ErrorCode, FString(CortexErrorCodes::CompileFailed));
		if (TestTrue(TEXT("Failure details"), Failed.ErrorDetails.IsValid()))
		{
			TestTrue(TEXT("The asset is blocked"), RecoveryBoolField(Failed.ErrorDetails, TEXT("blocked")));
			TestTrue(TEXT("Block is clearable without a reload"), RecoveryBoolField(Failed.ErrorDetails, TEXT("block_clearable_without_reload")));
			TestEqual(TEXT("In-memory state"), RecoveryStringField(Failed.ErrorDetails, TEXT("in_memory_state")),
				FString(TEXT("content_restored_compiled_state_unverified")));
		}
	}

	FString BlockReason;
	TestTrue(TEXT("The fixture is blocked"), FCortexAssetMutationGuard::IsBlocked(Blueprint, BlockReason));

	// A later mutation refuses and names the verified unblock.
	const FCortexCommandResult Refused = RunBlueprint(Router, TEXT("rename_member"), RenameVariableParams(Blueprint, TEXT("Beta"), TEXT("Delta")));
	TestFalse(TEXT("A blocked asset refuses a later mutation"), Refused.bSuccess);
	TestEqual(TEXT("Blocked mutation code"), Refused.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
	if (TestTrue(TEXT("Refusal details"), Refused.ErrorDetails.IsValid()))
	{
		TestTrue(TEXT("The refusal is clearable"), RecoveryBoolField(Refused.ErrorDetails, TEXT("block_clearable_without_reload")));
		TestTrue(TEXT("The refusal carries the block reason"), RecoveryStringField(Refused.ErrorDetails, TEXT("block_reason")).Contains(TEXT("recovery_compile")));
	}

	// dry_run verifies and clears nothing.
	TSharedPtr<FJsonObject> DryClear = ClearParams(Blueprint);
	DryClear->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult DryRun = RunBlueprint(Router, TEXT("clear_recovery_block"), DryClear);
	TestTrue(TEXT("The dry run verifies a clearable block"), DryRun.bSuccess);
	if (TestTrue(TEXT("Dry-run data"), DryRun.Data.IsValid()))
	{
		TestTrue(TEXT("... would clear"), RecoveryBoolField(DryRun.Data, TEXT("would_clear")));
		TestFalse(TEXT("... but cleared nothing"), RecoveryBoolField(DryRun.Data, TEXT("cleared")));
		TestTrue(TEXT("... and the asset stays blocked"), RecoveryBoolField(DryRun.Data, TEXT("blocked")));
		TestTrue(TEXT("The matching fingerprint is reported"), RecoveryBoolField(DryRun.Data, TEXT("fingerprint_matches")));
	}
	TestTrue(TEXT("The dry run did not clear the block"), FCortexAssetMutationGuard::IsBlocked(Blueprint, BlockReason));

	// The real call clears it, and the next mutation runs.
	const FCortexCommandResult Cleared = RunBlueprint(Router, TEXT("clear_recovery_block"), ClearParams(Blueprint));
	TestTrue(TEXT("The block is cleared"), Cleared.bSuccess);
	if (TestTrue(TEXT("Clear data"), Cleared.Data.IsValid()))
	{
		TestTrue(TEXT("... cleared"), RecoveryBoolField(Cleared.Data, TEXT("cleared")));
		TestFalse(TEXT("... no longer blocked"), RecoveryBoolField(Cleared.Data, TEXT("blocked")));
		TestTrue(TEXT("... snapshot matched"), RecoveryBoolField(Cleared.Data, TEXT("snapshot_matches")));
		TestTrue(TEXT("... graph hash matched"), RecoveryBoolField(Cleared.Data, TEXT("graph_hash_matches")));
		TestTrue(TEXT("... failed checks are reported"), RecoveryStringField(Cleared.Data, TEXT("block_reason")).Contains(TEXT("recovery_compile")));
	}
	TestFalse(TEXT("The guard entry is gone"), FCortexAssetMutationGuard::IsBlocked(Blueprint, BlockReason));

	const FCortexCommandResult AfterClear = RunBlueprint(Router, TEXT("rename_member"), RenameVariableParams(Blueprint, TEXT("Beta"), TEXT("Delta")));
	TestTrue(TEXT("A mutation runs after the clear"), AfterClear.bSuccess);

	// The command contract is strict.
	{
		TSharedPtr<FJsonObject> Unknown = ClearParams(Blueprint);
		Unknown->SetStringField(TEXT("bogus"), TEXT("x"));
		TestFalse(TEXT("An unknown param is refused"), RunBlueprint(Router, TEXT("clear_recovery_block"), Unknown).bSuccess);
		TSharedPtr<FJsonObject> BadType = ClearParams(Blueprint);
		BadType->SetStringField(TEXT("dry_run"), TEXT("yes"));
		const FCortexCommandResult BadTypeResult = RunBlueprint(Router, TEXT("clear_recovery_block"), BadType);
		TestFalse(TEXT("A non-boolean dry_run is refused"), BadTypeResult.bSuccess);
		TestEqual(TEXT("... as INVALID_FIELD"), BadTypeResult.ErrorCode, FString(CortexErrorCodes::InvalidField));
	}

	// An unblocked asset reports that there is nothing to clear.
	const FCortexCommandResult NotBlocked = RunBlueprint(Router, TEXT("clear_recovery_block"), ClearParams(Blueprint));
	TestTrue(TEXT("An unblocked asset succeeds"), NotBlocked.bSuccess);
	if (TestTrue(TEXT("Unblocked data"), NotBlocked.Data.IsValid()))
	{
		TestFalse(TEXT("... cleared nothing"), RecoveryBoolField(NotBlocked.Data, TEXT("cleared")));
		TestFalse(TEXT("... not blocked"), RecoveryBoolField(NotBlocked.Data, TEXT("blocked")));
	}
	RetireBlueprint(Blueprint);

	// --- drift after the failure is refused ---
	UBlueprint* Drifted = MakeBlueprint(TEXT("BP_RecoveryBlockDrift"), AActor::StaticClass());
	if (TestNotNull(TEXT("Drift blueprint"), Drifted))
	{
		AddVariable(Drifted, TEXT("Alpha"), BoolPin());
		FKismetEditorUtilities::CompileBlueprint(Drifted);
		{
			const FForcedCompileErrors Errors(2);
			const FCortexCommandResult Failed = RunBlueprint(Router, TEXT("rename_member"), RenameVariableParams(Drifted, TEXT("Alpha"), TEXT("Gamma")));
			TestFalse(TEXT("The drift fixture is blocked"), Failed.bSuccess);
		}
		AddVariable(Drifted, TEXT("Drifted"), BoolPin());
		const FCortexCommandResult RefusedClear = RunBlueprint(Router, TEXT("clear_recovery_block"), ClearParams(Drifted));
		TestFalse(TEXT("A changed asset refuses the clear"), RefusedClear.bSuccess);
		TestEqual(TEXT("... as STALE_PRECONDITION"), RefusedClear.ErrorCode, FString(CortexErrorCodes::StalePrecondition));
		TestTrue(TEXT("... and stays blocked"), FCortexAssetMutationGuard::IsBlocked(Drifted, BlockReason));
		RetireBlueprint(Drifted);
	}

	// --- a block whose content check failed cannot be cleared without a reload ---
	UBlueprint* Corrupted = MakeBlueprint(TEXT("BP_RecoveryBlockCorrupt"), AActor::StaticClass());
	if (TestNotNull(TEXT("Corrupt blueprint"), Corrupted))
	{
		AddVariable(Corrupted, TEXT("Existing"), BoolPin());
		FKismetEditorUtilities::CompileBlueprint(Corrupted);

		FCortexBPGuardedRun::FSpec Spec;
		Spec.OpName = TEXT("guarded_test");
		Spec.Blueprint = Corrupted;
		Spec.bCompile = true;
		Spec.Apply = [](UBlueprint* Target, FString&)
		{
			return FBlueprintEditorUtils::AddMemberVariable(Target, TEXT("Injected"), BoolPin());
		};
		Spec.Verify = [](UBlueprint*, bool, FString& OutError)
		{
			OutError = TEXT("forced");
			return false;
		};
		FCortexBPGuardedRun::SetPostRestoreHookForTest([](UBlueprint* Target)
		{
			FBlueprintEditorUtils::AddMemberVariable(Target, TEXT("CorruptedRestore"), BoolPin());
		});
		const FCortexCommandResult Blocked = FCortexBPGuardedRun::Execute(Spec);
		FCortexBPGuardedRun::ClearPostRestoreHookForTest();
		TestFalse(TEXT("The corrupted run is blocked"), Blocked.bSuccess);

		FCortexBPCommandHandler Handler;
		const FCortexCommandResult ContentRefused = Handler.Execute(TEXT("clear_recovery_block"), ClearParams(Corrupted));
		TestFalse(TEXT("A content-failed block refuses the clear"), ContentRefused.bSuccess);
		TestEqual(TEXT("... as INVALID_OPERATION"), ContentRefused.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
		if (TestTrue(TEXT("Content refusal details"), ContentRefused.ErrorDetails.IsValid()))
		{
			TestTrue(TEXT("... still blocked"), RecoveryBoolField(ContentRefused.ErrorDetails, TEXT("blocked")));
			const TArray<TSharedPtr<FJsonValue>>* FailedChecks = nullptr;
			bool bSnapshotFailed = false;
			if (ContentRefused.ErrorDetails->TryGetArrayField(TEXT("failed_checks"), FailedChecks) && FailedChecks != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& Check : *FailedChecks)
				{
					FString Name;
					if (Check.IsValid() && Check->TryGetString(Name) && Name == TEXT("snapshot"))
					{
						bSnapshotFailed = true;
					}
				}
			}
			TestTrue(TEXT("... snapshot check reported"), bSnapshotFailed);
		}
		TestTrue(TEXT("The corrupted asset stays blocked"), FCortexAssetMutationGuard::IsBlocked(Corrupted, BlockReason));

		// The pre-dispatch refusal of a later mutation must not offer an unblock that cannot work.
		const FCortexCommandResult MutationRefused = RunBlueprint(Router, TEXT("rename_member"),
			RenameVariableParams(Corrupted, TEXT("Existing"), TEXT("Renamed")));
		TestFalse(TEXT("A later mutation is refused on the content-failed block"), MutationRefused.bSuccess);
		if (TestTrue(TEXT("Mutation refusal details"), MutationRefused.ErrorDetails.IsValid()))
		{
			TestFalse(TEXT("... not clearable"), RecoveryBoolField(MutationRefused.ErrorDetails, TEXT("block_clearable_without_reload")));
			TestTrue(TEXT("... names the reload"), RecoveryActionsContain(MutationRefused.ErrorDetails, TEXT("core.reload_asset")));
			TestFalse(TEXT("... does not offer the unblock"), RecoveryActionsContain(MutationRefused.ErrorDetails, TEXT("clear_recovery_block")));
		}
		RetireBlueprint(Corrupted);
	}

	// --- a block recorded without a recovery proof needs a reload ---
	UBlueprint* NoProof = MakeBlueprint(TEXT("BP_RecoveryBlockNoProof"), AActor::StaticClass());
	if (TestNotNull(TEXT("No-proof blueprint"), NoProof))
	{
		FCortexAssetMutationGuard::Block(NoProof, TEXT("forced recovery verification failure"));
		const FCortexCommandResult RefusedNoProof = RunBlueprint(Router, TEXT("clear_recovery_block"), ClearParams(NoProof));
		TestFalse(TEXT("A proof-less block refuses the clear"), RefusedNoProof.bSuccess);
		TestEqual(TEXT("... as INVALID_OPERATION"), RefusedNoProof.ErrorCode, FString(CortexErrorCodes::InvalidOperation));
		if (TestTrue(TEXT("No-proof refusal details"), RefusedNoProof.ErrorDetails.IsValid()))
		{
			TestTrue(TEXT("... still blocked"), RecoveryBoolField(RefusedNoProof.ErrorDetails, TEXT("blocked")));
			TestFalse(TEXT("... not clearable"), RecoveryBoolField(RefusedNoProof.ErrorDetails, TEXT("block_clearable_without_reload")));
			TestTrue(TEXT("... names the reload"), RecoveryActionsContain(RefusedNoProof.ErrorDetails, TEXT("core.reload_asset")));
		}
		TestTrue(TEXT("The proof-less asset stays blocked"), FCortexAssetMutationGuard::IsBlocked(NoProof, BlockReason));
		FCortexAssetMutationGuard::Unblock(NoProof);
		RetireBlueprint(NoProof);
	}

	return true;
}
