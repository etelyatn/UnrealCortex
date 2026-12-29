#include "Operations/CortexAssetOps.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "CortexAssetFingerprint.h"
#include "CortexBatchMutation.h"
#include "CortexCommandRouter.h"
#include "CortexAssetMutationGuard.h"
#include "CortexCoreModule.h"
#include "CortexLogCapture.h"
#include "Editor.h"
#include "FileHelpers.h"
#include "Engine/Blueprint.h"
#include "Misc/PackageName.h"
#include "AssetRegistry/ARFilter.h"
#include "CortexEditorUtils.h"
#include "HAL/FileManager.h"
#include "Modules/ModuleManager.h"
#include "Operations/CortexShutdownOps.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/ObjectVersion.h"
#include "UObject/UObjectIterator.h"
#include "PackageTools.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/SavePackage.h"

namespace
{
bool HasPackageFileTag(const FString& Filename)
{
	const TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Filename));
	if (!Reader || Reader->TotalSize() < static_cast<int64>(sizeof(uint32)))
	{
		return false;
	}
	uint32 Tag = 0;
	*Reader << Tag;
	return Tag == PACKAGE_FILE_TAG || Tag == PACKAGE_FILE_TAG_SWAPPED;
}

// When a batch result has exactly one entry, copy its fields to the top-level
// Data object for convenient single-asset access (e.g. data.saved instead of data.results[0].saved).
void PromoteSingleResult(TSharedPtr<FJsonObject>& Data, const TArray<TSharedPtr<FJsonValue>>& ResultsArray)
{
	if (ResultsArray.Num() == 1)
	{
		const TSharedPtr<FJsonObject>& Entry = ResultsArray[0]->AsObject();
		if (Entry.IsValid())
		{
			for (const auto& Pair : Entry->Values)
			{
				// Don't overwrite the batch-level fields
				if (Pair.Key == TEXT("results") || Pair.Key == TEXT("count"))
				{
					continue;
				}
				Data->SetField(Pair.Key, Pair.Value);
			}
		}
	}
}

TSharedPtr<FJsonObject> CopyJsonObject(const TSharedPtr<FJsonObject>& Source)
{
	TSharedPtr<FJsonObject> Copy = MakeShared<FJsonObject>();
	if (!Source.IsValid())
	{
		return Copy;
	}

	for (const auto& Pair : Source->Values)
	{
		Copy->SetField(Pair.Key, Pair.Value);
	}

	return Copy;
}

TArray<TSharedPtr<FJsonValue>> ToJsonStringArray(const TArray<FString>& Values)
{
	TArray<TSharedPtr<FJsonValue>> Out;
	Out.Reserve(Values.Num());
	for (const FString& Value : Values)
	{
		Out.Add(MakeShared<FJsonValueString>(Value));
	}
	return Out;
}

FCortexAssetFingerprint MakeAssetFingerprint(const FAssetData& AssetData, UObject* Asset, UPackage* Package)
{
	(void)AssetData;
	return Asset != nullptr
		? MakeObjectAssetFingerprint(Asset)
		: MakePackageAssetFingerprint(Package);
}

TSharedPtr<FJsonObject> BuildBatchResponseData(const FCortexBatchMutationResult& BatchResult)
{
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("status"), BatchResult.Status);
	Data->SetArrayField(TEXT("written_targets"), ToJsonStringArray(BatchResult.WrittenTargets));
	Data->SetArrayField(TEXT("unwritten_targets"), ToJsonStringArray(BatchResult.UnwrittenTargets));

	TArray<TSharedPtr<FJsonValue>> PerItem;
	PerItem.Reserve(BatchResult.PerItem.Num());
	for (const FCortexBatchMutationItemResult& ItemResult : BatchResult.PerItem)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("target"), ItemResult.Target);
		Entry->SetBoolField(TEXT("success"), ItemResult.Result.bSuccess);
		if (ItemResult.Result.Data.IsValid())
		{
			Entry->SetObjectField(TEXT("data"), ItemResult.Result.Data);
		}
		if (!ItemResult.Result.ErrorCode.IsEmpty())
		{
			Entry->SetStringField(TEXT("error_code"), ItemResult.Result.ErrorCode);
		}
		if (!ItemResult.Result.ErrorMessage.IsEmpty())
		{
			Entry->SetStringField(TEXT("error_message"), ItemResult.Result.ErrorMessage);
		}
		if (ItemResult.Result.ErrorDetails.IsValid())
		{
			Entry->SetObjectField(TEXT("error_details"), ItemResult.Result.ErrorDetails);
		}
		if (ItemResult.Result.Warnings.Num() > 0)
		{
			Entry->SetArrayField(TEXT("warnings"), ToJsonStringArray(ItemResult.Result.Warnings));
		}
		PerItem.Add(MakeShared<FJsonValueObject>(Entry));
	}

	Data->SetArrayField(TEXT("per_item"), PerItem);
	return Data;
}

FCortexCommandResult MakeBatchCommandResult(const FCortexBatchMutationResult& BatchResult)
{
	TSharedPtr<FJsonObject> Data = BuildBatchResponseData(BatchResult);
	if (BatchResult.Status == TEXT("committed"))
	{
		return FCortexCommandRouter::Success(Data);
	}

	return FCortexCommandRouter::Error(BatchResult.ErrorCode, BatchResult.ErrorMessage, Data);
}
}

