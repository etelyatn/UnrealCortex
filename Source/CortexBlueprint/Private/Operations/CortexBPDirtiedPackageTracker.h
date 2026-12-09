#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#include "Misc/PackagePath.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"

/**
 * Records every package marked dirty while it is alive, with its state before the first mark.
 *
 * Used by the guarded Blueprint runs (failure `reload_packages`) and by commands that compile other Blueprints and
 * must report the packages they left dirty (#338 items 5 and 6).
 */
class FCortexBPDirtiedPackageTracker
{
public:
	FCortexBPDirtiedPackageTracker()
	{
		MarkedHandle = UPackage::PackageMarkedDirtyEvent.AddRaw(this, &FCortexBPDirtiedPackageTracker::OnMarkedDirty);
		StateHandle = UPackage::PackageDirtyStateChangedEvent.AddRaw(this, &FCortexBPDirtiedPackageTracker::OnDirtyStateChanged);
	}

	~FCortexBPDirtiedPackageTracker()
	{
		UPackage::PackageMarkedDirtyEvent.Remove(MarkedHandle);
		UPackage::PackageDirtyStateChangedEvent.Remove(StateHandle);
	}

	FCortexBPDirtiedPackageTracker(const FCortexBPDirtiedPackageTracker&) = delete;
	FCortexBPDirtiedPackageTracker& operator=(const FCortexBPDirtiedPackageTracker&) = delete;

	/** reload_packages entries, sorted by package name. The target's own package, transient, script and PIE packages are skipped. */
	TArray<TSharedPtr<FJsonValue>> BuildReloadPackages(const UPackage* Own) const
	{
		TArray<TPair<FString, TSharedPtr<FJsonValue>>> Entries;
		for (const TPair<TWeakObjectPtr<UPackage>, bool>& Pair : Packages)
		{
			const UPackage* Package = Pair.Key.Get();
			if (!IsReportable(Package, Own))
			{
				continue;
			}
			const FString Name = Package->GetName();
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("package"), Name);
			Entry->SetStringField(TEXT("file"), PackageFile(Name));
			Entry->SetBoolField(TEXT("was_dirty_before"), Pair.Value);
			const TSharedPtr<FJsonValue> EntryValue = MakeShared<FJsonValueObject>(Entry);
			Entries.Emplace(Name, EntryValue);
		}
		return SortEntries(Entries);
	}

	/**
	 * dirty_packages entries: packages that were clean before the first mark and are still dirty now, sorted by package
	 * name. The command's own package (Own), transient, script and PIE packages are skipped.
	 */
	TArray<TSharedPtr<FJsonValue>> BuildNewlyDirtyPackages(const UPackage* Own) const
	{
		TArray<TPair<FString, TSharedPtr<FJsonValue>>> Entries;
		for (const TPair<TWeakObjectPtr<UPackage>, bool>& Pair : Packages)
		{
			const UPackage* Package = Pair.Key.Get();
			if (Pair.Value || !IsReportable(Package, Own) || !Package->IsDirty())
			{
				continue;
			}
			const FString Name = Package->GetName();
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("package"), Name);
			Entry->SetStringField(TEXT("file"), PackageFile(Name));
			const TSharedPtr<FJsonValue> EntryValue = MakeShared<FJsonValueObject>(Entry);
			Entries.Emplace(Name, EntryValue);
		}
		return SortEntries(Entries);
	}

	/** The instruction that accompanies a non-empty dirty_packages array. */
	static FString DirtyInstruction()
	{
		return TEXT("These other loaded packages became dirty during the command; the command's own package is excluded. "
					"Save or discard them deliberately; the command never clears a dirty flag.");
	}

private:
	static bool IsReportable(const UPackage* Package, const UPackage* Own)
	{
		return Package != nullptr && Package != Own && Package != GetTransientPackage()
			&& !Package->HasAnyPackageFlags(PKG_PlayInEditor)
			&& !FPackageName::IsScriptPackage(Package->GetName());
	}

	static FString PackageFile(const FString& PackageName)
	{
		// Extension-aware: a level package is a .umap, every other asset a .uasset (as core.list_dirty_packages does).
		FPackagePath SourcePath;
		FPackagePath ExistingPath;
		if (FPackagePath::TryFromMountedName(PackageName, SourcePath)
			&& FPackageName::DoesPackageExist(SourcePath, &ExistingPath))
		{
			return FPaths::ConvertRelativePathToFull(ExistingPath.GetLocalFullPath());
		}
		return FString();
	}

	static TArray<TSharedPtr<FJsonValue>> SortEntries(TArray<TPair<FString, TSharedPtr<FJsonValue>>>& Entries)
	{
		Entries.Sort([](const TPair<FString, TSharedPtr<FJsonValue>>& A, const TPair<FString, TSharedPtr<FJsonValue>>& B)
		{
			return A.Key < B.Key;
		});
		TArray<TSharedPtr<FJsonValue>> Out;
		Out.Reserve(Entries.Num());
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Entry : Entries)
		{
			Out.Add(Entry.Value);
		}
		return Out;
	}

	void OnMarkedDirty(UPackage* Package, bool bWasDirty)
	{
		Packages.FindOrAdd(TWeakObjectPtr<UPackage>(Package), bWasDirty);
	}

	void OnDirtyStateChanged(UPackage* Package)
	{
		// Only the clean -> dirty transition is a modification.
		if (Package != nullptr && Package->IsDirty())
		{
			Packages.FindOrAdd(TWeakObjectPtr<UPackage>(Package), false);
		}
	}

	TMap<TWeakObjectPtr<UPackage>, bool> Packages;
	FDelegateHandle MarkedHandle;
	FDelegateHandle StateHandle;
};
