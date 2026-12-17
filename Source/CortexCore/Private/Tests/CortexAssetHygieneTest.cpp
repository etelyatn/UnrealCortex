#include "Misc/AutomationTest.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexAssetHygieneTestTypes.h"
#include "CortexCommandRouter.h"
#include "CortexCoreModule.h"
#include "CortexListRedirectorsTestTypes.h"
#include "CortexTypes.h"
#include "DataValidationFixers.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "EditorValidatorSubsystem.h"
#include "Engine/DataTable.h"
#include "Engine/Engine.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/DataValidation.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "Misc/TextBuffer.h"
#include "Modules/ModuleManager.h"
#include "UObject/AssetRegistryTagsContext.h"
#include "UObject/GarbageCollection.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

namespace
{
	void FlushAssetHygieneRegistryEvents()
	{
		IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
		for (int32 Index = 0; Index < 5; ++Index)
		{
			FPlatformProcess::Sleep(0.1f);
			AssetRegistry.Tick(0.0f);
		}
	}
}

EDataValidationResult UCortexAssetHygieneTestAsset::IsDataValid(FDataValidationContext& Context) const
{
	if (Title == TEXT("EngineInvalid"))
	{
		Context.AddError(FText::FromString(TEXT("Engine validation failed")));
		return EDataValidationResult::Invalid;
	}
	if (Title == TEXT("EngineWarn"))
	{
		Context.AddWarning(FText::FromString(TEXT("Engine validation warning")));
		return EDataValidationResult::Valid;
	}
	return EDataValidationResult::NotValidated;
}

bool UCortexAssetHygieneTestValidator::CanValidateAsset_Implementation(
	const FAssetData& InAssetData,
	UObject* InObject,
	FDataValidationContext& InContext) const
{
	(void)InAssetData;
	(void)InContext;
	return Cast<UCortexAssetHygieneTestAsset>(InObject) != nullptr;
}

EDataValidationResult UCortexAssetHygieneTestValidator::ValidateLoadedAsset_Implementation(
	const FAssetData& InAssetData,
	UObject* InAsset,
	FDataValidationContext& InContext)
{
	(void)InAssetData;
	UCortexAssetHygieneTestAsset* Asset = Cast<UCortexAssetHygieneTestAsset>(InAsset);
	if (Asset == nullptr)
	{
		return EDataValidationResult::NotValidated;
	}
	if (Asset->Title == TEXT("InvalidNoFix"))
	{
		AssetMessage(EMessageSeverity::Error, FText::FromString(TEXT("Linked asset is invalid without a fix")));
		return EDataValidationResult::Invalid;
	}
	if (Asset->Title == TEXT("Mutual"))
	{
		const TWeakObjectPtr<UCortexAssetHygieneTestAsset> WeakAsset(Asset);
		auto MakeMutualFix = [WeakAsset](const TCHAR* ResultTitle)
		{
			return UE::DataValidation::MakeFix(
				[WeakAsset, ResultTitle]() -> FFixResult
				{
					UCortexAssetHygieneTestAsset* Target = WeakAsset.Get();
					if (Target == nullptr)
					{
						return FFixResult::Failure(FText::FromString(TEXT("Asset is gone")));
					}
					Target->Modify();
					Target->Title = ResultTitle;
					if (Target->GetOutermost() != nullptr)
					{
						Target->GetOutermost()->MarkPackageDirty();
					}
					return FFixResult::Success(FText::FromString(TEXT("Mutual fix applied")));
				});
		};
		UE::DataValidation::FMutuallyExclusiveFixSet FixSet;
		FixSet.Add(FText::FromString(TEXT("Set Title to MutualA")), MakeMutualFix(TEXT("MutualA")));
		FixSet.Add(FText::FromString(TEXT("Set Title to MutualB")), MakeMutualFix(TEXT("MutualB")));
		TSharedRef<FTokenizedMessage> Message = AssetMessage(EMessageSeverity::Error, FText::FromString(TEXT("Pick one mutual fix")));
		FixSet.CreateTokens([&Message](TSharedRef<FFixToken> Token)
		{
			Message->AddToken(Token);
		});
		return EDataValidationResult::Invalid;
	}
	if (Asset->Title == TEXT("Invalid") || Asset->Title == TEXT("SaveFix") || Asset->Title == TEXT("CrossFix"))
	{
		const TWeakObjectPtr<UCortexAssetHygieneTestAsset> WeakAsset(Asset);
		const bool bSave = Asset->Title == TEXT("SaveFix");
		const bool bCross = Asset->Title == TEXT("CrossFix");
		TSharedRef<UE::DataValidation::IFixer> Fixer = UE::DataValidation::MakeFix(
			[WeakAsset, bSave, bCross]() -> FFixResult
			{
				UCortexAssetHygieneTestAsset* Target = WeakAsset.Get();
				if (Target == nullptr)
				{
					return FFixResult::Failure(FText::FromString(TEXT("Asset is gone")));
				}
				Target->Modify();
				Target->Title = TEXT("Valid");
				UPackage* Package = Target->GetOutermost();
				if (Package != nullptr)
				{
					Package->MarkPackageDirty();
				}
				if (bCross && Target->LinkedAsset != nullptr)
				{
					Target->LinkedAsset->Modify();
					Target->LinkedAsset->Title = TEXT("Valid");
					if (Target->LinkedAsset->GetOutermost() != nullptr)
					{
						Target->LinkedAsset->GetOutermost()->MarkPackageDirty();
					}
				}
				if (bSave && Package != nullptr)
				{
					const FString Filename = FPackageName::LongPackageNameToFilename(
						Package->GetName(), FPackageName::GetAssetPackageExtension());
					FSavePackageArgs SaveArgs;
					SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
					SaveArgs.SaveFlags = SAVE_NoError;
					UPackage::SavePackage(Package, Target, *Filename, SaveArgs);
				}
				return FFixResult::Success(FText::FromString(TEXT("Set Title to Valid")));
			});
		AssetMessage(EMessageSeverity::Error, FText::FromString(TEXT("Title must not be Invalid")))
			->AddToken(Fixer->CreateToken(FText::FromString(TEXT("Set Title to Valid"))));
		return EDataValidationResult::Invalid;
	}
	return EDataValidationResult::Valid;
}

namespace CortexAssetHygieneTest
{
	IAssetRegistry& Registry()
	{
		return FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	}

	FString AssetObjectPath(const FString& PackageName, const FString& AssetName)
	{
		return PackageName + TEXT(".") + AssetName;
	}

	template <typename TAsset>
	TAsset* CreateSavedAsset(
		const FString& PackageName,
		const FName AssetName,
		TFunctionRef<void(TAsset*)> Configure)
	{
		UPackage* Package = CreatePackage(*PackageName);
		if (Package == nullptr)
		{
			return nullptr;
		}
		TAsset* Asset = NewObject<TAsset>(Package, AssetName, RF_Public | RF_Standalone);
		if (Asset == nullptr)
		{
			return nullptr;
		}
		Configure(Asset);
		FAssetRegistryModule::AssetCreated(Asset);
		Package->MarkPackageDirty();
		const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		if (!UPackage::SavePackage(Package, Asset, *Filename, SaveArgs))
		{
			return nullptr;
		}
		Registry().AssetUpdateTags(Asset, EAssetRegistryTagsCaller::FullUpdate);
		Package->ClearDirtyFlag();
		return Asset;
	}

	template <typename TAsset>
	TAsset* CreateSavedAsset(const FString& PackageName, const FName AssetName)
	{
		return CreateSavedAsset<TAsset>(PackageName, AssetName, [](TAsset*) {});
	}

	template <typename TAsset>
	TAsset* CreateUnsavedAsset(
		const FString& PackageName,
		const FName AssetName,
		TFunctionRef<void(TAsset*)> Configure)
	{
		UPackage* Package = CreatePackage(*PackageName);
		if (Package == nullptr)
		{
			return nullptr;
		}
		TAsset* Asset = NewObject<TAsset>(Package, AssetName, RF_Public | RF_Standalone);
		if (Asset != nullptr)
		{
			Configure(Asset);
		}
		return Asset;
	}

	bool CreateSavedRedirector(const FString& PackageName, UObject* Destination)
	{
		UPackage* Package = CreatePackage(*PackageName);
		if (Package == nullptr)
		{
			return false;
		}
		UObjectRedirector* Redirector = NewObject<UObjectRedirector>(
			Package, UObjectRedirector::StaticClass(), FName(*FPackageName::GetShortName(PackageName)), RF_Public | RF_Standalone);
		if (Redirector == nullptr)
		{
			return false;
		}
		Redirector->DestinationObject = Destination;
		Package->MarkPackageDirty();
		FAssetRegistryModule::AssetCreated(Redirector);
		const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		if (!UPackage::SavePackage(Package, Redirector, *Filename, SaveArgs))
		{
			return false;
		}
		Package->ClearDirtyFlag();
		return true;
	}

	void CleanupDirectory(const FString& Dir)
	{
		for (TObjectIterator<UObject> It; It; ++It)
		{
			UObject* Object = *It;
			if (Object != nullptr && Object->GetOutermost() != nullptr && Object->GetOutermost()->GetName().StartsWith(Dir))
			{
				Object->ClearFlags(RF_Standalone | RF_Public);
			}
		}
		for (TObjectIterator<UPackage> It; It; ++It)
		{
			UPackage* Package = *It;
			if (Package != nullptr && Package->GetName().StartsWith(Dir))
			{
				Package->ClearDirtyFlag();
				Package->ClearFlags(RF_Standalone);
				Package->MarkAsGarbage();
			}
		}
		const FString Folder = FPackageName::LongPackageNameToFilename(Dir + TEXT("/"));
		IFileManager::Get().DeleteDirectory(*Folder, false, true);
		Registry().ScanPathsSynchronous({ Dir }, true);
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	}

	FCortexCommandResult RunCore(const TCHAR* Command, const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCoreModule& CoreModule = FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"));
		return CoreModule.GetCommandRouter().Execute(FString::Printf(TEXT("core.%s"), Command), Params);
	}

	const TSharedPtr<FJsonObject> FindAssetEntry(const TSharedPtr<FJsonObject>& Data, const FString& AssetPath)
	{
		const TArray<TSharedPtr<FJsonValue>>* Assets = nullptr;
		if (!Data.IsValid() || !Data->TryGetArrayField(TEXT("assets"), Assets) || Assets == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Assets)
		{
			const TSharedPtr<FJsonObject> Entry = Value->AsObject();
			if (Entry.IsValid() && Entry->GetStringField(TEXT("asset_path")) == AssetPath)
			{
				return Entry;
			}
		}
		return nullptr;
	}