UObject* FCortexAssetOps::LoadAssetWithFallbacks(const FAssetData& AssetData, const FString& AssetPath)
{
	UObject* Asset = AssetData.GetAsset();
	if (Asset == nullptr)
	{
		Asset = AssetData.GetSoftObjectPath().TryLoad();
	}
	if (Asset == nullptr)
	{
		Asset = StaticLoadObject(UObject::StaticClass(), nullptr, *AssetPath);
	}
	return Asset;
}

FAssetData FCortexAssetOps::ResolveLiteralAssetPath(const FString& AssetPath)
{
	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();

	if (AssetPath.IsEmpty())
	{
		return FAssetData();
	}

	const int32 LastSlash = AssetPath.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	const bool bHasObjectSuffix = LastSlash != INDEX_NONE && AssetPath.Mid(LastSlash + 1).Contains(TEXT("."));

	if (bHasObjectSuffix)
	{
		FAssetData AssetData = AssetRegistry.GetAssetByObjectPath(FSoftObjectPath(AssetPath));
		if (AssetData.IsValid())
		{
			return AssetData;
		}
	}

	const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
	TArray<FAssetData> PackageAssets;
	AssetRegistry.GetAssetsByPackageName(FName(*PackageName), PackageAssets);
	if (PackageAssets.Num() > 0)
	{
		return PackageAssets[0];
	}

	TArray<FAssetData> DirectPackageAssets;
	AssetRegistry.GetAssetsByPackageName(FName(*AssetPath), DirectPackageAssets);
	if (DirectPackageAssets.Num() > 0)
	{
		return DirectPackageAssets[0];
	}

	return FAssetData();
}

bool FCortexAssetOps::ResolveGlob(
	const FString& Pattern,
	TArray<FAssetData>& OutAssets,
	FCortexCommandResult& OutError)
{
	if (Pattern.IsEmpty() || !Pattern.Contains(TEXT("*")))
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidGlob, TEXT("Invalid glob pattern"));
		return false;
	}

	int32 FirstWildcard = INDEX_NONE;
	Pattern.FindChar(TEXT('*'), FirstWildcard);
	const FString Prefix = Pattern.Left(FirstWildcard);
	const int32 LastSlash = Prefix.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	FString RootPath = LastSlash != INDEX_NONE ? Prefix.Left(LastSlash) : TEXT("/Game");
	if (RootPath.IsEmpty())
	{
		RootPath = TEXT("/Game");
	}

	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	FARFilter Filter;
	Filter.bRecursivePaths = true;
	Filter.PackagePaths.Add(FName(*RootPath));

	TArray<FAssetData> Candidates;
	AssetRegistry.GetAssets(Filter, Candidates);

	for (const FAssetData& Candidate : Candidates)
	{
		const FString PackagePath = Candidate.PackageName.ToString();
		const FString ObjectPath = Candidate.GetObjectPathString();
		if (PackagePath.MatchesWildcard(Pattern) || ObjectPath.MatchesWildcard(Pattern))
		{
			OutAssets.Add(Candidate);
		}
	}

	if (OutAssets.Num() == 0)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::NoMatches,
			FString::Printf(TEXT("No assets matched glob: %s"), *Pattern)
		);
		return false;
	}

	return true;
}

bool FCortexAssetOps::ResolveAssetPaths(
	const TSharedPtr<FJsonObject>& Params,
	TArray<FAssetData>& OutAssets,
	FCortexCommandResult& OutError)
{
	if (!Params.IsValid())
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params"));
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* AssetPathArray = nullptr;
	if (Params->TryGetArrayField(TEXT("asset_path"), AssetPathArray) && AssetPathArray != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& PathValue : *AssetPathArray)
		{
			FString AssetPath;
			if (!PathValue.IsValid() || !PathValue->TryGetString(AssetPath))
			{
				OutAssets.Add(FAssetData());
				continue;
			}

			OutAssets.Add(ResolveLiteralAssetPath(AssetPath));
		}
		return true;
	}

	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: asset_path (string or array)")
		);
		return false;
	}

	if (AssetPath.Contains(TEXT("*")))
	{
		return ResolveGlob(AssetPath, OutAssets, OutError);
	}

	const FAssetData AssetData = ResolveLiteralAssetPath(AssetPath);
	if (!AssetData.IsValid())
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("Asset not found: %s"), *AssetPath)
		);
		return false;
	}

	OutAssets.Add(AssetData);
	return true;
}

FString FCortexAssetOps::GetAssetTypeName(const UObject* Asset)
{
	return Asset != nullptr && Asset->GetClass() != nullptr ? Asset->GetClass()->GetName() : TEXT("");
}

