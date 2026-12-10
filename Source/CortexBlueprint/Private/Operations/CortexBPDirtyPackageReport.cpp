#include "Operations/CortexBPDirtyPackageReport.h"

#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"

namespace
{
	/**
	 * Observational dirty-package scan. FEditorFileUtils::GetDirtyPackages is a save-candidate enumeration:
	 * it can mark the map build-data package or a newly created world package dirty while it walks worlds.
	 * Reporting must never change the state it reports, so this reads the root packages' dirty flags directly.
	 */
	void CollectDirtyPackageNames(TSet<FString>& OutNames)
	{
		for (TObjectIterator<UPackage> It; It; ++It)
		{
			UPackage* Package = *It;
			if (Package == nullptr || Package->GetOuter() != nullptr)
			{
				continue;
			}
			if (Package == GetTransientPackage() || Package->HasAnyFlags(RF_Transient))
			{
				continue;
			}
			if (Package->HasAnyPackageFlags(PKG_CompiledIn | PKG_PlayInEditor))
			{
				continue;
			}
			if (Package->IsDirty())
			{
				OutNames.Add(Package->GetName());
			}
		}
	}
}

FCortexBPDirtyPackageReport::FCortexBPDirtyPackageReport()
{
	CollectDirtyPackageNames(DirtyPackageNamesBefore);
}

TArray<FString> FCortexBPDirtyPackageReport::GetNewlyDirtyPackageNames() const
{
	TSet<FString> DirtyNow;
	CollectDirtyPackageNames(DirtyNow);

	TArray<FString> Names;
	for (const FString& Name : DirtyNow)
	{
		if (!DirtyPackageNamesBefore.Contains(Name))
		{
			Names.Add(Name);
		}
	}
	Names.Sort();
	return Names;
}
