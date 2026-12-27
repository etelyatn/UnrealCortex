#include "Operations/CortexShutdownOps.h"

#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "RenderingThread.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"

namespace
{
/** One exit may be pending: core.shutdown arms it, the exit tick consumes it or a refusal drops it. */
bool bExitArmed = false;

FCortexCommandResult PrepareExit(bool bForce)
{
	const TArray<FCortexDirtyPackageEntry> DirtyPackages = FCortexDirtyPackageOps::CollectDirtyPackages();
	if (!bForce && DirtyPackages.Num() > 0)
	{
		return FCortexShutdownOps::BuildUnsavedChangesRefusal(DirtyPackages);
	}

	if (bForce)
	{
		for (TObjectIterator<UPackage> It; It; ++It)
		{
			if (It->IsDirty())
			{
				It->SetDirtyFlag(false);
			}
		}
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("message"), TEXT("Shutdown initiated"));
	Data->SetBoolField(TEXT("force"), bForce);
	if (bForce)
	{
		Data->SetNumberField(TEXT("discarded_count"), DirtyPackages.Num());
		Data->SetArrayField(TEXT("discarded_packages"), FCortexDirtyPackageOps::BuildEntriesJson(DirtyPackages));
	}
	return FCortexCommandRouter::Success(Data);
}
}

FCortexCommandResult FCortexShutdownOps::BuildUnsavedChangesRefusal(const TArray<FCortexDirtyPackageEntry>& DirtyPackages)
{
	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetNumberField(TEXT("count"), DirtyPackages.Num());
	Details->SetArrayField(TEXT("dirty_packages"), FCortexDirtyPackageOps::BuildEntriesJson(DirtyPackages));
	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnsavedChanges,
		FString::Printf(
			TEXT("%d unsaved package(s); save them or pass force=true to discard them and exit"),
			DirtyPackages.Num()),
		Details);
}

bool FCortexShutdownOps::TryArmExit()
{
	if (bExitArmed)
	{
		return false;
	}
	bExitArmed = true;
	return true;
}

void FCortexShutdownOps::DisarmExit()
{
	bExitArmed = false;
}

bool FCortexShutdownOps::IsExitArmed()
{
	return bExitArmed;
}

bool FCortexShutdownOps::RunExitTick(bool bForce, const FDeferredResponseCallback& DeferredCallback)
{
	// Ending the session can itself dirty a package, so it comes before the final check. When that check would
	// refuse anyway, the session keeps running.
	if (bForce || FCortexDirtyPackageOps::CollectDirtyPackages().IsEmpty())
	{
		EndPlaySession();
	}

	const FCortexCommandResult Result = PrepareExit(bForce);
	if (DeferredCallback)
	{
		DeferredCallback(Result);
	}
	if (Result.bSuccess)
	{
		return true;
	}
	DisarmExit();
	return false;
}

void FCortexShutdownOps::EndPlaySession()
{
	if (GEditor && GEditor->PlayWorld)
	{
		// This frame's window draw may still hold the play viewport on the render thread, which must not release it last.
		FlushRenderingCommands();

		// The flush can run game-thread tasks, and one of them may have ended the session.
		if (GEditor->PlayWorld)
		{
			GEditor->EndPlayMap();
		}
	}
}