FCortexCommandResult FCortexAssetOps::SaveAsset(const TSharedPtr<FJsonObject>& Params)
{
#if WITH_EDITOR
	if (GEditor == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("Editor not available"));
	}

	if (Params.IsValid() && Params->HasField(TEXT("items")))
	{
		FCortexBatchMutationRequest Request;
		FCortexCommandResult ParseError;
		if (!FCortexBatchMutation::ParseRequest(Params, TEXT("asset_path"), Request, ParseError))
		{
			return ParseError;
		}

		auto PreflightSaveAsset = [](const FCortexBatchMutationItem& Item) -> FCortexBatchPreflightResult
		{
			FString BlockReason;
			if (FCortexAssetMutationGuard::IsPathBlocked(Item.Target, BlockReason))
			{
				return FCortexBatchPreflightResult::Error(CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("Asset is blocked after failed recovery: %s"), *BlockReason));
			}
			const FAssetData AssetData = FCortexAssetOps::ResolveLiteralAssetPath(Item.Target);
			if (!AssetData.IsValid())
			{
				return FCortexBatchPreflightResult::Error(
					CortexErrorCodes::AssetNotFound,
					FString::Printf(TEXT("Asset not found: %s"), *Item.Target));
			}

			UObject* Asset = FCortexAssetOps::LoadAssetWithFallbacks(AssetData, Item.Target);
			UPackage* Package = FindPackage(nullptr, *AssetData.PackageName.ToString());
			if (Package == nullptr)
			{
				Package = LoadPackage(nullptr, *AssetData.PackageName.ToString(), LOAD_None);
			}
			if (Package == nullptr)
			{
				return FCortexBatchPreflightResult::Error(
					CortexErrorCodes::AssetNotFound,
					FString::Printf(TEXT("Failed to load package: %s"), *Item.Target));
			}

			return FCortexBatchPreflightResult::Success(MakeAssetFingerprint(AssetData, Asset, Package).ToJson());
		};

		auto CommitSaveAsset = [](const FCortexBatchMutationItem& Item) -> FCortexCommandResult
		{
			TSharedPtr<FJsonObject> ItemParams = CopyJsonObject(Item.Params);
			ItemParams->SetStringField(TEXT("asset_path"), Item.Target);
			return FCortexAssetOps::SaveAsset(ItemParams);
		};

		return MakeBatchCommandResult(FCortexBatchMutation::Run(
			Request,
			PreflightSaveAsset,
			CommitSaveAsset));
	}

	bool bDryRun = false;
	bool bForce = false;
	if (Params.IsValid())
	{
		Params->TryGetBoolField(TEXT("dry_run"), bDryRun);
		Params->TryGetBoolField(TEXT("force"), bForce);
	}

	TArray<FAssetData> Assets;
	FCortexCommandResult ResolveError;
	if (!ResolveAssetPaths(Params, Assets, ResolveError))
	{
		return ResolveError;
	}

	TArray<TSharedPtr<FJsonValue>> ResultsArray;
	ResultsArray.Reserve(Assets.Num());

	for (const FAssetData& AssetData : Assets)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();

		if (!AssetData.IsValid())
		{
			Entry->SetStringField(TEXT("error"), CortexErrorCodes::AssetNotFound);
			Entry->SetStringField(TEXT("message"), TEXT("Asset not found"));
			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

		const FString AssetPath = AssetData.GetObjectPathString();
		Entry->SetStringField(TEXT("asset_path"), AssetPath);
		Entry->SetStringField(TEXT("asset_type"), AssetData.AssetClassPath.GetAssetName().ToString());

		FString BlockReason;
		if (!bDryRun && FCortexAssetMutationGuard::IsPathBlocked(AssetPath, BlockReason))
		{
			Entry->SetStringField(TEXT("error"), CortexErrorCodes::InvalidOperation);
			Entry->SetStringField(TEXT("message"), FString::Printf(TEXT("Asset is blocked after failed recovery: %s"), *BlockReason));
			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

	// Dirty state first: an unloaded package cannot be dirty, so nothing but a forced save
	// ever needs a synchronous load. Under dry_run no load happens at all (issue #224).
	UPackage* Package = FindPackage(nullptr, *AssetData.PackageName.ToString());
	const bool bWasDirty = Package != nullptr && Package->IsDirty();

	// Refine the registry class name only when the package is already in memory: a loaded
	// package answers GetAsset() with its existing object, no load happens (issue #224).
	if (Package != nullptr)
	{
		if (UObject* LoadedAsset = AssetData.GetAsset())
		{
			Entry->SetStringField(TEXT("asset_type"), GetAssetTypeName(LoadedAsset));
		}
	}

	if (bDryRun)
	{
		Entry->SetBoolField(TEXT("was_dirty"), bWasDirty);
		Entry->SetBoolField(TEXT("can_save"), bForce || bWasDirty);
		ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
		continue;
	}

	if (!bForce && !bWasDirty)
	{
		// Clean and not forced: nothing to save, no load required.
		Entry->SetBoolField(TEXT("was_dirty"), bWasDirty);
		Entry->SetBoolField(TEXT("saved"), true);
		ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
		continue;
	}

	// A save will happen: load now (first load for an unloaded package).
	UObject* Asset = LoadAssetWithFallbacks(AssetData, AssetPath);
	if (Asset != nullptr)
	{
		Entry->SetStringField(TEXT("asset_type"), GetAssetTypeName(Asset));
	}
	// Asset resolution above may already have loaded the package; re-check before loading again.
	if (Package == nullptr)
	{
		Package = FindPackage(nullptr, *AssetData.PackageName.ToString());
	}
	if (Package == nullptr)
	{
		Package = LoadPackage(nullptr, *AssetData.PackageName.ToString(), LOAD_None);
	}
	if (Package == nullptr)
	{
		Entry->SetStringField(TEXT("error"), CortexErrorCodes::AssetNotFound);
		Entry->SetStringField(TEXT("message"), FString::Printf(TEXT("Failed to load package: %s"), *AssetPath));
		ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
		continue;
	}
	Entry->SetBoolField(TEXT("was_dirty"), bWasDirty);

	// World packages must save as .umap — the asset extension would create a
	// shadow .uasset duplicate beside the tracked .umap.
	const FString PackageFilename = FPackageName::LongPackageNameToFilename(
		Package->GetName(),
		Package->ContainsMap()
			? FPackageName::GetMapPackageExtension()
			: FPackageName::GetAssetPackageExtension()
	);

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;

	const bool bSaved = UPackage::SavePackage(Package, Asset, *PackageFilename, SaveArgs);

	Entry->SetBoolField(TEXT("saved"), bSaved);
	if (!bSaved)
	{
		Entry->SetStringField(TEXT("error"), CortexErrorCodes::SaveFailed);
		Entry->SetStringField(TEXT("message"), FString::Printf(TEXT("Failed to save: %s"), *AssetPath));
	}

	ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("results"), ResultsArray);
	Data->SetNumberField(TEXT("count"), ResultsArray.Num());
	PromoteSingleResult(Data, ResultsArray);
	if (bDryRun)
	{
		Data->SetBoolField(TEXT("dry_run"), true);
	}

	return FCortexCommandRouter::Success(Data);
#else
	return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("Editor not available"));
