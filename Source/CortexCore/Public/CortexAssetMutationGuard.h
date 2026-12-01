#pragma once

#include "CoreMinimal.h"

class UObject;

/** Provenance recorded with a failed-recovery block; empty fields mean the blocking operation recorded none. */
struct CORTEXCORE_API FCortexAssetBlockInfo
{
	FString Reason;
	/** Compact domain JSON the blocking operation can use later to prove the asset is back at its pre-call state. */
	FString RecoveryProof;
	/** Verification checks that failed, for example snapshot, fingerprint, graphs, generated_state, recovery_compile. */
	TArray<FString> FailedChecks;
};

/**
 * Process-lifetime fail-closed guard for assets whose recovery could not be verified.
 * A block lasts until the package is reloaded from disk (core.reload_asset), a domain command clears it after
 * re-verifying the recorded recovery proof, or the Editor exits.
 */
class CORTEXCORE_API FCortexAssetMutationGuard
{
public:
	static void Block(const UObject* Asset, const FString& Reason,
		const FString& RecoveryProof = FString(), const TArray<FString>& FailedChecks = TArray<FString>());
	static bool IsBlocked(const UObject* Asset, FString& OutReason);
	static bool IsPathBlocked(const FString& AssetPath, FString& OutReason);
	/** Copies the recorded block of the asset; false when it is not blocked. */
	static bool GetBlockInfo(const UObject* Asset, FCortexAssetBlockInfo& OutInfo);
	/** Path lookup with the same resolution as IsPathBlocked (mount path, package path or resolved object path). */
	static bool GetPathBlockInfo(const FString& AssetPath, FCortexAssetBlockInfo& OutInfo);
	/** Clears every block inside the package; call only once its in-memory state was replaced from disk. Returns true if a block was cleared. */
	static bool ClearPackage(const FString& PackageName);
	/** Removes one asset's block; call only after the recovery proof was re-verified. Returns true when it was blocked. */
	static bool Unblock(const UObject* Asset);
};
