#include "Operations/CortexDataStructResolver.h"

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Engine/UserDefinedEnum.h"
#include "Misc/PackageName.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectIterator.h"

namespace
{
	/** Loads a not-yet-loaded struct by object path under any mounted package root, skipping packages that do not exist. */
	UScriptStruct* LoadMountedStruct(const FString& StructPath)
	{
		if (!StructPath.StartsWith(TEXT("/")))
		{
			return nullptr;
		}

		FString PackageName;
		FString ObjectPath = StructPath;
		if (!StructPath.Split(TEXT("."), &PackageName, nullptr))
		{
			PackageName = StructPath;
			ObjectPath = FString::Printf(TEXT("%s.%s"), *StructPath, *FPackageName::GetShortName(StructPath));
		}

		if (!FPackageName::IsValidLongPackageName(PackageName, /*bIncludeReadOnlyRoots=*/true)
			|| FPackageName::GetPackageMountPoint(PackageName).IsNone()
			|| !FPackageName::DoesPackageExist(PackageName))
		{
			return nullptr;
		}

		// Refuse non-struct assets from registry metadata so they are never loaded.
		const FAssetData AssetData = IAssetRegistry::GetChecked().GetAssetByObjectPath(FSoftObjectPath(ObjectPath));
		if (!AssetData.IsValid())
		{
			return nullptr;
		}
		const UClass* AssetClass = AssetData.GetClass();
		if (AssetClass == nullptr || !AssetClass->IsChildOf(UScriptStruct::StaticClass()))
		{
			return nullptr;
		}

		return LoadObject<UScriptStruct>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}

	/** Loads a not-yet-loaded enum by object path under any mounted package root, skipping packages that do not exist. */
	UEnum* LoadMountedEnum(const FString& EnumPath)
	{
		if (!EnumPath.StartsWith(TEXT("/")))
		{
			return nullptr;
		}

		FString PackageName;
		FString ObjectPath = EnumPath;
		if (!EnumPath.Split(TEXT("."), &PackageName, nullptr))
		{
			PackageName = EnumPath;
			ObjectPath = FString::Printf(TEXT("%s.%s"), *EnumPath, *FPackageName::GetShortName(EnumPath));
		}

		if (!FPackageName::IsValidLongPackageName(PackageName, /*bIncludeReadOnlyRoots=*/true)
			|| FPackageName::GetPackageMountPoint(PackageName).IsNone()
			|| !FPackageName::DoesPackageExist(PackageName))
		{
			return nullptr;
		}

		// Refuse non-enum assets from registry metadata so they are never loaded.
		const FAssetData AssetData = IAssetRegistry::GetChecked().GetAssetByObjectPath(FSoftObjectPath(ObjectPath));
		if (!AssetData.IsValid())
		{
			return nullptr;
		}
		const UClass* AssetClass = AssetData.GetClass();
		if (AssetClass == nullptr || !AssetClass->IsChildOf(UEnum::StaticClass()))
		{
			return nullptr;
		}

		return LoadObject<UEnum>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
}

bool CortexDataStructResolver::ResolveStructByName(const FString& StructName, UScriptStruct*& OutStruct, FString& OutError)
{
	const bool bHasFPrefix = StructName.StartsWith(TEXT("F"));
	const FString LookupName = bHasFPrefix ? StructName.RightChop(1) : StructName;
	const FString PrefixedName = bHasFPrefix ? StructName : TEXT("F") + StructName;

	OutStruct = FindObject<UScriptStruct>(nullptr, *StructName);
	if (OutStruct == nullptr)
	{
		OutStruct = FindObject<UScriptStruct>(nullptr, *LookupName);
	}
	if (OutStruct == nullptr)
	{
		OutStruct = FindFirstObjectSafe<UScriptStruct>(*StructName, EFindFirstObjectOptions::NativeFirst);
	}
	if (OutStruct == nullptr)
	{
		OutStruct = FindFirstObjectSafe<UScriptStruct>(*LookupName, EFindFirstObjectOptions::NativeFirst);
	}

	if (OutStruct == nullptr)
	{
		for (TObjectIterator<UScriptStruct> It; It; ++It)
		{
			const FString ItName = (*It)->GetName();
			if (ItName == StructName || ItName == LookupName || ItName == PrefixedName || (*It)->GetPathName() == StructName)
			{
				OutStruct = *It;
				break;
			}
		}
	}

	if (OutStruct == nullptr && StructName.StartsWith(TEXT("/")))
	{
		OutStruct = LoadMountedStruct(StructName);
	}

	if (OutStruct == nullptr)
	{
		OutError = FString::Printf(TEXT("Struct not found: %s"), *StructName);
		return false;
	}

	return true;
}

bool CortexDataStructResolver::ResolveEnumByName(const FString& EnumName, UEnum*& OutEnum, FString& OutError)
{
	OutEnum = nullptr;
	const FString Trimmed = EnumName.TrimStartAndEnd();
	if (Trimmed.IsEmpty())
	{
		OutError = TEXT("Enum name is empty");
		return false;
	}

	const bool bHasEPrefix = Trimmed.StartsWith(TEXT("E"));
	const FString LookupName = bHasEPrefix ? Trimmed.RightChop(1) : Trimmed;
	const FString PrefixedName = bHasEPrefix ? Trimmed : TEXT("E") + Trimmed;

	if (Trimmed.StartsWith(TEXT("/")))
	{
		OutEnum = FindObject<UEnum>(nullptr, *Trimmed);
		if (OutEnum == nullptr)
		{
			OutEnum = LoadMountedEnum(Trimmed);
		}
	}
	else
	{
		OutEnum = FindObject<UEnum>(nullptr, *Trimmed);
		if (OutEnum == nullptr)
		{
			OutEnum = FindFirstObjectSafe<UEnum>(*Trimmed, EFindFirstObjectOptions::NativeFirst);
		}
		if (OutEnum == nullptr)
		{
			OutEnum = FindFirstObjectSafe<UEnum>(*LookupName, EFindFirstObjectOptions::NativeFirst);
		}
		if (OutEnum == nullptr)
		{
			OutEnum = FindFirstObjectSafe<UEnum>(*PrefixedName, EFindFirstObjectOptions::NativeFirst);
		}
		if (OutEnum == nullptr)
		{
			for (TObjectIterator<UEnum> It; It; ++It)
			{
				const FString ItName = (*It)->GetName();
				if (ItName == Trimmed || ItName == LookupName || (*It)->GetPathName() == Trimmed)
				{
					OutEnum = *It;
					break;
				}
			}
		}
	}

	if (OutEnum == nullptr)
	{
		OutError = FString::Printf(TEXT("Enum not found: %s"), *Trimmed);
		return false;
	}

	return true;
}