#endif
}

FCortexCommandResult FCortexAssetOps::OpenAsset(const TSharedPtr<FJsonObject>& Params)
{
#if WITH_EDITOR
	if (GEditor == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("Editor not available"));
	}

	bool bDryRun = false;
	if (Params.IsValid())
	{
		Params->TryGetBoolField(TEXT("dry_run"), bDryRun);
	}

	TArray<FAssetData> Assets;
	FCortexCommandResult ResolveError;
	if (!ResolveAssetPaths(Params, Assets, ResolveError))
	{
		return ResolveError;
	}

	UAssetEditorSubsystem* AssetEditorSubsystem = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
	if (AssetEditorSubsystem == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("Asset editor subsystem unavailable"));
	}

	TArray<TSharedPtr<FJsonValue>> ResultsArray;
	ResultsArray.Reserve(Assets.Num());

	for (const FAssetData& AssetData : Assets)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();

		if (!AssetData.IsValid())
		{
			Entry->SetStringField(TEXT("error"), CortexErrorCodes::AssetNotFound);
			Entry->SetStringField(TEXT("message"), TEXT("Asset not found"));
			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

		const FString AssetPath = AssetData.GetObjectPathString();
		Entry->SetStringField(TEXT("asset_path"), AssetPath);
		Entry->SetStringField(TEXT("asset_type"), AssetData.AssetClassPath.GetAssetName().ToString());

		FCortexLogCapture LogCapture;
		UObject* Asset = LoadAssetWithFallbacks(AssetData, AssetPath);
		if (Asset == nullptr)
		{
			Entry->SetStringField(TEXT("error"), CortexErrorCodes::AssetNotFound);
			Entry->SetStringField(TEXT("message"), FString::Printf(TEXT("Failed to load: %s"), *AssetPath));
			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

		const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
		const TArray<FString> AssetWarnings = LogCapture.GetWarnings(PackageName);
		if (AssetWarnings.Num() > 0)
		{
			TArray<TSharedPtr<FJsonValue>> WarningsArray;
			WarningsArray.Reserve(AssetWarnings.Num());
			for (const FString& Warning : AssetWarnings)
			{
				WarningsArray.Add(MakeShared<FJsonValueString>(Warning));
			}
			Entry->SetArrayField(TEXT("warnings"), WarningsArray);
		}

		Entry->SetStringField(TEXT("asset_type"), GetAssetTypeName(Asset));

		if (Asset->IsA<UWorld>())
		{
			const FString RequestedPackageName = FPackageName::ObjectPathToPackageName(AssetPath);
			UWorld* EditorWorld = GEditor->GetEditorWorldContext().World();
			const bool bIsAlreadyOpen = EditorWorld != nullptr
				&& EditorWorld->GetOutermost()->GetName() == RequestedPackageName;

			Entry->SetBoolField(TEXT("was_already_open"), bIsAlreadyOpen);

			if (bDryRun)
			{
				Entry->SetBoolField(TEXT("would_open"), true);
				ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
				continue;
			}

			if (bIsAlreadyOpen)
			{
				Entry->SetBoolField(TEXT("editor_opened"), true);
				ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
				continue;
			}

			FCortexShutdownOps::EndPlaySession();

			FString MapFilePath;
			if (!FPackageName::TryConvertLongPackageNameToFilename(
					RequestedPackageName, MapFilePath, FPackageName::GetMapPackageExtension()))
			{
				Entry->SetStringField(TEXT("error"), CortexErrorCodes::InvalidOperation);
				Entry->SetStringField(TEXT("message"),
					FString::Printf(TEXT("Failed to resolve map path: %s"), *AssetPath));
				ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
				continue;
			}

			UWorld* LoadedWorld = UEditorLoadingAndSavingUtils::LoadMap(MapFilePath);
			const bool bOpened = LoadedWorld != nullptr;
			Entry->SetBoolField(TEXT("editor_opened"), bOpened);
			if (!bOpened)
			{
				Entry->SetStringField(TEXT("error"), CortexErrorCodes::InvalidOperation);
				Entry->SetStringField(TEXT("message"),
					FString::Printf(TEXT("Failed to load map: %s"), *AssetPath));
			}

			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

		const bool bWasAlreadyOpen = AssetEditorSubsystem->FindEditorsForAsset(Asset).Num() > 0;
		Entry->SetBoolField(TEXT("was_already_open"), bWasAlreadyOpen);

		if (bDryRun)
		{
			Entry->SetBoolField(TEXT("would_open"), true);
			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

		AssetEditorSubsystem->OpenEditorForAsset(Asset);
		const bool bOpened = AssetEditorSubsystem->FindEditorsForAsset(Asset).Num() > 0;
		Entry->SetBoolField(TEXT("editor_opened"), bOpened);
		if (!bOpened)
		{
			Entry->SetStringField(TEXT("error"), CortexErrorCodes::InvalidOperation);
			Entry->SetStringField(TEXT("message"), FString::Printf(TEXT("Failed to open: %s"), *AssetPath));
		}

		ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("results"), ResultsArray);
	Data->SetNumberField(TEXT("count"), ResultsArray.Num());
	PromoteSingleResult(Data, ResultsArray);
	if (bDryRun)
	{
		Data->SetBoolField(TEXT("dry_run"), true);
	}

	return FCortexCommandRouter::Success(Data);
#else
	return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("Editor not available"));
#endif
}

FCortexCommandResult FCortexAssetOps::CloseAsset(const TSharedPtr<FJsonObject>& Params)
{
#if WITH_EDITOR
	if (GEditor == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("Editor not available"));
	}

	bool bDryRun = false;
	bool bSaveBeforeClose = false;
	if (Params.IsValid())
	{
		Params->TryGetBoolField(TEXT("dry_run"), bDryRun);
		Params->TryGetBoolField(TEXT("save"), bSaveBeforeClose);
	}

	TArray<FAssetData> Assets;
	FCortexCommandResult ResolveError;
	if (!ResolveAssetPaths(Params, Assets, ResolveError))
	{
		return ResolveError;
	}

	UAssetEditorSubsystem* AssetEditorSubsystem = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
	if (AssetEditorSubsystem == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("Asset editor subsystem unavailable"));
	}

	TArray<TSharedPtr<FJsonValue>> ResultsArray;
	ResultsArray.Reserve(Assets.Num());

	for (const FAssetData& AssetData : Assets)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();

		if (!AssetData.IsValid())
		{
			Entry->SetStringField(TEXT("error"), CortexErrorCodes::AssetNotFound);
			Entry->SetStringField(TEXT("message"), TEXT("Asset not found"));
			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

		const FString AssetPath = AssetData.GetObjectPathString();
		Entry->SetStringField(TEXT("asset_path"), AssetPath);
		Entry->SetStringField(TEXT("asset_type"), AssetData.AssetClassPath.GetAssetName().ToString());

		UObject* Asset = LoadAssetWithFallbacks(AssetData, AssetPath);
		if (Asset == nullptr)
		{
			Entry->SetStringField(TEXT("error"), CortexErrorCodes::AssetNotFound);
			Entry->SetStringField(TEXT("message"), FString::Printf(TEXT("Failed to load: %s"), *AssetPath));
			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

		Entry->SetStringField(TEXT("asset_type"), GetAssetTypeName(Asset));
		UPackage* Package = Asset->GetOutermost();
		const bool bWasDirty = Package != nullptr && Package->IsDirty();
		const bool bWasOpen = AssetEditorSubsystem->FindEditorsForAsset(Asset).Num() > 0;
		Entry->SetBoolField(TEXT("was_dirty"), bWasDirty);
		Entry->SetBoolField(TEXT("was_open"), bWasOpen);

		if (bDryRun)
		{
			Entry->SetBoolField(TEXT("would_close"), bWasOpen);
			Entry->SetBoolField(TEXT("would_save"), bSaveBeforeClose && bWasDirty);
			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

		bool bSaved = false;
		if (bSaveBeforeClose && bWasDirty && Package != nullptr)
		{
			const FString PackageFilename = FPackageName::LongPackageNameToFilename(
				Package->GetName(),
				FPackageName::GetAssetPackageExtension()
			);

			FSavePackageArgs SaveArgs;
			SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			SaveArgs.SaveFlags = SAVE_NoError;
			bSaved = UPackage::SavePackage(Package, Asset, *PackageFilename, SaveArgs);
		}
		Entry->SetBoolField(TEXT("saved"), bSaved);

		const bool bClosed = bWasOpen ? (AssetEditorSubsystem->CloseAllEditorsForAsset(Asset) > 0) : false;
		Entry->SetBoolField(TEXT("closed"), bClosed);

		ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("results"), ResultsArray);
	Data->SetNumberField(TEXT("count"), ResultsArray.Num());
	PromoteSingleResult(Data, ResultsArray);
	if (bDryRun)
	{
		Data->SetBoolField(TEXT("dry_run"), true);
	}

	return FCortexCommandRouter::Success(Data);
#else
	return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("Editor not available"));
#endif
}

