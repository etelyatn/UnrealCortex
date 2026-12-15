#include "Misc/AutomationTest.h"

#include "CortexAssetMutationGuard.h"
#include "Engine/DataTable.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAssetMutationGuardTest,
	"Cortex.Core.AssetMutationGuard.Provenance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexAssetMutationGuardTest::RunTest(const FString& Parameters)
{
	UPackage* Package = CreatePackage(TEXT("/Game/Temp/CortexGuardProbe"));
	UDataTable* Asset = NewObject<UDataTable>(Package, TEXT("CortexGuardProbe"));
	if (!TestNotNull(TEXT("Probe package"), Package) || !TestNotNull(TEXT("Probe asset"), Asset))
	{
		return false;
	}

	Asset->RowStruct = FTableRowBase::StaticStruct();

	const FString AssetPath = Asset->GetPathName();
	const FString PackageName = Package->GetName();
	FCortexAssetMutationGuard::ClearPackage(PackageName);

	FCortexAssetBlockInfo Empty;
	TestFalse(TEXT("An unblocked asset has no info"), FCortexAssetMutationGuard::GetBlockInfo(Asset, Empty));

	FCortexAssetMutationGuard::Block(Asset, TEXT("probe rollback verification failed"), TEXT("{\"fingerprint\":\"abc\"}"),
		{TEXT("generated_state"), TEXT("recovery_compile")});
	FString Reason;
	TestTrue(TEXT("The asset is blocked"), FCortexAssetMutationGuard::IsPathBlocked(AssetPath, Reason));
	TestEqual(TEXT("The reason is reported"), Reason, FString(TEXT("probe rollback verification failed")));

	FCortexAssetBlockInfo Info;
	if (TestTrue(TEXT("Block info is recorded"), FCortexAssetMutationGuard::GetBlockInfo(Asset, Info)))
	{
		TestEqual(TEXT("Reason"), Info.Reason, FString(TEXT("probe rollback verification failed")));
		TestEqual(TEXT("Recovery proof"), Info.RecoveryProof, FString(TEXT("{\"fingerprint\":\"abc\"}")));
		TestEqual(TEXT("Failed check count"), Info.FailedChecks.Num(), 2);
		TestTrue(TEXT("Failed check 1"), Info.FailedChecks.Contains(TEXT("generated_state")));
		TestTrue(TEXT("Failed check 2"), Info.FailedChecks.Contains(TEXT("recovery_compile")));
	}

	FCortexAssetBlockInfo ByPath;
	TestTrue(TEXT("Path lookup finds the block"), FCortexAssetMutationGuard::GetPathBlockInfo(AssetPath, ByPath));
	TestEqual(TEXT("Path lookup carries the proof"), ByPath.RecoveryProof, Info.RecoveryProof);
	FCortexAssetBlockInfo ByPackagePath;
	TestTrue(TEXT("A package path finds the block"),
		FCortexAssetMutationGuard::GetPathBlockInfo(PackageName, ByPackagePath));

	TestTrue(TEXT("Unblock removes the entry"), FCortexAssetMutationGuard::Unblock(Asset));
	FString ClearedReason;
	TestFalse(TEXT("The asset is unblocked"), FCortexAssetMutationGuard::IsPathBlocked(AssetPath, ClearedReason));
	TestFalse(TEXT("Unblocking twice reports no change"), FCortexAssetMutationGuard::Unblock(Asset));

	FCortexAssetMutationGuard::Block(Asset, TEXT("second block"));
	TestTrue(TEXT("ClearPackage removes the block"), FCortexAssetMutationGuard::ClearPackage(PackageName));
	TestFalse(TEXT("The package block is gone"), FCortexAssetMutationGuard::IsBlocked(Asset, ClearedReason));

	Asset->MarkAsGarbage();
	Package->MarkAsGarbage();
	return true;
}
