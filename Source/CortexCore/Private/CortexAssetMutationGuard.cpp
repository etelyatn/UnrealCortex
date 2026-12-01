#include "CortexAssetMutationGuard.h"
#include "CortexEditorUtils.h"
#include "Misc/PackageName.h"
#include "UObject/Object.h"

namespace
{
FCriticalSection GuardLock;
TMap<FString, FCortexAssetBlockInfo> BlockedAssets;
}

void FCortexAssetMutationGuard::Block(const UObject* Asset, const FString& Reason, const FString& RecoveryProof,
	const TArray<FString>& FailedChecks)
{
	if (!Asset) return;
	FCortexAssetBlockInfo Info;
	Info.Reason = Reason;
	Info.RecoveryProof = RecoveryProof;
	Info.FailedChecks = FailedChecks;
	FScopeLock Lock(&GuardLock);
	BlockedAssets.FindOrAdd(Asset->GetPathName()) = MoveTemp(Info);
}

bool FCortexAssetMutationGuard::IsBlocked(const UObject* Asset, FString& OutReason)
{
	FCortexAssetBlockInfo Info;
	if (!Asset || !GetBlockInfo(Asset, Info)) return false;
	OutReason = Info.Reason;
	return true;
}

bool FCortexAssetMutationGuard::GetBlockInfo(const UObject* Asset, FCortexAssetBlockInfo& OutInfo)
{
	OutInfo = FCortexAssetBlockInfo();
	if (!Asset) return false;
	FScopeLock Lock(&GuardLock);
	if (const FCortexAssetBlockInfo* Info = BlockedAssets.Find(Asset->GetPathName()))
	{
		OutInfo = *Info;
		return true;
	}
	return false;
}

bool FCortexAssetMutationGuard::GetPathBlockInfo(const FString& AssetPath, FCortexAssetBlockInfo& OutInfo)
{
	OutInfo = FCortexAssetBlockInfo();
	if (AssetPath.IsEmpty()) return false;
	FScopeLock Lock(&GuardLock);
	auto FindBlockedPath = [&OutInfo](const FString& Path)
	{
		if (const FCortexAssetBlockInfo* Info = BlockedAssets.Find(Path))
		{
			OutInfo = *Info;
			return true;
		}
		return false;
	};
	if (FindBlockedPath(AssetPath)) return true;
	const FString NormalizedPath = FCortexEditorUtils::NormalizeMountedContentPath(AssetPath);
	if (FindBlockedPath(NormalizedPath)) return true;
	const FString RequestedPackage = FPackageName::ObjectPathToPackageName(NormalizedPath);
	for (const TPair<FString, FCortexAssetBlockInfo>& Pair : BlockedAssets)
	{
		if (FPackageName::ObjectPathToPackageName(Pair.Key) == RequestedPackage)
		{
			OutInfo = Pair.Value;
			return true;
		}
	}
	if (const UObject* ResolvedAsset = StaticFindObject(UObject::StaticClass(), nullptr, *NormalizedPath))
	{
		return FindBlockedPath(ResolvedAsset->GetPathName());
	}
	return false;
}

bool FCortexAssetMutationGuard::IsPathBlocked(const FString& AssetPath, FString& OutReason)
{
	OutReason.Reset();
	FCortexAssetBlockInfo Info;
	if (!GetPathBlockInfo(AssetPath, Info)) return false;
	OutReason = Info.Reason;
	return true;
}

bool FCortexAssetMutationGuard::ClearPackage(const FString& PackageName)
{
	if (PackageName.IsEmpty()) return false;
	FScopeLock Lock(&GuardLock);
	const int32 CountBefore = BlockedAssets.Num();
	for (auto It = BlockedAssets.CreateIterator(); It; ++It)
	{
		if (FPackageName::ObjectPathToPackageName(It.Key()) == PackageName)
		{
			It.RemoveCurrent();
		}
	}
	return BlockedAssets.Num() != CountBefore;
}

bool FCortexAssetMutationGuard::Unblock(const UObject* Asset)
{
	if (!Asset) return false;
	FScopeLock Lock(&GuardLock);
	return BlockedAssets.Remove(Asset->GetPathName()) > 0;
}