FCortexCommandResult FCortexAssetOps::ReloadAsset(const TSharedPtr<FJsonObject>& Params)
{
#if WITH_EDITOR
	if (GEditor == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("Editor not available"));
	}

	bool bDryRun = false;
	if (Params.IsValid())
	{
		Params->TryGetBoolField(TEXT("dry_run"), bDryRun);
	}

	TArray<FAssetData> Assets;
	FCortexCommandResult ResolveError;
	if (!ResolveAssetPaths(Params, Assets, ResolveError))
	{
		return ResolveError;
	}

	UAssetEditorSubsystem* AssetEditorSubsystem = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
	if (AssetEditorSubsystem == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("Asset editor subsystem unavailable"));
	}

	struct FReloadInfo
	{
		FString AssetPath;
		FString AssetType;
		bool bWasDirty = false;
		bool bWasOpen = false;
		bool bHasDiskFile = false;
		bool bUnreadableDiskFile = false;
		TWeakObjectPtr<UPackage> Package;
		FString PackageName;

		/**
		 * A successful reload replaces the package object with one that finished loading and holds the asset.
		 * A skipped reload keeps the original; a failed load can leave a different, incompletely loaded package.
		 */
		bool WasReplacedFromDisk() const
		{
			const UPackage* Current = FindPackage(nullptr, *PackageName);
			if (Current == nullptr || Current == Package.Get()
				|| !Current->HasAnyFlags(RF_WasLoaded) || !Current->IsFullyLoaded())
			{
				return false;
			}
			const UObject* ReloadedAsset = StaticFindObject(UObject::StaticClass(), nullptr, *AssetPath);
			return ReloadedAsset != nullptr && ReloadedAsset->GetPackage() == Current;
		}
	};

	TArray<FReloadInfo> ReloadInfos;
	TArray<UPackage*> PackagesToReload;
	ReloadInfos.Reserve(Assets.Num());

	for (const FAssetData& AssetData : Assets)
	{
		FReloadInfo Info;

		if (!AssetData.IsValid())
		{
			ReloadInfos.Add(Info);
			continue;
		}

		Info.AssetPath = AssetData.GetObjectPathString();
		Info.AssetType = AssetData.AssetClassPath.GetAssetName().ToString();

		// Checked before the asset is loaded: when the engine fails to load a package it keeps the file
		// open until the editor exits, and a reload replaces the loaded copy with an empty one.
		FString Filename;
		if (FPackageName::DoesPackageExist(AssetData.PackageName.ToString(), &Filename) && !HasPackageFileTag(Filename))
		{
			const UPackage* Loaded = FindPackage(nullptr, *AssetData.PackageName.ToString());
			Info.PackageName = AssetData.PackageName.ToString();
			Info.bWasDirty = Loaded != nullptr && Loaded->IsDirty();
			Info.bHasDiskFile = true;
			Info.bUnreadableDiskFile = true;
			ReloadInfos.Add(Info);
			continue;
		}

		UObject* Asset = LoadAssetWithFallbacks(AssetData, Info.AssetPath);
		if (Asset == nullptr)
		{
			ReloadInfos.Add(Info);
			continue;
		}

		Info.AssetType = GetAssetTypeName(Asset);
		UPackage* Package = Asset->GetOutermost();
		Info.Package = Package;
		Info.PackageName = Package != nullptr ? Package->GetName() : FString();
		Info.bWasDirty = Package != nullptr && Package->IsDirty();
		Info.bWasOpen = AssetEditorSubsystem->FindEditorsForAsset(Asset).Num() > 0;
		Info.bHasDiskFile = Package != nullptr && FPackageName::DoesPackageExist(Package->GetName());

		if (Info.bHasDiskFile && !bDryRun)
		{
			if (Info.bWasOpen)
			{
				AssetEditorSubsystem->CloseAllEditorsForAsset(Asset);
			}
			PackagesToReload.AddUnique(Package);
		}

		ReloadInfos.Add(Info);
	}

	// UPackageTools::ReloadPackages reports success when any package reloaded, so each entry's
	// outcome is read back per package afterwards.
	TSharedPtr<FCortexAssetReloadObserver> ReloadObserver;
	if (!bDryRun)
	{
		if (FCortexCoreModule* CoreModule = FModuleManager::GetModulePtr<FCortexCoreModule>(TEXT("CortexCore")))
		{
			ReloadObserver = CoreModule->CreateAssetReloadObserver();
		}
		if (ReloadObserver.IsValid())
		{
			TArray<FString> ReloadedAssetPaths;
			for (const FReloadInfo& Info : ReloadInfos)
			{
				if (Info.bHasDiskFile && !Info.bUnreadableDiskFile && Info.Package.IsValid())
				{
					ReloadedAssetPaths.Add(Info.AssetPath);
				}
			}
			ReloadObserver->CaptureBeforeReload(ReloadedAssetPaths);
		}
	}

	if (!bDryRun && PackagesToReload.Num() > 0)
	{
		FText ReloadError;
		UPackageTools::ReloadPackages(
			PackagesToReload,
			ReloadError,
			EReloadPackagesInteractionMode::AssumePositive
		);
	}

	TArray<TSharedPtr<FJsonValue>> ResultsArray;
	ResultsArray.Reserve(ReloadInfos.Num());

	for (const FReloadInfo& Info : ReloadInfos)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("asset_path"), Info.AssetPath);

		if (Info.AssetPath.IsEmpty() || Info.AssetType.IsEmpty())
		{
			Entry->SetStringField(TEXT("error"), CortexErrorCodes::AssetNotFound);
			Entry->SetStringField(TEXT("message"), TEXT("Asset not found"));
			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

		Entry->SetStringField(TEXT("asset_type"), Info.AssetType);
		Entry->SetBoolField(TEXT("was_dirty"), Info.bWasDirty);

		if (!Info.bHasDiskFile)
		{
			Entry->SetBoolField(TEXT("reloaded"), false);
			Entry->SetStringField(TEXT("error"), CortexErrorCodes::NoDiskFile);
			Entry->SetStringField(TEXT("message"), TEXT("Asset has no saved package on disk"));
			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

		if (Info.bUnreadableDiskFile)
		{
			Entry->SetBoolField(TEXT("reloaded"), false);
			Entry->SetBoolField(TEXT("discarded_changes"), false);
			Entry->SetStringField(TEXT("error"), CortexErrorCodes::SerializationError);
			Entry->SetStringField(TEXT("message"), FString::Printf(
				TEXT("Package file does not start with the Unreal package tag, nothing was reloaded: %s"), *Info.AssetPath));
			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

		if (bDryRun)
		{
			Entry->SetBoolField(TEXT("has_disk_file"), true);
			ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
			continue;
		}

		const bool bFailed = !Info.WasReplacedFromDisk();
		Entry->SetBoolField(TEXT("reloaded"), !bFailed);
		Entry->SetBoolField(TEXT("discarded_changes"), Info.bWasDirty && !bFailed);
		if (!bFailed)
		{
			// The in-memory state now comes from disk, so a failed-recovery block no longer applies.
			Entry->SetBoolField(TEXT("block_cleared"), FCortexAssetMutationGuard::ClearPackage(Info.PackageName));
		}

		if (!bFailed && Info.bWasOpen)
		{
			UObject* ReloadedAsset = StaticLoadObject(UObject::StaticClass(), nullptr, *Info.AssetPath);
			if (ReloadedAsset != nullptr)
			{
				AssetEditorSubsystem->OpenEditorForAsset(ReloadedAsset);
			}
		}

		if (bFailed)
		{
			Entry->SetStringField(TEXT("error"), CortexErrorCodes::InvalidOperation);
			Entry->SetStringField(TEXT("message"), FString::Printf(TEXT("Failed to reload: %s"), *Info.AssetPath));
		}

		ResultsArray.Add(MakeShared<FJsonValueObject>(Entry));
	}

	FString EmbeddedInstruction;
	if (ReloadObserver.IsValid())
	{
		const TSharedPtr<FJsonObject> Report = ReloadObserver->BuildAfterReloadReport();
		const TArray<TSharedPtr<FJsonValue>>* Owners = nullptr;
		if (Report.IsValid() && Report->TryGetArrayField(TEXT("owners"), Owners) && Owners != nullptr && !Owners->IsEmpty())
		{
			TMap<FString, TArray<TSharedPtr<FJsonValue>>> OwnersByReloadedAsset;
			TArray<FString> OwnerPaths;
			for (const TSharedPtr<FJsonValue>& Value : *Owners)
			{
				const TSharedPtr<FJsonObject> Owner = Value->AsObject();
				FString ReloadedAsset;
				FString OwnerPath;
				if (!Owner.IsValid() || !Owner->TryGetStringField(TEXT("reloaded_asset"), ReloadedAsset))
				{
					continue;
				}
				OwnersByReloadedAsset.FindOrAdd(ReloadedAsset).Add(Value);
				if (Owner->TryGetStringField(TEXT("asset_path"), OwnerPath))
				{
					OwnerPaths.AddUnique(OwnerPath);
				}
			}
			for (const TSharedPtr<FJsonValue>& ResultValue : ResultsArray)
			{
				const TSharedPtr<FJsonObject> Entry = ResultValue->AsObject();
				FString AssetPath;
				if (!Entry.IsValid() || !Entry->TryGetStringField(TEXT("asset_path"), AssetPath))
				{
					continue;
				}
				if (const TArray<TSharedPtr<FJsonValue>>* AssetOwners = OwnersByReloadedAsset.Find(AssetPath))
				{
					Entry->SetArrayField(TEXT("embedded_owners"), *AssetOwners);
				}
			}
			OwnerPaths.Sort();
			EmbeddedInstruction = FString::Printf(
				TEXT("Embedded widget instances of the reloaded asset are null in %s. Do not compile, save, or runtime-check "
					"these Widget Blueprints; a fresh Editor process is required before they are usable again."),
				*FString::Join(OwnerPaths, TEXT(", ")));
		}
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetArrayField(TEXT("results"), ResultsArray);
	Data->SetNumberField(TEXT("count"), ResultsArray.Num());
	PromoteSingleResult(Data, ResultsArray);
	if (!EmbeddedInstruction.IsEmpty())
	{
		Data->SetStringField(TEXT("embedded_instruction"), EmbeddedInstruction);
	}
	if (bDryRun)
	{
		Data->SetBoolField(TEXT("dry_run"), true);
	}

	FCortexCommandResult Result = FCortexCommandRouter::Success(Data);
	if (!EmbeddedInstruction.IsEmpty())
	{
		Result.Warnings.Add(EmbeddedInstruction);
	}
	return Result;
#else
	return FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("Editor not available"));
#endif
}

FCortexCommandResult FCortexAssetOps::ListRedirectors(const TSharedPtr<FJsonObject>& Params)
{
	if (!Params.IsValid())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing params object"));
	}

	FString Path;
	if (!Params->TryGetStringField(TEXT("path"), Path) || Path.IsEmpty())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required param: path"));
	}
	bool bRecursive = true;
	if (Params->HasField(TEXT("recursive")) && !Params->TryGetBoolField(TEXT("recursive"), bRecursive))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("recursive must be a boolean"));
	}

	Path = FCortexEditorUtils::NormalizeMountedContentPath(Path);
	FString FolderOnDisk;
	if (!FPackageName::IsValidLongPackageName(Path, /*bIncludeReadOnlyRoots=*/true)
		|| !FPackageName::TryConvertLongPackageNameToFilename(Path, FolderOnDisk))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Not a content folder under a mounted root: %s"), *Path));
	}

	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	if (IFileManager::Get().DirectoryExists(*FolderOnDisk))
	{
		// Synchronous scan of just this folder so redirectors written since the last scan are listed.
		Registry.ScanPathsSynchronous({Path}, /*bForceRescan=*/false);
	}

	struct FRedirectorRow
	{
		FString ObjectPath;
		FString PackageName;
		FString Destination;
	};
	TMap<FString, FRedirectorRow> Rows;

	const auto InScope = [&Path, bRecursive](const FString& PackageName)
	{
		return bRecursive
			? (PackageName == Path || PackageName.StartsWith(Path + TEXT("/")))
			: FPackageName::GetLongPackagePath(PackageName) == Path;
	};

	FARFilter Filter;
	Filter.ClassPaths.Add(UObjectRedirector::StaticClass()->GetClassPathName());
	Filter.PackagePaths.Add(FName(*Path));
	Filter.bRecursivePaths = bRecursive;
	TArray<FAssetData> RedirectorAssets;
	Registry.GetAssets(Filter, RedirectorAssets);
	for (const FAssetData& AssetData : RedirectorAssets)
	{
		FRedirectorRow Row;
		Row.ObjectPath = AssetData.GetObjectPathString();
		Row.PackageName = AssetData.PackageName.ToString();

		// The destination is a registry tag: no redirector (and so no destination asset) is loaded for it.
		FString TaggedDestination;
		const bool bHasTag = AssetData.GetTagValue(FName(TEXT("DestinationObject")), TaggedDestination) && !TaggedDestination.IsEmpty();
		if (bHasTag)
		{
			// The engine writes a null destination as the tag text "None": a known-null destination, nothing is loaded for it.
			if (TaggedDestination != TEXT("None"))
			{
				Row.Destination = FPackageName::ExportTextPathToObjectPath(TaggedDestination);
			}
		}
		else if (const UObjectRedirector* Resident = FindObject<UObjectRedirector>(nullptr, *Row.ObjectPath))
		{
			Row.Destination = Resident->DestinationObject ? Resident->DestinationObject->GetPathName() : FString();
		}
		else if (const UObjectRedirector* Loaded = Cast<UObjectRedirector>(AssetData.GetAsset()))
		{
			// Only reached for a redirector the registry holds no destination tag for.
			Row.Destination = Loaded->DestinationObject ? Loaded->DestinationObject->GetPathName() : FString();
		}
		Rows.Add(Row.ObjectPath, MoveTemp(Row));
	}

	// Redirectors that exist in memory but are unknown to the registry (the fallback fixup_redirectors uses).
	for (TObjectIterator<UObjectRedirector> It; It; ++It)
	{
		const UObjectRedirector* Redirector = *It;
		if (!IsValid(Redirector) || Redirector->HasAnyFlags(RF_Transient | RF_ClassDefaultObject))
		{
			continue;
		}
		const FString PackageName = Redirector->GetOutermost()->GetName();
		const FString ObjectPath = Redirector->GetPathName();
		if (InScope(PackageName) && !Rows.Contains(ObjectPath))
		{
			FRedirectorRow Row;
			Row.ObjectPath = ObjectPath;
			Row.PackageName = PackageName;
			Row.Destination = Redirector->DestinationObject ? Redirector->DestinationObject->GetPathName() : FString();
			Rows.Add(ObjectPath, MoveTemp(Row));
		}
	}

	TArray<FString> SortedKeys;
	Rows.GetKeys(SortedKeys);
	SortedKeys.Sort([](const FString& A, const FString& B) { return A.Compare(B, ESearchCase::CaseSensitive) < 0; });

	TArray<TSharedPtr<FJsonValue>> RedirectorValues;
	for (const FString& Key : SortedKeys)
	{
		const FRedirectorRow& Row = Rows[Key];

		TArray<FAssetIdentifier> Referencers;
		Registry.GetReferencers(FAssetIdentifier(FName(*Row.PackageName)), Referencers, UE::AssetRegistry::EDependencyCategory::Package);
		TArray<FString> ReferencerPackages;
		for (const FAssetIdentifier& Referencer : Referencers)
		{
			const FString ReferencerPackage = Referencer.PackageName.ToString();
			if (ReferencerPackage != Row.PackageName)
			{
				ReferencerPackages.AddUnique(ReferencerPackage);
			}
		}
		ReferencerPackages.Sort([](const FString& A, const FString& B) { return A.Compare(B, ESearchCase::CaseSensitive) < 0; });

		TArray<TSharedPtr<FJsonValue>> ReferencerValues;
		for (const FString& ReferencerPackage : ReferencerPackages)
		{
			ReferencerValues.Add(MakeShared<FJsonValueString>(ReferencerPackage));
		}

		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("redirector_path"), Row.ObjectPath);
		Entry->SetStringField(TEXT("package"), Row.PackageName);
		if (Row.Destination.IsEmpty())
		{
			Entry->SetField(TEXT("destination"), MakeShared<FJsonValueNull>());
		}
		else
		{
			Entry->SetStringField(TEXT("destination"), Row.Destination);
		}
		Entry->SetNumberField(TEXT("referencer_count"), ReferencerPackages.Num());
		Entry->SetArrayField(TEXT("referencers"), ReferencerValues);
		RedirectorValues.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("path"), Path);
	Data->SetBoolField(TEXT("recursive"), bRecursive);
	Data->SetNumberField(TEXT("count"), RedirectorValues.Num());
	Data->SetArrayField(TEXT("redirectors"), RedirectorValues);
	return FCortexCommandRouter::Success(Data);
}