	bool HasMessage(const TSharedPtr<FJsonObject>& Entry, const TCHAR* ArrayName, const FString& Needle)
	{
		const TArray<TSharedPtr<FJsonValue>>* Messages = nullptr;
		if (!Entry.IsValid() || !Entry->TryGetArrayField(ArrayName, Messages) || Messages == nullptr)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Messages)
		{
			const TSharedPtr<FJsonObject> Message = Value->AsObject();
			if (Message.IsValid() && Message->GetStringField(TEXT("message")).Contains(Needle))
			{
				return true;
			}
		}
		return false;
	}

	const TSharedPtr<FJsonObject> FindChange(const TSharedPtr<FJsonObject>& Data, const FString& Path, const FString& Kind)
	{
		const TArray<TSharedPtr<FJsonValue>>* Changes = nullptr;
		if (!Data.IsValid() || !Data->TryGetArrayField(TEXT("changes"), Changes) || Changes == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Changes)
		{
			const TSharedPtr<FJsonObject> Change = Value->AsObject();
			if (Change.IsValid() && Change->GetStringField(TEXT("path")) == Path
				&& Change->GetStringField(TEXT("kind")) == Kind)
			{
				return Change;
			}
		}
		return nullptr;
	}

}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAssetHygieneValidateAssetsTest,
	"Cortex.Core.AssetHygiene.ValidateAssets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexAssetHygieneValidateAssetsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAssetHygieneTest;
	if (!TestNotNull(TEXT("Editor available"), GEditor))
	{
		return false;
	}

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexCoreAssetHygieneTest_%s"), *Suffix);
	ON_SCOPE_EXIT
	{
		CleanupDirectory(Dir);
	};

	const FString ValidPkg = Dir + TEXT("/A_Valid");
	const FString EnginePkg = Dir + TEXT("/B_EngineInvalid");
	const FString ProjectPkg = Dir + TEXT("/C_ProjectInvalid");
	const FString ValidName = TEXT("A_Valid");
	const FString EngineName = TEXT("B_EngineInvalid");
	const FString ProjectName = TEXT("C_ProjectInvalid");
	const FString ValidPath = AssetObjectPath(ValidPkg, ValidName);
	const FString EnginePath = AssetObjectPath(EnginePkg, EngineName);
	const FString ProjectPath = AssetObjectPath(ProjectPkg, ProjectName);

	UCortexAssetHygieneTestAsset* ValidAsset = CreateSavedAsset<UCortexAssetHygieneTestAsset>(
		ValidPkg, FName(*ValidName), [](UCortexAssetHygieneTestAsset* Asset) { Asset->Title = TEXT("Valid"); });
	UCortexAssetHygieneTestAsset* EngineAsset = CreateSavedAsset<UCortexAssetHygieneTestAsset>(
		EnginePkg, FName(*EngineName), [](UCortexAssetHygieneTestAsset* Asset) { Asset->Title = TEXT("EngineInvalid"); });
	UCortexAssetHygieneTestAsset* ProjectAsset = CreateSavedAsset<UCortexAssetHygieneTestAsset>(
		ProjectPkg, FName(*ProjectName), [](UCortexAssetHygieneTestAsset* Asset) { Asset->Title = TEXT("Invalid"); });
	if (!TestTrue(TEXT("validation fixtures saved"), ValidAsset && EngineAsset && ProjectAsset))
	{
		return false;
	}

	UEditorValidatorSubsystem* ValidatorSubsystem = GEditor->GetEditorSubsystem<UEditorValidatorSubsystem>();
	if (!TestNotNull(TEXT("DataValidation subsystem available"), ValidatorSubsystem))
	{
		return false;
	}
	UCortexAssetHygieneTestValidator* Validator = NewObject<UCortexAssetHygieneTestValidator>(GetTransientPackage());
	Validator->AddToRoot();
	ValidatorSubsystem->AddValidator(Validator);
	ON_SCOPE_EXIT
	{
		ValidatorSubsystem->RemoveValidator(Validator);
		Validator->RemoveFromRoot();
		Validator->MarkAsGarbage();
	};

	// Folder validation: engine IsDataValid failure, project validator failure and valid asset.
	TSharedPtr<FJsonObject> AllParams = MakeShared<FJsonObject>();
	AllParams->SetStringField(TEXT("path"), Dir);
	const FCortexCommandResult AllResult = RunCore(TEXT("validate_assets"), AllParams);
	if (!TestTrue(TEXT("validate_assets folder succeeds"), AllResult.bSuccess) || !TestTrue(TEXT("data present"), AllResult.Data.IsValid()))
	{
		return false;
	}
	TestFalse(TEXT("folder is not valid"), AllResult.Data->GetBoolField(TEXT("valid")));
	TestEqual(TEXT("total assets"), static_cast<int32>(AllResult.Data->GetNumberField(TEXT("total"))), 3);
	TestEqual(TEXT("returned count"), static_cast<int32>(AllResult.Data->GetNumberField(TEXT("returned_count"))), 3);
	TestFalse(TEXT("has_more false"), AllResult.Data->GetBoolField(TEXT("has_more")));

	const TSharedPtr<FJsonObject> ValidEntry = FindAssetEntry(AllResult.Data, ValidPath);
	const TSharedPtr<FJsonObject> EngineEntry = FindAssetEntry(AllResult.Data, EnginePath);
	const TSharedPtr<FJsonObject> ProjectEntry = FindAssetEntry(AllResult.Data, ProjectPath);
	if (!TestTrue(TEXT("valid entry present"), ValidEntry.IsValid())
		|| !TestTrue(TEXT("engine entry present"), EngineEntry.IsValid())
		|| !TestTrue(TEXT("project entry present"), ProjectEntry.IsValid()))
	{
		return false;
	}
	TestEqual(TEXT("valid asset result"), ValidEntry->GetStringField(TEXT("result")), FString(TEXT("valid")));
	TestTrue(TEXT("valid asset valid"), ValidEntry->GetBoolField(TEXT("valid")));
	TestEqual(TEXT("engine asset result"), EngineEntry->GetStringField(TEXT("result")), FString(TEXT("invalid")));
	TestTrue(TEXT("engine error reported"), HasMessage(EngineEntry, TEXT("errors"), TEXT("Engine validation failed")));
	TestEqual(TEXT("project asset result"), ProjectEntry->GetStringField(TEXT("result")), FString(TEXT("invalid")));
	TestTrue(TEXT("project error reported"), HasMessage(ProjectEntry, TEXT("errors"), TEXT("Title must not be Invalid")));

	// Paging.
	{
		TSharedPtr<FJsonObject> PageParams = MakeShared<FJsonObject>();
		PageParams->SetStringField(TEXT("path"), Dir);
		PageParams->SetNumberField(TEXT("limit"), 2);
		PageParams->SetNumberField(TEXT("offset"), 0);
		const FCortexCommandResult Page = RunCore(TEXT("validate_assets"), PageParams);
		TestTrue(TEXT("page 1 succeeds"), Page.bSuccess);
		if (Page.bSuccess && Page.Data.IsValid())
		{
			TestEqual(TEXT("page 1 total"), static_cast<int32>(Page.Data->GetNumberField(TEXT("total"))), 3);
			TestEqual(TEXT("page 1 returned"), static_cast<int32>(Page.Data->GetNumberField(TEXT("returned_count"))), 2);
			TestTrue(TEXT("page 1 has_more"), Page.Data->GetBoolField(TEXT("has_more")));
		}
		PageParams->SetNumberField(TEXT("offset"), 2);
		const FCortexCommandResult Page2 = RunCore(TEXT("validate_assets"), PageParams);
		TestTrue(TEXT("page 2 succeeds"), Page2.bSuccess);
		if (Page2.bSuccess && Page2.Data.IsValid())
		{
			TestEqual(TEXT("page 2 returned"), static_cast<int32>(Page2.Data->GetNumberField(TEXT("returned_count"))), 1);
			TestFalse(TEXT("page 2 has_more"), Page2.Data->GetBoolField(TEXT("has_more")));
		}
	}

	// Refusals and strict path resolution.
	{
		TSharedPtr<FJsonObject> BadLimit = MakeShared<FJsonObject>();
		BadLimit->SetStringField(TEXT("path"), Dir);
		BadLimit->SetNumberField(TEXT("limit"), 0);
		TestEqual(TEXT("limit 0 refused"), RunCore(TEXT("validate_assets"), BadLimit).ErrorCode, CortexErrorCodes::InvalidField);

		TSharedPtr<FJsonObject> TooLargeLimit = MakeShared<FJsonObject>();
		TooLargeLimit->SetStringField(TEXT("path"), Dir);
		TooLargeLimit->SetNumberField(TEXT("limit"), 201);
		TestEqual(TEXT("limit 201 refused"), RunCore(TEXT("validate_assets"), TooLargeLimit).ErrorCode, CortexErrorCodes::LimitExceeded);

		TSharedPtr<FJsonObject> MissingScope = MakeShared<FJsonObject>();
		TestEqual(TEXT("missing scope refused"), RunCore(TEXT("validate_assets"), MissingScope).ErrorCode, CortexErrorCodes::InvalidField);

		TSharedPtr<FJsonObject> BothScopes = MakeShared<FJsonObject>();
		BothScopes->SetStringField(TEXT("path"), Dir);
		TArray<TSharedPtr<FJsonValue>> AssetValues;
		AssetValues.Add(MakeShared<FJsonValueString>(ValidPath));
		BothScopes->SetArrayField(TEXT("assets"), AssetValues);
		TestEqual(TEXT("both scope refused"), RunCore(TEXT("validate_assets"), BothScopes).ErrorCode, CortexErrorCodes::InvalidField);

		TSharedPtr<FJsonObject> NonBool = MakeShared<FJsonObject>();
		NonBool->SetStringField(TEXT("path"), Dir);
		NonBool->SetStringField(TEXT("fix"), TEXT("true"));
		TestEqual(TEXT("string fix refused"), RunCore(TEXT("validate_assets"), NonBool).ErrorCode, CortexErrorCodes::InvalidField);

		TArray<TSharedPtr<FJsonValue>> TypoAssets;
		TypoAssets.Add(MakeShared<FJsonValueString>(ProjectPkg + TEXT(".Typo")));
		TSharedPtr<FJsonObject> TypoParams = MakeShared<FJsonObject>();
		TypoParams->SetArrayField(TEXT("assets"), TypoAssets);
		TestEqual(TEXT("typo object path refused"), RunCore(TEXT("validate_assets"), TypoParams).ErrorCode, CortexErrorCodes::AssetNotFound);
	}

	// Dry-run preview does not mutate or dirty.
	{
		ProjectAsset->GetOutermost()->ClearDirtyFlag();
		TArray<TSharedPtr<FJsonValue>> AssetValues;
		AssetValues.Add(MakeShared<FJsonValueString>(ProjectPath));
		TSharedPtr<FJsonObject> DryParams = MakeShared<FJsonObject>();
		DryParams->SetArrayField(TEXT("assets"), AssetValues);
		DryParams->SetBoolField(TEXT("fix"), true);
		DryParams->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult Dry = RunCore(TEXT("validate_assets"), DryParams);
		if (!TestTrue(TEXT("dry_run succeeds"), Dry.bSuccess) || !TestTrue(TEXT("dry_run data"), Dry.Data.IsValid()))
		{
			return false;
		}
		const TSharedPtr<FJsonObject> Entry = FindAssetEntry(Dry.Data, ProjectPath);
		if (TestTrue(TEXT("dry_run entry present"), Entry.IsValid()))
		{
			TestEqual(TEXT("dry_run still invalid"), Entry->GetStringField(TEXT("result")), FString(TEXT("invalid")));
			const TArray<TSharedPtr<FJsonValue>>* Planned = nullptr;
			TestTrue(TEXT("planned fixes present"), Entry->TryGetArrayField(TEXT("planned_fixes"), Planned) && Planned != nullptr && Planned->Num() == 1);
			TestFalse(TEXT("fixed false on dry_run"), Entry->GetBoolField(TEXT("fixed")));
		}
		TestEqual(TEXT("dry_run leaves title"), ProjectAsset->Title, FString(TEXT("Invalid")));
		TestFalse(TEXT("dry_run leaves package clean"), ProjectAsset->GetOutermost()->IsDirty());
		TestEqual(TEXT("dry_run fixed_count zero"), static_cast<int32>(Dry.Data->GetNumberField(TEXT("fixed_count"))), 0);
	}

	// Real fix applies the token, reports changes and revalidates.
	{
		TArray<TSharedPtr<FJsonValue>> AssetValues;
		AssetValues.Add(MakeShared<FJsonValueString>(ProjectPath));
		TSharedPtr<FJsonObject> FixParams = MakeShared<FJsonObject>();
		FixParams->SetArrayField(TEXT("assets"), AssetValues);
		FixParams->SetBoolField(TEXT("fix"), true);
		const FCortexCommandResult Fixed = RunCore(TEXT("validate_assets"), FixParams);
		if (!TestTrue(TEXT("fix succeeds"), Fixed.bSuccess) || !TestTrue(TEXT("fix data"), Fixed.Data.IsValid()))
		{
			return false;
		}
		const TSharedPtr<FJsonObject> Entry = FindAssetEntry(Fixed.Data, ProjectPath);
		if (TestTrue(TEXT("fixed entry present"), Entry.IsValid()))
		{
			TestEqual(TEXT("fixed asset valid"), Entry->GetStringField(TEXT("result")), FString(TEXT("valid")));
			TestTrue(TEXT("fixed asset valid flag"), Entry->GetBoolField(TEXT("valid")));
			TestTrue(TEXT("fixed true"), Entry->GetBoolField(TEXT("fixed")));
			const TArray<TSharedPtr<FJsonValue>>* Applied = nullptr;
			TestTrue(TEXT("applied_fixes present"), Entry->TryGetArrayField(TEXT("applied_fixes"), Applied) && Applied != nullptr && Applied->Num() == 1);
			if (Applied != nullptr && Applied->Num() == 1)
			{
				TestTrue(TEXT("applied fix success"), (*Applied)[0]->AsObject()->GetBoolField(TEXT("success")));
			}
		}
		TestEqual(TEXT("title fixed"), ProjectAsset->Title, FString(TEXT("Valid")));
		TestEqual(TEXT("fixed_count one"), static_cast<int32>(Fixed.Data->GetNumberField(TEXT("fixed_count"))), 1);
		const TArray<TSharedPtr<FJsonValue>>* Changed = nullptr;
		if (TestTrue(TEXT("changed_packages present"), Fixed.Data->TryGetArrayField(TEXT("changed_packages"), Changed) && Changed != nullptr))
		{
			TestTrue(TEXT("changed package reports asset package"),
				Changed->ContainsByPredicate([&ProjectPkg](const TSharedPtr<FJsonValue>& Value)
				{
					return Value->AsString() == ProjectPkg;
				}));
		}

		const FCortexCommandResult Revalidate = RunCore(TEXT("validate_assets"), FixParams);
		TestTrue(TEXT("revalidate succeeds"), Revalidate.bSuccess);
		if (Revalidate.bSuccess && Revalidate.Data.IsValid())
		{
			TestTrue(TEXT("fixed asset stays valid"), Revalidate.Data->GetBoolField(TEXT("valid")));
		}
	}

	// Real fix is refused inside a batch.
	{
		TArray<TSharedPtr<FJsonValue>> AssetValues;
		AssetValues.Add(MakeShared<FJsonValueString>(ProjectPath));
		TSharedPtr<FJsonObject> StepParams = MakeShared<FJsonObject>();
		StepParams->SetArrayField(TEXT("assets"), AssetValues);
		StepParams->SetBoolField(TEXT("fix"), true);
		TSharedPtr<FJsonObject> Step = MakeShared<FJsonObject>();
		Step->SetStringField(TEXT("command"), TEXT("core.validate_assets"));
		Step->SetObjectField(TEXT("params"), StepParams);
		TArray<TSharedPtr<FJsonValue>> Steps;
		Steps.Add(MakeShared<FJsonValueObject>(Step));
		TSharedPtr<FJsonObject> BatchParams = MakeShared<FJsonObject>();
		BatchParams->SetArrayField(TEXT("commands"), Steps);
		FCortexCoreModule& CoreModule = FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"));
		const FCortexCommandResult Batch = CoreModule.GetCommandRouter().Execute(TEXT("batch_query"), BatchParams);
		TestTrue(TEXT("batch executes"), Batch.bSuccess);
		if (Batch.bSuccess && Batch.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Results = nullptr;
			TestTrue(TEXT("batch results present"), Batch.Data->TryGetArrayField(TEXT("results"), Results) && Results != nullptr && Results->Num() == 1);
			if (Results != nullptr && Results->Num() == 1)
			{
				const TSharedPtr<FJsonObject> StepResult = (*Results)[0]->AsObject();
				TestFalse(TEXT("batch fix step fails"), StepResult->GetBoolField(TEXT("success")));
				TestEqual(TEXT("batch fix refusal code"), StepResult->GetStringField(TEXT("error_code")), CortexErrorCodes::InvalidOperation);
			}
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAssetHygieneValidateEdgeTest,
	"Cortex.Core.AssetHygiene.ValidateAssetsEdgeCases",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexAssetHygieneValidateEdgeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAssetHygieneTest;
	if (!TestNotNull(TEXT("Editor available"), GEditor))
	{
		return false;
	}

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexCoreAssetHygieneTest_%s"), *Suffix);
	ON_SCOPE_EXIT
	{
		CleanupDirectory(Dir);
	};

	UEditorValidatorSubsystem* ValidatorSubsystem = GEditor->GetEditorSubsystem<UEditorValidatorSubsystem>();
	if (!TestNotNull(TEXT("DataValidation subsystem available"), ValidatorSubsystem))
	{
		return false;
	}
	UCortexAssetHygieneTestValidator* Validator = NewObject<UCortexAssetHygieneTestValidator>(GetTransientPackage());
	Validator->AddToRoot();
	ValidatorSubsystem->AddValidator(Validator);
	ON_SCOPE_EXIT
	{
		ValidatorSubsystem->RemoveValidator(Validator);
		Validator->RemoveFromRoot();
		Validator->MarkAsGarbage();
	};

	// Mutually exclusive fixes: only one alternative can apply.
	{
		const FString MutualPkg = Dir + TEXT("/Mutual");
		const FString MutualPath = AssetObjectPath(MutualPkg, TEXT("Mutual"));
		UCortexAssetHygieneTestAsset* MutualAsset = CreateSavedAsset<UCortexAssetHygieneTestAsset>(
			MutualPkg, TEXT("Mutual"), [](UCortexAssetHygieneTestAsset* Asset) { Asset->Title = TEXT("Mutual"); });
		if (!TestNotNull(TEXT("mutual asset saved"), MutualAsset))
		{
			return false;
		}
		TArray<TSharedPtr<FJsonValue>> AssetValues;
		AssetValues.Add(MakeShared<FJsonValueString>(MutualPath));
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetArrayField(TEXT("assets"), AssetValues);
		Params->SetBoolField(TEXT("fix"), true);
		const FCortexCommandResult Result = RunCore(TEXT("validate_assets"), Params);
		if (!TestTrue(TEXT("mutual fix succeeds"), Result.bSuccess) || !TestTrue(TEXT("mutual data"), Result.Data.IsValid()))
		{
			return false;
		}
		const TSharedPtr<FJsonObject> Entry = FindAssetEntry(Result.Data, MutualPath);
		if (TestTrue(TEXT("mutual entry present"), Entry.IsValid()))
		{
			const TArray<TSharedPtr<FJsonValue>>* Applied = nullptr;
			TestTrue(TEXT("mutual applied fixes present"), Entry->TryGetArrayField(TEXT("applied_fixes"), Applied) && Applied != nullptr);
			TestEqual(TEXT("mutual applies exactly one fix"), Applied != nullptr ? Applied->Num() : -1, 1);
			TestTrue(TEXT("mutual row fixed"), Entry->GetBoolField(TEXT("fixed")));
		}
		TestTrue(TEXT("mutual title changed"), MutualAsset->Title == TEXT("MutualA") || MutualAsset->Title == TEXT("MutualB"));
	}

	// A fixer changing another asset on the page is reflected by whole-page revalidation.
	{
		const FString LinkedPkg = Dir + TEXT("/Linked");
		const FString LinkedPath = AssetObjectPath(LinkedPkg, TEXT("Linked"));
		UCortexAssetHygieneTestAsset* Linked = CreateSavedAsset<UCortexAssetHygieneTestAsset>(
			LinkedPkg, TEXT("Linked"), [](UCortexAssetHygieneTestAsset* Asset) { Asset->Title = TEXT("InvalidNoFix"); });
		const FString CrossPkg = Dir + TEXT("/Cross");
		const FString CrossPath = AssetObjectPath(CrossPkg, TEXT("Cross"));
		UCortexAssetHygieneTestAsset* Cross = CreateSavedAsset<UCortexAssetHygieneTestAsset>(
			CrossPkg, TEXT("Cross"), [Linked](UCortexAssetHygieneTestAsset* Asset)
			{
				Asset->Title = TEXT("CrossFix");
				Asset->LinkedAsset = Linked;
			});
		if (!TestTrue(TEXT("cross-revalidation fixtures saved"), Linked != nullptr && Cross != nullptr))
		{
			return false;
		}
		TArray<TSharedPtr<FJsonValue>> AssetValues;
		AssetValues.Add(MakeShared<FJsonValueString>(CrossPath));
		AssetValues.Add(MakeShared<FJsonValueString>(LinkedPath));
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetArrayField(TEXT("assets"), AssetValues);
		Params->SetBoolField(TEXT("fix"), true);
		const FCortexCommandResult Result = RunCore(TEXT("validate_assets"), Params);
		if (!TestTrue(TEXT("cross fix succeeds"), Result.bSuccess) || !TestTrue(TEXT("cross data"), Result.Data.IsValid()))
		{
			return false;
		}
		const TSharedPtr<FJsonObject> LinkedEntry = FindAssetEntry(Result.Data, LinkedPath);
		if (TestTrue(TEXT("linked entry present"), LinkedEntry.IsValid()))
		{
			TestEqual(TEXT("linked asset revalidated valid"), LinkedEntry->GetStringField(TEXT("result")), FString(TEXT("valid")));
			TestTrue(TEXT("linked asset valid flag"), LinkedEntry->GetBoolField(TEXT("valid")));
			TestFalse(TEXT("linked asset not marked fixed"), LinkedEntry->GetBoolField(TEXT("fixed")));
		}
		TestEqual(TEXT("linked title fixed"), Linked->Title, FString(TEXT("Valid")));
		TestEqual(TEXT("cross fixed_count"), static_cast<int32>(Result.Data->GetNumberField(TEXT("fixed_count"))), 1);
	}

	// A fixer-owned save is reported in saved_packages.
	{
		const FString SavePkg = Dir + TEXT("/SaveFix");
		const FString SavePath = AssetObjectPath(SavePkg, TEXT("SaveFix"));
		UCortexAssetHygieneTestAsset* SaveAsset = CreateSavedAsset<UCortexAssetHygieneTestAsset>(
			SavePkg, TEXT("SaveFix"), [](UCortexAssetHygieneTestAsset* Asset) { Asset->Title = TEXT("SaveFix"); });
		if (!TestNotNull(TEXT("save-fix asset saved"), SaveAsset))
		{
			return false;
		}
		TArray<TSharedPtr<FJsonValue>> AssetValues;
		AssetValues.Add(MakeShared<FJsonValueString>(SavePath));
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetArrayField(TEXT("assets"), AssetValues);
		Params->SetBoolField(TEXT("fix"), true);
		const FCortexCommandResult Result = RunCore(TEXT("validate_assets"), Params);
		if (!TestTrue(TEXT("save fix succeeds"), Result.bSuccess) || !TestTrue(TEXT("save fix data"), Result.Data.IsValid()))
		{
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>* SavedPackages = nullptr;
		if (TestTrue(TEXT("saved_packages present"), Result.Data->TryGetArrayField(TEXT("saved_packages"), SavedPackages) && SavedPackages != nullptr))
		{
			TestTrue(TEXT("fixer save reported"), SavedPackages->ContainsByPredicate(
				[&SavePkg](const TSharedPtr<FJsonValue>& Value) { return Value->AsString() == SavePkg; }));
		}
		const TSharedPtr<FJsonObject> Entry = FindAssetEntry(Result.Data, SavePath);
		if (TestTrue(TEXT("save-fix entry present"), Entry.IsValid()))
		{
			TestTrue(TEXT("save-fix row fixed"), Entry->GetBoolField(TEXT("fixed")));
			TestEqual(TEXT("save-fix revalidated valid"), Entry->GetStringField(TEXT("result")), FString(TEXT("valid")));
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAssetHygieneMetadataTest,
	"Cortex.Core.AssetHygiene.Metadata",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexAssetHygieneMetadataTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAssetHygieneTest;
	if (!TestNotNull(TEXT("Editor available"), GEditor))
	{
		return false;
	}

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexCoreAssetHygieneTest_%s"), *Suffix);
	ON_SCOPE_EXIT
	{
		CleanupDirectory(Dir);
	};

	const FString TablePkg = Dir + TEXT("/DT_Meta");
	const FString TableName = TEXT("DT_Meta");
	const FString TablePath = AssetObjectPath(TablePkg, TableName);
	UDataTable* Table = CreateSavedAsset<UDataTable>(TablePkg, FName(*TableName), [](UDataTable* InTable)
	{
		InTable->RowStruct = FCortexAssetHygieneTestRow::StaticStruct();
		FCortexAssetHygieneTestRow Row;
		Row.Value = 3;
		Row.Label = TEXT("row");
		InTable->AddRow(FName(TEXT("RowA")), Row);
	});

	const FString AssetPkg = Dir + TEXT("/DA_Meta");
	const FString AssetName = TEXT("DA_Meta");
	const FString AssetPath = AssetObjectPath(AssetPkg, AssetName);
	UCortexAssetHygieneTestAsset* Asset = CreateSavedAsset<UCortexAssetHygieneTestAsset>(AssetPkg, FName(*AssetName));
	if (!TestTrue(TEXT("metadata fixtures saved"), Table != nullptr && Asset != nullptr))
	{
		return false;
	}

	// DataTable metadata shows RowStructure.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), TablePath);
		const FCortexCommandResult Result = RunCore(TEXT("get_asset_metadata"), Params);
		if (!TestTrue(TEXT("DataTable metadata succeeds"), Result.bSuccess) || !TestTrue(TEXT("data present"), Result.Data.IsValid()))
		{
			return false;
		}
		TestEqual(TEXT("DataTable class"), Result.Data->GetStringField(TEXT("asset_class")), FString(TEXT("DataTable")));
		TestEqual(TEXT("DataTable package"), Result.Data->GetStringField(TEXT("package_path")), TablePkg);
		const TSharedPtr<FJsonObject>* Tags = nullptr;
		if (TestTrue(TEXT("tags present"), Result.Data->TryGetObjectField(TEXT("tags"), Tags) && Tags != nullptr))
		{
			FString RowStructure;
			TestTrue(TEXT("RowStructure tag present"), (*Tags)->TryGetStringField(TEXT("RowStructure"), RowStructure));
			TestTrue(
				FString::Printf(TEXT("RowStructure names fixture struct (got '%s')"), *RowStructure),
				RowStructure.Contains(TEXT("CortexAssetHygieneTestRow")));
		}
	}

	// Initial writable/read-only tag readback.
	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), AssetPath);
	const FCortexCommandResult InitialMeta = RunCore(TEXT("get_asset_metadata"), GetParams);
	FString InitialTag;
	if (TestTrue(TEXT("initial metadata succeeds"), InitialMeta.bSuccess && InitialMeta.Data.IsValid()))
	{
		const TSharedPtr<FJsonObject>* Tags = nullptr;
		if (TestTrue(TEXT("initial tags"), InitialMeta.Data->TryGetObjectField(TEXT("tags"), Tags) && Tags != nullptr))
		{
			TestTrue(TEXT("TagLabel present"), (*Tags)->TryGetStringField(TEXT("TagLabel"), InitialTag));
			FString ReadOnly;
			TestTrue(TEXT("ReadOnlyMeta present"), (*Tags)->TryGetStringField(TEXT("ReadOnlyMeta"), ReadOnly));
		}
	}

	// Dry run reports the prospective change without mutating or dirtying.
	{
		TSharedPtr<FJsonObject> Tags = MakeShared<FJsonObject>();
		Tags->SetStringField(TEXT("TagLabel"), TEXT("preview"));
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetObjectField(TEXT("tags"), Tags);
		Params->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult Dry = RunCore(TEXT("set_asset_metadata"), Params);
		if (TestTrue(TEXT("metadata dry_run succeeds"), Dry.bSuccess) && Dry.Data.IsValid())
		{
			TestTrue(TEXT("dry_run echoes"), Dry.Data->GetBoolField(TEXT("dry_run")));
			TestFalse(TEXT("dry_run not applied"), Dry.Data->GetBoolField(TEXT("applied")));
			const TArray<TSharedPtr<FJsonValue>>* Changed = nullptr;
			if (TestTrue(TEXT("dry_run changed present"), Dry.Data->TryGetArrayField(TEXT("changed"), Changed) && Changed != nullptr && Changed->Num() == 1))
			{
				const TSharedPtr<FJsonObject> Change = (*Changed)[0]->AsObject();
				TestEqual(TEXT("dry_run old tag"), Change->GetStringField(TEXT("old")), InitialTag);
				TestEqual(TEXT("dry_run new tag"), Change->GetStringField(TEXT("new")), FString(TEXT("preview")));
			}
		}
		TestEqual(TEXT("dry_run leaves property"), Asset->TagLabel, FString(TEXT("initial")));
		TestFalse(TEXT("dry_run leaves package clean"), Asset->GetOutermost()->IsDirty());
	}

	// Real write updates property, dirty state and the registry readback.
	{
		TSharedPtr<FJsonObject> Tags = MakeShared<FJsonObject>();
		Tags->SetStringField(TEXT("TagLabel"), TEXT("changed"));
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetObjectField(TEXT("tags"), Tags);
		const FCortexCommandResult Applied = RunCore(TEXT("set_asset_metadata"), Params);
		if (!TestTrue(TEXT("metadata set succeeds"), Applied.bSuccess) || !TestTrue(TEXT("set data"), Applied.Data.IsValid()))
		{
			return false;
		}
		TestTrue(TEXT("set applied"), Applied.Data->GetBoolField(TEXT("applied")));
		TestTrue(TEXT("set unsaved"), Applied.Data->GetBoolField(TEXT("unsaved")));
		const TArray<TSharedPtr<FJsonValue>>* Changed = nullptr;
		if (TestTrue(TEXT("set changed present"), Applied.Data->TryGetArrayField(TEXT("changed"), Changed) && Changed != nullptr && Changed->Num() == 1))
		{
			const TSharedPtr<FJsonObject> Change = (*Changed)[0]->AsObject();
			TestEqual(TEXT("set old tag"), Change->GetStringField(TEXT("old")), InitialTag);
			TestEqual(TEXT("set new tag"), Change->GetStringField(TEXT("new")), FString(TEXT("changed")));
		}
		TestEqual(TEXT("property updated"), Asset->TagLabel, FString(TEXT("changed")));

		const FCortexCommandResult Immediate = RunCore(TEXT("get_asset_metadata"), GetParams);
		FString ImmediateTag;
		if (TestTrue(TEXT("immediate metadata succeeds"), Immediate.bSuccess && Immediate.Data.IsValid()))
		{
			const TSharedPtr<FJsonObject>* TagPtr = nullptr;
			if (TestTrue(TEXT("immediate tags"), Immediate.Data->TryGetObjectField(TEXT("tags"), TagPtr) && TagPtr != nullptr))
			{
				TestTrue(TEXT("immediate TagLabel"), (*TagPtr)->TryGetStringField(TEXT("TagLabel"), ImmediateTag));
				TestEqual(TEXT("registry tag updated"), ImmediateTag, FString(TEXT("changed")));
			}
		}

		// Persist through core.save_asset and reload from disk.
		TSharedPtr<FJsonObject> SaveParams = MakeShared<FJsonObject>();
		SaveParams->SetStringField(TEXT("asset_path"), AssetPath);
		const FCortexCommandResult Saved = RunCore(TEXT("save_asset"), SaveParams);
		TestTrue(TEXT("save_asset succeeds"), Saved.bSuccess);

		TSharedPtr<FJsonObject> ReloadParams = MakeShared<FJsonObject>();
		ReloadParams->SetStringField(TEXT("asset_path"), AssetPath);
		const FCortexCommandResult Reloaded = RunCore(TEXT("reload_asset"), ReloadParams);
		TestTrue(TEXT("reload_asset succeeds"), Reloaded.bSuccess);

		const FCortexCommandResult AfterReload = RunCore(TEXT("get_asset_metadata"), GetParams);
		FString ReloadedTag;
		if (TestTrue(TEXT("reloaded metadata succeeds"), AfterReload.bSuccess && AfterReload.Data.IsValid()))
		{
			const TSharedPtr<FJsonObject>* TagPtr = nullptr;
			if (TestTrue(TEXT("reloaded tags"), AfterReload.Data->TryGetObjectField(TEXT("tags"), TagPtr) && TagPtr != nullptr))
			{
				TestTrue(TEXT("reloaded TagLabel"), (*TagPtr)->TryGetStringField(TEXT("TagLabel"), ReloadedTag));
				TestEqual(TEXT("tag persisted through save+reload"), ReloadedTag, FString(TEXT("changed")));
			}
		}
	}

	// Clearing a tag omits it from the registry map and reports new: null.
	{
		UCortexAssetHygieneTestAsset* ReloadedAsset = FindObject<UCortexAssetHygieneTestAsset>(nullptr, *AssetPath);
		if (!TestNotNull(TEXT("reloaded asset loaded"), ReloadedAsset))
		{
			return false;
		}
		TSharedPtr<FJsonObject> Tags = MakeShared<FJsonObject>();
		Tags->SetStringField(TEXT("TagLabel"), TEXT(""));
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetObjectField(TEXT("tags"), Tags);
		const FCortexCommandResult Cleared = RunCore(TEXT("set_asset_metadata"), Params);
		if (TestTrue(TEXT("clear succeeds"), Cleared.bSuccess) && Cleared.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Changed = nullptr;
			if (TestTrue(TEXT("clear changed"), Cleared.Data->TryGetArrayField(TEXT("changed"), Changed) && Changed != nullptr && Changed->Num() == 1))
			{
				TestTrue(TEXT("cleared new is null"), (*Changed)[0]->AsObject()->HasTypedField<EJson::Null>(TEXT("new")));
			}
		}
		const FCortexCommandResult AfterClear = RunCore(TEXT("get_asset_metadata"), GetParams);
		if (TestTrue(TEXT("metadata after clear"), AfterClear.bSuccess && AfterClear.Data.IsValid()))
		{
			const TSharedPtr<FJsonObject>* TagsObj = nullptr;
			if (TestTrue(TEXT("tags after clear"), AfterClear.Data->TryGetObjectField(TEXT("tags"), TagsObj) && TagsObj != nullptr))
			{
				TestFalse(TEXT("empty tag omitted"), (*TagsObj)->HasField(TEXT("TagLabel")));
			}
		}
	}

	// Setting a fixed-array searchable tag updates only the exposed tag element (index 0).
	{
		UCortexAssetHygieneTestAsset* LoadedAsset = FindObject<UCortexAssetHygieneTestAsset>(nullptr, *AssetPath);
		if (!TestNotNull(TEXT("asset loaded for fixed array tag"), LoadedAsset))
		{
			return false;
		}
		TSharedPtr<FJsonObject> Tags = MakeShared<FJsonObject>();
		Tags->SetNumberField(TEXT("SearchableFixed"), 5);
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetObjectField(TEXT("tags"), Tags);
		const FCortexCommandResult Result = RunCore(TEXT("set_asset_metadata"), Params);
		TestTrue(TEXT("fixed-array tag set succeeds"), Result.bSuccess);
		TestEqual(TEXT("fixed-array element 0 updated"), LoadedAsset->SearchableFixed[0], 5);
		TestEqual(TEXT("fixed-array element 1 preserved"), LoadedAsset->SearchableFixed[1], 2);
		TestEqual(TEXT("fixed-array element 2 preserved"), LoadedAsset->SearchableFixed[2], 3);
		const FCortexCommandResult Meta = RunCore(TEXT("get_asset_metadata"), GetParams);
		if (TestTrue(TEXT("fixed-array metadata succeeds"), Meta.bSuccess && Meta.Data.IsValid()))
		{
			const TSharedPtr<FJsonObject>* MetaTags = nullptr;
			FString FixedValue;
			if (TestTrue(TEXT("fixed-array tags present"), Meta.Data->TryGetObjectField(TEXT("tags"), MetaTags) && MetaTags != nullptr))
			{
				TestTrue(TEXT("fixed-array tag present"), (*MetaTags)->TryGetStringField(TEXT("SearchableFixed"), FixedValue));
				TestEqual(TEXT("fixed-array tag element 0"), FixedValue, FString(TEXT("5")));
			}
		}
	}

	// Read-only, unknown, bad-type, instanced and strict-path refusals.
	{
		auto SetTag = [&AssetPath](const FString& Tag, const TSharedPtr<FJsonValue>& Value) -> FCortexCommandResult
		{
			TSharedPtr<FJsonObject> Tags = MakeShared<FJsonObject>();
			Tags->SetField(Tag, Value);
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			Params->SetObjectField(TEXT("tags"), Tags);
			return RunCore(TEXT("set_asset_metadata"), Params);
		};

		const FCortexCommandResult ReadOnly = SetTag(TEXT("ReadOnlyMeta"), MakeShared<FJsonValueString>(TEXT("changed")));
		TestFalse(TEXT("read-only tag refused"), ReadOnly.bSuccess);
		TestEqual(TEXT("read-only code"), ReadOnly.ErrorCode, CortexErrorCodes::PropertyNotEditable);
		TestTrue(TEXT("read-only details present"), ReadOnly.ErrorDetails.IsValid());

		const FCortexCommandResult Unknown = SetTag(TEXT("NoSuchTag"), MakeShared<FJsonValueString>(TEXT("x")));
		TestFalse(TEXT("unknown tag refused"), Unknown.bSuccess);
		TestEqual(TEXT("unknown tag code"), Unknown.ErrorCode, CortexErrorCodes::InvalidField);

		const FCortexCommandResult BadType = SetTag(TEXT("TagLabel"), MakeShared<FJsonValueNumber>(7));
		TestFalse(TEXT("bad type refused"), BadType.bSuccess);
		TestEqual(TEXT("bad type code"), BadType.ErrorCode, CortexErrorCodes::InvalidPropertyValue);

		const FCortexCommandResult Instanced = SetTag(TEXT("InstancedTag"), MakeShared<FJsonValueNull>());
		TestFalse(TEXT("instanced metadata refused"), Instanced.bSuccess);
		TestEqual(TEXT("instanced metadata code"), Instanced.ErrorCode, CortexErrorCodes::UnsupportedOperation);

		TSharedPtr<FJsonObject> TableRowTags = MakeShared<FJsonObject>();
		TableRowTags->SetStringField(TEXT("RowStructure"), TEXT("/Script/Engine.DataTable"));
		TSharedPtr<FJsonObject> TableSetParams = MakeShared<FJsonObject>();
		TableSetParams->SetStringField(TEXT("asset_path"), TablePath);
		TableSetParams->SetObjectField(TEXT("tags"), TableRowTags);
		const FCortexCommandResult TableReadOnly = RunCore(TEXT("set_asset_metadata"), TableSetParams);
		TestFalse(TEXT("DataTable RowStructure refused"), TableReadOnly.bSuccess);
		TestEqual(TEXT("DataTable RowStructure code"), TableReadOnly.ErrorCode, CortexErrorCodes::PropertyNotEditable);

		TSharedPtr<FJsonObject> TypoParams = MakeShared<FJsonObject>();
		TypoParams->SetStringField(TEXT("asset_path"), AssetPkg + TEXT(".Typo"));
		TestEqual(TEXT("typo metadata path refused"), RunCore(TEXT("get_asset_metadata"), TypoParams).ErrorCode, CortexErrorCodes::AssetNotFound);
		TSharedPtr<FJsonObject> TypoTags = MakeShared<FJsonObject>();
		TypoTags->SetStringField(TEXT("TagLabel"), TEXT("x"));
		TypoParams->SetObjectField(TEXT("tags"), TypoTags);
		TestEqual(TEXT("typo set path refused"), RunCore(TEXT("set_asset_metadata"), TypoParams).ErrorCode, CortexErrorCodes::AssetNotFound);

		// A loaded embedded subobject is not an asset and must not resolve through the registry.
		UCortexAssetHygieneTestAsset* LoadedAsset = FindObject<UCortexAssetHygieneTestAsset>(nullptr, *AssetPath);
		if (TestNotNull(TEXT("asset loaded for subobject refusal"), LoadedAsset))
		{
			UCortexAssetHygieneTestInstanced* Child = NewObject<UCortexAssetHygieneTestInstanced>(LoadedAsset, TEXT("ChildMeta"));
			const FString ChildPath = Child->GetPathName();
			TSharedPtr<FJsonObject> ChildParams = MakeShared<FJsonObject>();
			ChildParams->SetStringField(TEXT("asset_path"), ChildPath);
			TestEqual(TEXT("subobject metadata read refused"), RunCore(TEXT("get_asset_metadata"), ChildParams).ErrorCode, CortexErrorCodes::AssetNotFound);
			TSharedPtr<FJsonObject> ChildTags = MakeShared<FJsonObject>();
			ChildTags->SetStringField(TEXT("Name"), TEXT("x"));
			ChildParams->SetObjectField(TEXT("tags"), ChildTags);
			TestEqual(TEXT("subobject metadata write refused"), RunCore(TEXT("set_asset_metadata"), ChildParams).ErrorCode, CortexErrorCodes::AssetNotFound);
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAssetHygieneDiffAssetTest,
	"Cortex.Core.AssetHygiene.DiffAsset",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexAssetHygieneDiffAssetTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAssetHygieneTest;
	if (!TestNotNull(TEXT("Editor available"), GEditor))
	{
		return false;
	}

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexCoreAssetHygieneTest_%s"), *Suffix);
	ON_SCOPE_EXIT
	{
		CleanupDirectory(Dir);
	};

	const FString APkg = Dir + TEXT("/DA_A");
	const FString BPkg = Dir + TEXT("/DA_B");
	const FString APath = AssetObjectPath(APkg, TEXT("DA_A"));
	const FString BPath = AssetObjectPath(BPkg, TEXT("DA_B"));
	UCortexAssetHygieneTestAsset* A = CreateSavedAsset<UCortexAssetHygieneTestAsset>(APkg, TEXT("DA_A"), [](UCortexAssetHygieneTestAsset* Asset)
	{
		Asset->Title = TEXT("Alpha");
		Asset->Number = 1;
		Asset->Nested.Number = 10;
		Asset->Nested.Text = TEXT("same");
		Asset->Numbers = { 1, 2 };
		Asset->Fixed[0] = 1;
		Asset->Fixed[1] = 2;
		Asset->Fixed[2] = 3;
		Asset->BigNumber = 9007199254740992LL;
		Asset->IntSet = { 1, 2, 3 };
		Asset->DoubleSet = { 1.0000001, 2.0 };
		Asset->NameMap.Add(TEXT("K"), 1);
	});
	UCortexAssetHygieneTestAsset* B = CreateSavedAsset<UCortexAssetHygieneTestAsset>(BPkg, TEXT("DA_B"), [](UCortexAssetHygieneTestAsset* Asset)
	{
		Asset->Title = TEXT("alpha");
		Asset->Number = 2;
		Asset->Nested.Number = 20;
		Asset->Nested.Text = TEXT("same");
		Asset->Numbers = { 1, 3, 4 };
		Asset->Fixed[0] = 1;
		Asset->Fixed[1] = 2;
		Asset->Fixed[2] = 7;
		Asset->BigNumber = 9007199254740993LL;
		Asset->IntSet = { 3, 2, 1 };
		Asset->DoubleSet = { 2.0, 1.0000001 };
		Asset->NameMap.Add(TEXT("K"), 1);
	});
	if (!TestTrue(TEXT("diff fixtures saved"), A != nullptr && B != nullptr))
	{
		return false;
	}

	// Fixed-array members inside map-element structs are compared, not only index zero.
	{
		const FString MapAPkg = Dir + TEXT("/DA_MapA");
		const FString MapBPkg = Dir + TEXT("/DA_MapB");
		const FString MapAPath = AssetObjectPath(MapAPkg, TEXT("DA_MapA"));
		const FString MapBPath = AssetObjectPath(MapBPkg, TEXT("DA_MapB"));
		CreateSavedAsset<UCortexAssetHygieneTestAsset>(MapAPkg, TEXT("DA_MapA"), [](UCortexAssetHygieneTestAsset* Asset)
		{
			FCortexAssetHygieneTestNested Value;
			Value.FixedInline[0] = 1;
			Value.FixedInline[1] = 2;
			Asset->NestedMap.Add(TEXT("K"), Value);
		});
		CreateSavedAsset<UCortexAssetHygieneTestAsset>(MapBPkg, TEXT("DA_MapB"), [](UCortexAssetHygieneTestAsset* Asset)
		{
			FCortexAssetHygieneTestNested Value;
			Value.FixedInline[0] = 1;
			Value.FixedInline[1] = 3;
			Asset->NestedMap.Add(TEXT("K"), Value);
		});
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_a"), MapAPath);
		Params->SetStringField(TEXT("asset_b"), MapBPath);
		const FCortexCommandResult Result = RunCore(TEXT("diff_asset"), Params);
		if (TestTrue(TEXT("map struct fixed-array diff succeeds"), Result.bSuccess) && Result.Data.IsValid())
		{
			TestFalse(TEXT("map struct fixed-array differs"), Result.Data->GetBoolField(TEXT("same")));
			TestTrue(TEXT("NestedMap changed"), FindChange(Result.Data, TEXT("NestedMap"), TEXT("changed")).IsValid());
		}
	}

	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_a"), APath);
		Params->SetStringField(TEXT("asset_b"), BPath);
		const FCortexCommandResult Result = RunCore(TEXT("diff_asset"), Params);
		if (!TestTrue(TEXT("diff succeeds"), Result.bSuccess) || !TestTrue(TEXT("diff data"), Result.Data.IsValid()))
		{
			return false;
		}
		TestFalse(TEXT("diff same false"), Result.Data->GetBoolField(TEXT("same")));
		TestTrue(TEXT("class_match true"), Result.Data->GetBoolField(TEXT("class_match")));
		TestEqual(TEXT("mode structured"), Result.Data->GetStringField(TEXT("mode")), FString(TEXT("structured")));
		const TSharedPtr<FJsonObject> TitleChange = FindChange(Result.Data, TEXT("Title"), TEXT("changed"));
		if (TestTrue(TEXT("case-sensitive Title change"), TitleChange.IsValid()))
		{
			TestEqual(TEXT("Title old"), TitleChange->GetStringField(TEXT("old")), FString(TEXT("Alpha")));
			TestEqual(TEXT("Title new"), TitleChange->GetStringField(TEXT("new")), FString(TEXT("alpha")));
		}
		const TSharedPtr<FJsonObject> NumberChange = FindChange(Result.Data, TEXT("Number"), TEXT("changed"));
		if (TestTrue(TEXT("Number change"), NumberChange.IsValid()))
		{
			TestEqual(TEXT("Number old"), NumberChange->GetNumberField(TEXT("old")), 1.0);
			TestEqual(TEXT("Number new"), NumberChange->GetNumberField(TEXT("new")), 2.0);
		}
		const TSharedPtr<FJsonObject> NestedChange = FindChange(Result.Data, TEXT("Nested.Number"), TEXT("changed"));
		TestTrue(TEXT("nested path change"), NestedChange.IsValid());
		TestTrue(TEXT("nested equal member omitted"), !FindChange(Result.Data, TEXT("Nested.Text"), TEXT("changed")).IsValid());
		const TSharedPtr<FJsonObject> FixedChange = FindChange(Result.Data, TEXT("Fixed[2]"), TEXT("changed"));
		TestTrue(TEXT("fixed array index 2 change"), FixedChange.IsValid());
		const TSharedPtr<FJsonObject> BigChange = FindChange(Result.Data, TEXT("BigNumber"), TEXT("changed"));
		TestTrue(TEXT("int64 precision change"), BigChange.IsValid());
		const TSharedPtr<FJsonObject> ArrayChanged = FindChange(Result.Data, TEXT("Numbers[1]"), TEXT("changed"));
		TestTrue(TEXT("array index change"), ArrayChanged.IsValid());
		const TSharedPtr<FJsonObject> ArrayAdded = FindChange(Result.Data, TEXT("Numbers[2]"), TEXT("added"));
		TestTrue(TEXT("array added element"), ArrayAdded.IsValid());
		TestTrue(TEXT("unordered sets equal"), !FindChange(Result.Data, TEXT("IntSet"), TEXT("changed")).IsValid());
		TestTrue(TEXT("double set same values equal"), !FindChange(Result.Data, TEXT("DoubleSet"), TEXT("changed")).IsValid());
		TestTrue(TEXT("identical map omitted"), !FindChange(Result.Data, TEXT("NameMap"), TEXT("changed")).IsValid());
	}

	// Colliding export-text doubles still compare by value.
	{
		const FString CPkg = Dir + TEXT("/DA_C");
		const FString DPkg = Dir + TEXT("/DA_D");
		const FString CPath = AssetObjectPath(CPkg, TEXT("DA_C"));
		const FString DPath = AssetObjectPath(DPkg, TEXT("DA_D"));
		CreateSavedAsset<UCortexAssetHygieneTestAsset>(CPkg, TEXT("DA_C"), [](UCortexAssetHygieneTestAsset* Asset)
		{
			Asset->Title = TEXT("same");
			Asset->DoubleSet = { 1.0000001 };
		});
		CreateSavedAsset<UCortexAssetHygieneTestAsset>(DPkg, TEXT("DA_D"), [](UCortexAssetHygieneTestAsset* Asset)
		{
			Asset->Title = TEXT("same");
			Asset->DoubleSet = { 1.0000002 };
		});
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_a"), CPath);
		Params->SetStringField(TEXT("asset_b"), DPath);
		const FCortexCommandResult Result = RunCore(TEXT("diff_asset"), Params);
		if (TestTrue(TEXT("colliding double diff succeeds"), Result.bSuccess) && Result.Data.IsValid())
		{
			TestFalse(TEXT("colliding export-text doubles differ"), Result.Data->GetBoolField(TEXT("same")));
			TestTrue(TEXT("DoubleSet changed"), FindChange(Result.Data, TEXT("DoubleSet"), TEXT("changed")).IsValid());
		}
	}

	// Identical assets and self-diff are same:true with no changes; summary omits values.
	{
		const FString SPkg = Dir + TEXT("/DA_Same1");
		const FString TPkg = Dir + TEXT("/DA_Same2");
		const FString SPath = AssetObjectPath(SPkg, TEXT("DA_Same1"));
		const FString TPath = AssetObjectPath(TPkg, TEXT("DA_Same2"));
		auto ConfigureSame = [](UCortexAssetHygieneTestAsset* Asset)
		{
			Asset->Title = TEXT("Same");
			Asset->Number = 5;
			Asset->Nested.Number = 9;
			Asset->IntSet = { 1, 2 };
			Asset->DoubleSet = { 1.25, 2.5 };
			Asset->NameMap.Add(TEXT("A"), 1);
			Asset->NameMap.Add(TEXT("B"), 2);
		};
		CreateSavedAsset<UCortexAssetHygieneTestAsset>(SPkg, TEXT("DA_Same1"), ConfigureSame);
		CreateSavedAsset<UCortexAssetHygieneTestAsset>(TPkg, TEXT("DA_Same2"), ConfigureSame);

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_a"), SPath);
		Params->SetStringField(TEXT("asset_b"), TPath);
		const FCortexCommandResult Same = RunCore(TEXT("diff_asset"), Params);
		if (TestTrue(TEXT("identical diff succeeds"), Same.bSuccess) && Same.Data.IsValid())
		{
			TestTrue(TEXT("identical same true"), Same.Data->GetBoolField(TEXT("same")));
			const TArray<TSharedPtr<FJsonValue>>* Changes = nullptr;
			TestTrue(TEXT("identical no changes"), Same.Data->TryGetArrayField(TEXT("changes"), Changes) && Changes != nullptr && Changes->Num() == 0);
		}

		Params->SetStringField(TEXT("asset_b"), SPath);
		const FCortexCommandResult Self = RunCore(TEXT("diff_asset"), Params);
		if (TestTrue(TEXT("self diff succeeds"), Self.bSuccess) && Self.Data.IsValid())
		{
			TestTrue(TEXT("self same true"), Self.Data->GetBoolField(TEXT("same")));
		}

		Params->SetStringField(TEXT("asset_b"), BPath);
		Params->SetStringField(TEXT("detail"), TEXT("summary"));
		const FCortexCommandResult Summary = RunCore(TEXT("diff_asset"), Params);
		if (TestTrue(TEXT("summary diff succeeds"), Summary.bSuccess) && Summary.Data.IsValid())
		{
			const TSharedPtr<FJsonObject> TitleChange = FindChange(Summary.Data, TEXT("Title"), TEXT("changed"));
			if (TestTrue(TEXT("summary title change"), TitleChange.IsValid()))
			{
				TestFalse(TEXT("summary omits old"), TitleChange->HasField(TEXT("old")));
				TestFalse(TEXT("summary omits new"), TitleChange->HasField(TEXT("new")));
			}
		}
	}

	// DataTable rows diff.
	{
		const FString DTA = Dir + TEXT("/DT_A");
		const FString DTB = Dir + TEXT("/DT_B");
		const FString DTNameB = TEXT("DT_B");
		CreateSavedAsset<UDataTable>(DTA, TEXT("DT_A"), [](UDataTable* Table)
		{
			Table->RowStruct = FCortexAssetHygieneTestRow::StaticStruct();
			FCortexAssetHygieneTestRow Row;
			Row.Value = 1;
			Row.Label = TEXT("one");
			Table->AddRow(FName(TEXT("RowA")), Row);
		});
		CreateSavedAsset<UDataTable>(DTB, FName(*DTNameB), [](UDataTable* Table)
		{
			Table->RowStruct = FCortexAssetHygieneTestRow::StaticStruct();
			FCortexAssetHygieneTestRow RowA;
			RowA.Value = 2;
			RowA.Label = TEXT("one");
			Table->AddRow(FName(TEXT("RowA")), RowA);
			FCortexAssetHygieneTestRow RowB;
			RowB.Value = 5;
			RowB.Label = TEXT("two");
			Table->AddRow(FName(TEXT("RowB")), RowB);
		});
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_a"), AssetObjectPath(DTA, TEXT("DT_A")));
		Params->SetStringField(TEXT("asset_b"), AssetObjectPath(DTB, DTNameB));
		const FCortexCommandResult Result = RunCore(TEXT("diff_asset"), Params);
		if (TestTrue(TEXT("DataTable diff succeeds"), Result.bSuccess) && Result.Data.IsValid())
		{
			TestEqual(TEXT("datatable mode"), Result.Data->GetStringField(TEXT("mode")), FString(TEXT("datatable")));
			const TSharedPtr<FJsonObject> RowChange = FindChange(Result.Data, TEXT("Rows.RowA.Value"), TEXT("changed"));
			if (TestTrue(TEXT("row value change"), RowChange.IsValid()))
			{
				TestEqual(TEXT("row old"), RowChange->GetNumberField(TEXT("old")), 1.0);
				TestEqual(TEXT("row new"), RowChange->GetNumberField(TEXT("new")), 2.0);
			}
			TestTrue(TEXT("row added"), FindChange(Result.Data, TEXT("Rows.RowB"), TEXT("added")).IsValid());
		}
	}

	// Delegate leaf and class-mismatch export-text mode.
	{
		const FString FPkg = Dir + TEXT("/FB_A");
		const FString GPkg = Dir + TEXT("/FB_B");
		const FString FPath = AssetObjectPath(FPkg, TEXT("FB_A"));
		const FString GPath = AssetObjectPath(GPkg, TEXT("FB_B"));
		CreateSavedAsset<UCortexAssetHygieneFallbackAsset>(FPkg, TEXT("FB_A"), [](UCortexAssetHygieneFallbackAsset* Asset) { Asset->Title = TEXT("X"); });
		CreateSavedAsset<UCortexAssetHygieneFallbackAsset>(GPkg, TEXT("FB_B"), [](UCortexAssetHygieneFallbackAsset* Asset) { Asset->Title = TEXT("Y"); });
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_a"), FPath);
		Params->SetStringField(TEXT("asset_b"), GPath);
		const FCortexCommandResult DelegateDiff = RunCore(TEXT("diff_asset"), Params);
		if (TestTrue(TEXT("delegate asset diff succeeds"), DelegateDiff.bSuccess) && DelegateDiff.Data.IsValid())
		{
			TestFalse(TEXT("delegate asset differs"), DelegateDiff.Data->GetBoolField(TEXT("same")));
			TestTrue(TEXT("delegate asset titled changed"), FindChange(DelegateDiff.Data, TEXT("Title"), TEXT("changed")).IsValid());
		}

		Params->SetStringField(TEXT("asset_b"), AssetObjectPath(Dir + TEXT("/DT_A"), TEXT("DT_A")));
		const FCortexCommandResult ClassDiff = RunCore(TEXT("diff_asset"), Params);
		if (TestTrue(TEXT("class mismatch diff succeeds"), ClassDiff.bSuccess) && ClassDiff.Data.IsValid())
		{
			TestFalse(TEXT("class mismatch class_match false"), ClassDiff.Data->GetBoolField(TEXT("class_match")));
			TestFalse(TEXT("class mismatch same false"), ClassDiff.Data->GetBoolField(TEXT("same")));
			TestEqual(TEXT("export_text mode"), ClassDiff.Data->GetStringField(TEXT("mode")), FString(TEXT("export_text")));
		}
	}

	// Refusals.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_a"), APath);
		Params->SetStringField(TEXT("asset_b"), BPkg + TEXT(".Typo"));
		TestEqual(TEXT("typo diff refused"), RunCore(TEXT("diff_asset"), Params).ErrorCode, CortexErrorCodes::AssetNotFound);

		Params->SetStringField(TEXT("asset_b"), BPath);
		Params->SetStringField(TEXT("detail"), TEXT("bogus"));
		TestEqual(TEXT("bad detail refused"), RunCore(TEXT("diff_asset"), Params).ErrorCode, CortexErrorCodes::InvalidField);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAssetHygieneFixupRedirectorsTest,
	"Cortex.Core.AssetHygiene.FixupRedirectors",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexAssetHygieneFixupRedirectorsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAssetHygieneTest;
	if (!TestNotNull(TEXT("Editor available"), GEditor))
	{
		return false;
	}

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexCoreAssetHygieneTest_%s"), *Suffix);
	if (GEngine)
	{
		GEngine->Exec(nullptr, TEXT("log LogAssetRegistry Error"));
	}
	ON_SCOPE_EXIT
	{
		CleanupDirectory(Dir);
		FlushAssetHygieneRegistryEvents();
		if (GEngine)
		{
			GEngine->Exec(nullptr, TEXT("log LogAssetRegistry Warning"));
		}
	};

	// Unreferenced saved redirector + destination.
	const FString DestPkg = Dir + TEXT("/Dest");
	const FString DestPath = AssetObjectPath(DestPkg, TEXT("Dest"));
	UCortexAssetHygieneTestAsset* Dest = CreateSavedAsset<UCortexAssetHygieneTestAsset>(DestPkg, TEXT("Dest"));
	const FString OldPkg = Dir + TEXT("/Old");
	if (!TestTrue(TEXT("redirector fixtures saved"), Dest != nullptr && CreateSavedRedirector(OldPkg, Dest)))
	{
		return false;
	}
	const FString OldFile = FPackageName::LongPackageNameToFilename(OldPkg, FPackageName::GetAssetPackageExtension());

	// A resident (in-memory) redirector in a subfolder must be excluded by recursive:false.
	const FString SubDir = Dir + TEXT("/Sub");
	const FString ResidentPkg = SubDir + TEXT("/Resident");
	UObjectRedirector* Resident = CreateUnsavedAsset<UObjectRedirector>(ResidentPkg, TEXT("Resident"), [Dest](UObjectRedirector* Redirector)
	{
		Redirector->DestinationObject = Dest;
	});
	if (!TestNotNull(TEXT("resident redirector created"), Resident))
	{
		return false;
	}

	// Dry-run recursive:false sees only the top-level redirector and changes nothing.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("path"), Dir);
		Params->SetBoolField(TEXT("recursive"), false);
		Params->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult Dry = RunCore(TEXT("fixup_redirectors"), Params);
		if (!TestTrue(TEXT("dry_run recursive false succeeds"), Dry.bSuccess) || !TestTrue(TEXT("dry_run data"), Dry.Data.IsValid()))
		{
			return false;
		}
		TestTrue(TEXT("dry_run echoed"), Dry.Data->GetBoolField(TEXT("dry_run")));
		TestEqual(TEXT("dry_run found top-level only"), static_cast<int32>(Dry.Data->GetNumberField(TEXT("redirectors_found"))), 1);
		TestEqual(TEXT("dry_run fixed count zero"), static_cast<int32>(Dry.Data->GetNumberField(TEXT("redirectors_fixed"))), 0);
		TestEqual(TEXT("dry_run unreferenced"), static_cast<int32>(Dry.Data->GetNumberField(TEXT("unreferenced_redirectors"))), 1);
		TestEqual(TEXT("dry_run referenced"), static_cast<int32>(Dry.Data->GetNumberField(TEXT("referenced_redirectors"))), 0);
		TestTrue(TEXT("dry_run file remains"), IFileManager::Get().FileExists(*OldFile));
		TestFalse(TEXT("dry_run not dirty"), Dest->GetOutermost()->IsDirty());
	}

	// Recursive discovery includes the resident subfolder redirector.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("path"), Dir);
		Params->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult Dry = RunCore(TEXT("fixup_redirectors"), Params);
		if (TestTrue(TEXT("dry_run recursive succeeds"), Dry.bSuccess) && Dry.Data.IsValid())
		{
			TestEqual(TEXT("recursive dry_run found both"), static_cast<int32>(Dry.Data->GetNumberField(TEXT("redirectors_found"))), 2);
		}
	}

	// Saved referencer -> referenced dry-run preview + real refusal without mutation.
	{
		const FString RefPkg = Dir + TEXT("/Referencer");
		UCortexListRedirectorsTestReferencer* Referencer = CreateSavedAsset<UCortexListRedirectorsTestReferencer>(
			RefPkg, TEXT("Referencer"), [OldPkg](UCortexListRedirectorsTestReferencer* Asset)
			{
				Asset->Target = TSoftObjectPtr<UObject>(FSoftObjectPath(OldPkg + TEXT(".Old")));
			});
		if (!TestNotNull(TEXT("saved referencer created"), Referencer))
		{
			return false;
		}
		Registry().ScanPathsSynchronous({ Dir }, true);

		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("path"), Dir);
		Params->SetBoolField(TEXT("recursive"), false);
		Params->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult Dry = RunCore(TEXT("fixup_redirectors"), Params);
		if (TestTrue(TEXT("referenced dry_run succeeds"), Dry.bSuccess) && Dry.Data.IsValid())
		{
			TestEqual(TEXT("referenced count"), static_cast<int32>(Dry.Data->GetNumberField(TEXT("referenced_redirectors"))), 1);
			const TArray<TSharedPtr<FJsonValue>>* ReferencerPackages = nullptr;
			if (TestTrue(TEXT("referencer_packages present"), Dry.Data->TryGetArrayField(TEXT("referencer_packages"), ReferencerPackages) && ReferencerPackages != nullptr))
			{
				TestTrue(TEXT("saved referencer package reported"),
					ReferencerPackages->ContainsByPredicate([&RefPkg](const TSharedPtr<FJsonValue>& Value) { return Value->AsString() == RefPkg; }));
			}
		}

		TSharedPtr<FJsonObject> RealParams = MakeShared<FJsonObject>();
		RealParams->SetStringField(TEXT("path"), Dir);
		RealParams->SetBoolField(TEXT("recursive"), false);
		const FCortexCommandResult Refused = RunCore(TEXT("fixup_redirectors"), RealParams);
		TestFalse(TEXT("referenced real fixup refused"), Refused.bSuccess);
		TestEqual(TEXT("referenced refusal code"), Refused.ErrorCode, CortexErrorCodes::UnsupportedOperation);
		TestTrue(TEXT("referenced refusal leaves file"), IFileManager::Get().FileExists(*OldFile));
	}

	// Unsaved loaded soft referencer in an asset also counts as referenced.
	{
		const FString LiveRefPkg = Dir + TEXT("/LiveSoftRef");
		UCortexListRedirectorsTestReferencer* LiveRef = CreateUnsavedAsset<UCortexListRedirectorsTestReferencer>(
			LiveRefPkg, TEXT("LiveSoftRef"), [OldPkg](UCortexListRedirectorsTestReferencer* Asset)
			{
				Asset->Target = TSoftObjectPtr<UObject>(FSoftObjectPath(OldPkg + TEXT(".Old")));
			});
		if (!TestNotNull(TEXT("unsaved soft referencer created"), LiveRef))
		{
			return false;
		}
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("path"), Dir);
		Params->SetBoolField(TEXT("recursive"), false);
		Params->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult Dry = RunCore(TEXT("fixup_redirectors"), Params);
		if (TestTrue(TEXT("unsaved soft dry_run succeeds"), Dry.bSuccess) && Dry.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* ReferencerPackages = nullptr;
			if (TestTrue(TEXT("soft referencer packages"), Dry.Data->TryGetArrayField(TEXT("referencer_packages"), ReferencerPackages) && ReferencerPackages != nullptr))
			{
				TestTrue(TEXT("unsaved soft referencer package reported"),
					ReferencerPackages->ContainsByPredicate([&LiveRefPkg](const TSharedPtr<FJsonValue>& Value) { return Value->AsString() == LiveRefPkg; }));
			}
		}
		LiveRef->GetOutermost()->MarkAsGarbage();
	}

	// Unsaved DataTable row soft referencer is found via GetRowMap.
	{
		const FString RowTablePkg = Dir + TEXT("/DT_UnsavedRef");
		UDataTable* RowTable = CreateUnsavedAsset<UDataTable>(RowTablePkg, TEXT("DT_UnsavedRef"), [OldPkg](UDataTable* Table)
		{
			Table->RowStruct = FCortexAssetHygieneTestRow::StaticStruct();
			FCortexAssetHygieneTestRow Row;
			Row.Value = 1;
			Row.Label = TEXT("live");
			Row.AltRefs[1] = TSoftObjectPtr<UObject>(FSoftObjectPath(OldPkg + TEXT(".Old")));
			Table->AddRow(FName(TEXT("RowLive")), Row);
		});
		if (!TestNotNull(TEXT("unsaved DataTable row referencer created"), RowTable))
		{
			return false;
		}
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("path"), Dir);
		Params->SetBoolField(TEXT("recursive"), false);
		Params->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult Dry = RunCore(TEXT("fixup_redirectors"), Params);
		if (TestTrue(TEXT("unsaved row dry_run succeeds"), Dry.bSuccess) && Dry.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* ReferencerPackages = nullptr;
			if (TestTrue(TEXT("row referencer packages"), Dry.Data->TryGetArrayField(TEXT("referencer_packages"), ReferencerPackages) && ReferencerPackages != nullptr))
			{
				TestTrue(TEXT("unsaved DataTable row package reported"),
					ReferencerPackages->ContainsByPredicate([&RowTablePkg](const TSharedPtr<FJsonValue>& Value) { return Value->AsString() == RowTablePkg; }));
			}
		}
		RowTable->GetOutermost()->MarkAsGarbage();
	}

	// Unsaved CDO and owned-subobject soft referencers refuse real deletion before mutation.
	{
		const FString SubHostPkg = Dir + TEXT("/SubHost");
		UCortexAssetHygieneTestAsset* SubHost = CreateUnsavedAsset<UCortexAssetHygieneTestAsset>(
			SubHostPkg, TEXT("SubHost"), [](UCortexAssetHygieneTestAsset*) {});
		if (!TestNotNull(TEXT("subobject host created"), SubHost))
		{
			return false;
		}
		UCortexListRedirectorsTestReferencer* SubRef = NewObject<UCortexListRedirectorsTestReferencer>(
			SubHost, TEXT("SubRef"));
		SubRef->Target = TSoftObjectPtr<UObject>(FSoftObjectPath(OldPkg + TEXT(".Old")));

		const FString CdoPkg = Dir + TEXT("/CdoRef");
		UPackage* CdoPackage = CreatePackage(*CdoPkg);
		UCortexListRedirectorsTestReferencer* CdoRef = NewObject<UCortexListRedirectorsTestReferencer>(
			CdoPackage, TEXT("CdoRef"), RF_ClassDefaultObject);
		CdoRef->AltTargets[1] = TSoftObjectPtr<UObject>(FSoftObjectPath(OldPkg + TEXT(".Old")));

		TSharedPtr<FJsonObject> DryParams = MakeShared<FJsonObject>();
		DryParams->SetStringField(TEXT("path"), Dir);
		DryParams->SetBoolField(TEXT("recursive"), false);
		DryParams->SetBoolField(TEXT("dry_run"), true);
		const FCortexCommandResult Dry = RunCore(TEXT("fixup_redirectors"), DryParams);
		if (TestTrue(TEXT("CDO/subobject dry_run succeeds"), Dry.bSuccess) && Dry.Data.IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* ReferencerPackages = nullptr;
			if (TestTrue(TEXT("CDO/subobject referencer packages"), Dry.Data->TryGetArrayField(TEXT("referencer_packages"), ReferencerPackages) && ReferencerPackages != nullptr))
			{
				TestTrue(TEXT("subobject host package reported"), ReferencerPackages->ContainsByPredicate(
					[&SubHostPkg](const TSharedPtr<FJsonValue>& Value) { return Value->AsString() == SubHostPkg; }));
				TestTrue(TEXT("CDO package reported"), ReferencerPackages->ContainsByPredicate(
					[&CdoPkg](const TSharedPtr<FJsonValue>& Value) { return Value->AsString() == CdoPkg; }));
			}
		}

		TSharedPtr<FJsonObject> RealParams = MakeShared<FJsonObject>();
		RealParams->SetStringField(TEXT("path"), Dir);
		RealParams->SetBoolField(TEXT("recursive"), false);
		const FCortexCommandResult Refused = RunCore(TEXT("fixup_redirectors"), RealParams);
		TestFalse(TEXT("CDO/subobject real fixup refused"), Refused.bSuccess);
		TestEqual(TEXT("CDO/subobject refusal code"), Refused.ErrorCode, CortexErrorCodes::UnsupportedOperation);
		TestTrue(TEXT("CDO/subobject refusal leaves file"), IFileManager::Get().FileExists(*OldFile));
		SubHost->GetOutermost()->MarkAsGarbage();
		CdoPackage->MarkAsGarbage();
	}

	// /Engine path refusal (writable mount guard).
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("path"), TEXT("/Engine"));
		const FCortexCommandResult Result = RunCore(TEXT("fixup_redirectors"), Params);
		TestFalse(TEXT("/Engine refused"), Result.bSuccess);
		TestEqual(TEXT("/Engine code"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAssetHygieneFixupUnreferencedRealTest,
	"Cortex.Core.AssetHygiene.FixupRedirectorsUnreferencedReal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexAssetHygieneFixupUnreferencedRealTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAssetHygieneTest;
	if (!TestNotNull(TEXT("Editor available"), GEditor))
	{
		return false;
	}
	AddExpectedError(TEXT("package was marked as deleted in editor"), EAutomationExpectedErrorFlags::Contains, PLATFORM_WINDOWS ? 1 : -1);

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexCoreAssetHygieneTest_%s"), *Suffix);
	if (GEngine)
	{
		GEngine->Exec(nullptr, TEXT("log LogAssetRegistry Error"));
	}
	ON_SCOPE_EXIT
	{
		CleanupDirectory(Dir);
		FlushAssetHygieneRegistryEvents();
		if (GEngine)
		{
			GEngine->Exec(nullptr, TEXT("log LogAssetRegistry Warning"));
		}
	};

	const FString DestPkg = Dir + TEXT("/Dest");
	UCortexAssetHygieneTestAsset* Dest = CreateSavedAsset<UCortexAssetHygieneTestAsset>(DestPkg, TEXT("Dest"));
	const FString OldPkg = Dir + TEXT("/Old");
	if (!TestTrue(TEXT("redirector fixture saved"), Dest != nullptr && CreateSavedRedirector(OldPkg, Dest)))
	{
		return false;
	}
	const FString OldFile = FPackageName::LongPackageNameToFilename(OldPkg, FPackageName::GetAssetPackageExtension());

	// An editor delete veto must refuse before ForceDeleteObjects can open its CannotDelete dialog.
	{
		FDelegateHandle VetoHandle = FEditorDelegates::OnAssetsCanDelete.AddLambda(
			[](const TArray<UObject*>&, FCanDeleteAssetResult& Result)
			{
				Result.Set(false);
			});
		TSharedPtr<FJsonObject> VetoParams = MakeShared<FJsonObject>();
		VetoParams->SetStringField(TEXT("path"), Dir);
		VetoParams->SetBoolField(TEXT("recursive"), true);
		const FCortexCommandResult VetoResult = RunCore(TEXT("fixup_redirectors"), VetoParams);
		FEditorDelegates::OnAssetsCanDelete.Remove(VetoHandle);
		TestFalse(TEXT("vetoed real fixup refused"), VetoResult.bSuccess);
		TestEqual(TEXT("veto refusal code"), VetoResult.ErrorCode, CortexErrorCodes::UnsupportedOperation);
		TestTrue(TEXT("veto refusal leaves file"), IFileManager::Get().FileExists(*OldFile));
	}

	// A veto on an object added by AddExtraObjectsToDelete is also caught before ForceDeleteObjects.
	{
		UTextBuffer* ExtraObject = NewObject<UTextBuffer>(GetTransientPackage());
		FDelegateHandle ExtraHandle = FEditorDelegates::OnAddExtraObjectsToDelete.AddLambda(
			[ExtraObject](const TArray<UObject*>&, TSet<UObject*>& SecondaryObjects)
			{
				SecondaryObjects.Add(ExtraObject);
			});
		FDelegateHandle ExtraVetoHandle = FEditorDelegates::OnAssetsCanDelete.AddLambda(
			[ExtraObject](const TArray<UObject*>& Objects, FCanDeleteAssetResult& Result)
			{
				if (Objects.Contains(ExtraObject))
				{
					Result.Set(false);
				}
			});
		TSharedPtr<FJsonObject> ExtraVetoParams = MakeShared<FJsonObject>();
		ExtraVetoParams->SetStringField(TEXT("path"), Dir);
		ExtraVetoParams->SetBoolField(TEXT("recursive"), true);
		const FCortexCommandResult ExtraVetoResult = RunCore(TEXT("fixup_redirectors"), ExtraVetoParams);
		FEditorDelegates::OnAssetsCanDelete.Remove(ExtraVetoHandle);
		FEditorDelegates::OnAddExtraObjectsToDelete.Remove(ExtraHandle);
		ExtraObject->MarkAsGarbage();
		TestFalse(TEXT("extra-object vetoed fixup refused"), ExtraVetoResult.bSuccess);
		TestEqual(TEXT("extra-object veto code"), ExtraVetoResult.ErrorCode, CortexErrorCodes::UnsupportedOperation);
		TestTrue(TEXT("extra-object veto leaves file"), IFileManager::Get().FileExists(*OldFile));
	}

	// A read-only file added through AddExtraObjectsToDelete is also refused before ForceDeleteObjects.
	{
		const FString ExtraAssetPkg = Dir + TEXT("/ExtraDelete");
		UCortexAssetHygieneTestAsset* ExtraAsset = CreateSavedAsset<UCortexAssetHygieneTestAsset>(
			ExtraAssetPkg, TEXT("ExtraDelete"));
		if (!TestNotNull(TEXT("extra read-only asset created"), ExtraAsset))
		{
			return false;
		}
		const FString ExtraFile = FPackageName::LongPackageNameToFilename(
			ExtraAssetPkg, FPackageName::GetAssetPackageExtension());
		FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*ExtraFile, true);
		FDelegateHandle ExtraHandle = FEditorDelegates::OnAddExtraObjectsToDelete.AddLambda(
			[ExtraAsset](const TArray<UObject*>&, TSet<UObject*>& SecondaryObjects)
			{
				SecondaryObjects.Add(ExtraAsset);
			});
		TSharedPtr<FJsonObject> ExtraReadOnlyParams = MakeShared<FJsonObject>();
		ExtraReadOnlyParams->SetStringField(TEXT("path"), Dir);
		ExtraReadOnlyParams->SetBoolField(TEXT("recursive"), true);
		const FCortexCommandResult ExtraReadOnlyResult = RunCore(TEXT("fixup_redirectors"), ExtraReadOnlyParams);
		FEditorDelegates::OnAddExtraObjectsToDelete.Remove(ExtraHandle);
		FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*ExtraFile, false);
		TestFalse(TEXT("extra read-only fixup refused"), ExtraReadOnlyResult.bSuccess);
		TestEqual(TEXT("extra read-only code"), ExtraReadOnlyResult.ErrorCode, CortexErrorCodes::UnsupportedOperation);
		TestTrue(TEXT("extra read-only leaves file"), IFileManager::Get().FileExists(*ExtraFile));
	}

	// A read-only redirector file would make ForceDeleteObjects open a modal writability prompt.
	{
		FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*OldFile, true);
		TSharedPtr<FJsonObject> ReadOnlyParams = MakeShared<FJsonObject>();
		ReadOnlyParams->SetStringField(TEXT("path"), Dir);
		ReadOnlyParams->SetBoolField(TEXT("recursive"), true);
		const FCortexCommandResult ReadOnlyResult = RunCore(TEXT("fixup_redirectors"), ReadOnlyParams);
		FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*OldFile, false);
		TestFalse(TEXT("read-only real fixup refused"), ReadOnlyResult.bSuccess);
		TestEqual(TEXT("read-only refusal code"), ReadOnlyResult.ErrorCode, CortexErrorCodes::UnsupportedOperation);
		TestTrue(TEXT("read-only refusal leaves file"), IFileManager::Get().FileExists(*OldFile));
	}

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("path"), Dir);
	Params->SetBoolField(TEXT("recursive"), true);
	const FCortexCommandResult Result = RunCore(TEXT("fixup_redirectors"), Params);
	if (!TestTrue(TEXT("unreferenced real fixup succeeds"), Result.bSuccess) || !TestTrue(TEXT("real fixup data"), Result.Data.IsValid()))
	{
		return false;
	}
	TestFalse(TEXT("real fixup dry_run false"), Result.Data->GetBoolField(TEXT("dry_run")));
	TestEqual(TEXT("real fixed count"), static_cast<int32>(Result.Data->GetNumberField(TEXT("redirectors_fixed"))), 1);
	const TArray<TSharedPtr<FJsonValue>>* DeletedPackages = nullptr;
	if (TestTrue(TEXT("deleted_packages present"), Result.Data->TryGetArrayField(TEXT("deleted_packages"), DeletedPackages) && DeletedPackages != nullptr))
	{
		TestTrue(TEXT("deleted package listed"),
			DeletedPackages->ContainsByPredicate([&OldPkg](const TSharedPtr<FJsonValue>& Value) { return Value->AsString() == OldPkg; }));
	}
	TestFalse(TEXT("redirector file removed"), IFileManager::Get().FileExists(*OldFile));
	const TArray<TSharedPtr<FJsonValue>>* RetainedPackages = nullptr;
	if (TestTrue(TEXT("retained_packages present"), Result.Data->TryGetArrayField(TEXT("retained_packages"), RetainedPackages) && RetainedPackages != nullptr))
	{
		TestEqual(TEXT("no retained packages"), RetainedPackages->Num(), 0);
	}

	TSharedPtr<FJsonObject> DryParams = MakeShared<FJsonObject>();
	DryParams->SetStringField(TEXT("path"), Dir);
	DryParams->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult After = RunCore(TEXT("fixup_redirectors"), DryParams);
	if (TestTrue(TEXT("post-fix dry_run succeeds"), After.bSuccess) && After.Data.IsValid())
	{
		TestEqual(TEXT("no redirectors remain"), static_cast<int32>(After.Data->GetNumberField(TEXT("redirectors_found"))), 0);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAssetHygieneDeclarationsTest,
	"Cortex.Core.AssetHygiene.CommandDeclarations",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexAssetHygieneDeclarationsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAssetHygieneTest;

	auto MakeOperation = [](const TCHAR* Operation)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("operation"), Operation);
		return MakeShared<FJsonValueObject>(Entry);
	};
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	TArray<TSharedPtr<FJsonValue>> Operations;
	Operations.Add(MakeOperation(TEXT("core.validate_assets")));
	Operations.Add(MakeOperation(TEXT("core.get_asset_metadata")));
	Operations.Add(MakeOperation(TEXT("core.set_asset_metadata")));
	Operations.Add(MakeOperation(TEXT("core.diff_asset")));
	Operations.Add(MakeOperation(TEXT("core.fixup_redirectors")));
	Params->SetArrayField(TEXT("operations"), Operations);
	FCortexCoreModule& CoreModule = FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"));
	const FCortexCommandResult Result = CoreModule.GetCommandRouter().Execute(TEXT("core.get_operation_schema"), Params);
	if (!TestTrue(TEXT("operation schema batch succeeds"), Result.bSuccess) || !TestTrue(TEXT("schema data"), Result.Data.IsValid()))
	{
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* Results = nullptr;
	if (!TestTrue(TEXT("schema results present"), Result.Data->TryGetArrayField(TEXT("operations"), Results) && Results != nullptr && Results->Num() == 5))
	{
		return false;
	}
	auto HasParam = [](const TSharedPtr<FJsonObject>& Schema, const TCHAR* Name)
	{
		const TArray<TSharedPtr<FJsonValue>>* ParamsArray = nullptr;
		if (!Schema.IsValid() || !Schema->TryGetArrayField(TEXT("params"), ParamsArray) || ParamsArray == nullptr)
		{
			return false;
		}
		return ParamsArray->ContainsByPredicate([Name](const TSharedPtr<FJsonValue>& Value)
		{
			const TSharedPtr<FJsonObject> Param = Value->AsObject();
			return Param.IsValid() && Param->GetStringField(TEXT("name")) == Name;
		});
	};
	static const TCHAR* Expected[][8] = {
		{ TEXT("validate_assets"), TEXT("assets"), TEXT("path"), TEXT("recursive"), TEXT("fix"), TEXT("dry_run"), TEXT("limit"), TEXT("offset") },
		{ TEXT("get_asset_metadata"), TEXT("asset_path"), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr },
		{ TEXT("set_asset_metadata"), TEXT("asset_path"), TEXT("tags"), TEXT("dry_run"), nullptr, nullptr, nullptr, nullptr },
		{ TEXT("diff_asset"), TEXT("asset_a"), TEXT("asset_b"), TEXT("detail"), nullptr, nullptr, nullptr, nullptr },
		{ TEXT("fixup_redirectors"), TEXT("path"), TEXT("recursive"), TEXT("dry_run"), nullptr, nullptr, nullptr, nullptr },
	};
	for (const TSharedPtr<FJsonValue>& Value : *Results)
	{
		const TSharedPtr<FJsonObject> Schema = Value->AsObject();
		if (!TestTrue(TEXT("schema entry object"), Schema.IsValid()))
		{
			continue;
		}
		const FString Command = Schema->GetStringField(TEXT("command"));
		const TCHAR* const* Row = nullptr;
		for (const auto& Candidate : Expected)
		{
			if (Command == Candidate[0])
			{
				Row = Candidate;
				break;
			}
		}
		if (!TestNotNull(TEXT("known command schema"), Row))
		{
			continue;
		}
		for (int32 Index = 1; Index < 8 && Row[Index] != nullptr; ++Index)
		{
			TestTrue(FString::Printf(TEXT("%s declares %s"), *Command, Row[Index]), HasParam(Schema, Row[Index]));
		}
	}

	return true;
}
