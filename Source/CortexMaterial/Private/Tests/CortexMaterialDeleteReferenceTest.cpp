#include "Misc/AutomationTest.h"
#include "CortexEditorUtils.h"
#include "CortexMaterialCommandHandler.h"
#include "CortexTypes.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/PackageName.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace
{
	/** Saved material assets under one owned temp folder; removes whatever a test leaves behind. */
	struct FCortexMaterialDeleteFixture
	{
		const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMatDelete_%s"),
			*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8));
		FCortexMaterialCommandHandler Handler;
		TArray<FString> Packages;

		FString Package(const TCHAR* Name) const
		{
			return FString::Printf(TEXT("%s/%s"), *Dir, Name);
		}

		static FString Filename(const FString& PackageName)
		{
			return FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
		}

		bool Exists(const TCHAR* Name) const
		{
			return IFileManager::Get().FileExists(*Filename(Package(Name)));
		}

		static void Scan(const FString& PackageName)
		{
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"))
				.Get().ScanFilesSynchronous({Filename(PackageName)}, true);
		}

		bool Create(const TCHAR* Command, const TCHAR* Name, const TCHAR* ParentName = nullptr)
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), Dir);
			Params->SetStringField(TEXT("name"), Name);
			if (ParentName != nullptr)
			{
				Params->SetStringField(TEXT("parent_material"), Package(ParentName));
			}
			Packages.Add(Package(Name));
			const bool bCreated = Handler.Execute(Command, Params).bSuccess;
			Scan(Package(Name));
			return bCreated;
		}

		bool CreateMaterial(const TCHAR* Name)
		{
			return Create(TEXT("create_material"), Name);
		}

		bool CreateInstance(const TCHAR* Name, const TCHAR* ParentName)
		{
			return Create(TEXT("create_instance"), Name, ParentName);
		}

		FCortexCommandResult Delete(const TCHAR* Command, const FString& AssetPath, const bool bForce = false)
		{
			TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
			Params->SetStringField(TEXT("asset_path"), AssetPath);
			if (bForce)
			{
				Params->SetBoolField(TEXT("force"), true);
			}
			return Handler.Execute(Command, Params);
		}

		~FCortexMaterialDeleteFixture()
		{
			// Newest first: children are deleted before the parents they reference.
			for (int32 Index = Packages.Num() - 1; Index >= 0; --Index)
			{
				if (!IFileManager::Get().FileExists(*Filename(Packages[Index])))
				{
					continue;
				}
				if (UObject* Leftover = LoadObject<UObject>(nullptr, *Packages[Index]))
				{
					TArray<UObject*> Leftovers;
					Leftovers.Add(Leftover);
					FCortexEditorUtils::DeleteLoadedAssets(Leftovers);
				}
			}
			IFileManager::Get().DeleteDirectory(*FPackageName::LongPackageNameToFilename(Dir), false, true);
		}
	};

	bool ReportsReferencer(const FCortexCommandResult& Result, const FString& PackageName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Result.ErrorDetails.IsValid() || !Result.ErrorDetails->TryGetArrayField(TEXT("referencers"), Values))
		{
			return false;
		}
		return Values->ContainsByPredicate([&PackageName](const TSharedPtr<FJsonValue>& Value)
		{
			return Value->AsString() == PackageName;
		});
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialDeleteRefusesReferencedTest,
	"Cortex.Material.DeleteReferences.RefusesReferencedWithoutForce",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialDeleteRefusesReferencedTest::RunTest(const FString& Parameters)
{
	FCortexMaterialDeleteFixture Fixture;
	if (!TestTrue(TEXT("The material and its instance chain are created"),
		Fixture.CreateMaterial(TEXT("M_Parent"))
		&& Fixture.CreateInstance(TEXT("MI_Child"), TEXT("M_Parent"))
		&& Fixture.CreateInstance(TEXT("MI_Grandchild"), TEXT("MI_Child"))))
	{
		return false;
	}

	const FCortexCommandResult Material = Fixture.Delete(TEXT("delete_material"), Fixture.Package(TEXT("M_Parent")));
	TestEqual(TEXT("A material with an instance is refused"), Material.ErrorCode, CortexErrorCodes::HasReferences);
	TestTrue(TEXT("The instance is reported"), ReportsReferencer(Material, Fixture.Package(TEXT("MI_Child"))));
	TestTrue(TEXT("The refused material keeps its file"), Fixture.Exists(TEXT("M_Parent")));

	const FCortexCommandResult Instance = Fixture.Delete(TEXT("delete_instance"), Fixture.Package(TEXT("MI_Child")));
	TestEqual(TEXT("An instance with a child is refused"), Instance.ErrorCode, CortexErrorCodes::HasReferences);
	TestTrue(TEXT("The child is reported"), ReportsReferencer(Instance, Fixture.Package(TEXT("MI_Grandchild"))));
	TestTrue(TEXT("The refused instance keeps its file"), Fixture.Exists(TEXT("MI_Child")));

	// Deleting children first releases each parent.
	TestTrue(TEXT("The unreferenced child instance deletes"),
		Fixture.Delete(TEXT("delete_instance"), Fixture.Package(TEXT("MI_Grandchild"))).bSuccess);
	TestTrue(TEXT("The released instance deletes"),
		Fixture.Delete(TEXT("delete_instance"), Fixture.Package(TEXT("MI_Child"))).bSuccess);
	TestTrue(TEXT("The released material deletes"),
		Fixture.Delete(TEXT("delete_material"), Fixture.Package(TEXT("M_Parent"))).bSuccess);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialDeleteForceTest,
	"Cortex.Material.DeleteReferences.ForceDeletesReferenced",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialDeleteForceTest::RunTest(const FString& Parameters)
{
	FCortexMaterialDeleteFixture Fixture;
	if (!TestTrue(TEXT("The referenced material and instance are created"),
		Fixture.CreateMaterial(TEXT("M_Forced"))
		&& Fixture.CreateInstance(TEXT("MI_OfForced"), TEXT("M_Forced"))
		&& Fixture.CreateMaterial(TEXT("M_Base"))
		&& Fixture.CreateInstance(TEXT("MI_Forced"), TEXT("M_Base"))
		&& Fixture.CreateInstance(TEXT("MI_OfForcedInstance"), TEXT("MI_Forced"))))
	{
		return false;
	}

	TestTrue(TEXT("force deletes a referenced material"),
		Fixture.Delete(TEXT("delete_material"), Fixture.Package(TEXT("M_Forced")), true).bSuccess);
	TestFalse(TEXT("The forced material file is removed"), Fixture.Exists(TEXT("M_Forced")));

	TestTrue(TEXT("force deletes a referenced instance"),
		Fixture.Delete(TEXT("delete_instance"), Fixture.Package(TEXT("MI_Forced")), true).bSuccess);
	TestFalse(TEXT("The forced instance file is removed"), Fixture.Exists(TEXT("MI_Forced")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialDeleteRefusesRedirectedPathTest,
	"Cortex.Material.DeleteReferences.RefusesRedirectedPath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialDeleteRefusesRedirectedPathTest::RunTest(const FString& Parameters)
{
	FCortexMaterialDeleteFixture Fixture;
	if (!TestTrue(TEXT("The redirect destinations are created"),
		Fixture.CreateMaterial(TEXT("M_Dest")) && Fixture.CreateInstance(TEXT("MI_Dest"), TEXT("M_Dest"))))
	{
		return false;
	}

	// A rename leaves a saved redirector package at the old path; serialize the same shape here.
	auto SaveRedirector = [this, &Fixture](const TCHAR* Name, const TCHAR* DestinationName)
	{
		const FString OldPackage = Fixture.Package(Name);
		UPackage* const Package = CreatePackage(*OldPackage);
		UObjectRedirector* const Redirector = NewObject<UObjectRedirector>(Package, Name, RF_Public | RF_Standalone);
		Redirector->DestinationObject = LoadObject<UMaterialInterface>(nullptr, *Fixture.Package(DestinationName));
		Fixture.Packages.Add(OldPackage);

		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		return TestTrue(TEXT("The redirector package saves"),
			UPackage::SavePackage(Package, Redirector, *Fixture.Filename(OldPackage), SaveArgs));
	};
	if (!SaveRedirector(TEXT("M_Old"), TEXT("M_Dest")) || !SaveRedirector(TEXT("MI_Old"), TEXT("MI_Dest")))
	{
		return false;
	}

	const FString OldMaterial = Fixture.Package(TEXT("M_Old"));
	TestEqual(TEXT("delete_material refuses a redirector path"),
		Fixture.Delete(TEXT("delete_material"), OldMaterial + TEXT(".M_Old")).ErrorCode,
		CortexErrorCodes::InvalidField);
	const FString OldInstance = Fixture.Package(TEXT("MI_Old"));
	TestEqual(TEXT("delete_instance refuses a redirector path"),
		Fixture.Delete(TEXT("delete_instance"), OldInstance + TEXT(".MI_Old")).ErrorCode,
		CortexErrorCodes::InvalidField);
	TestTrue(TEXT("The destination material survives"), Fixture.Exists(TEXT("M_Dest")));
	TestTrue(TEXT("The destination instance survives"), Fixture.Exists(TEXT("MI_Dest")));

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialDeleteRefusesReadOnlyMountTest,
	"Cortex.Material.DeleteReferences.RefusesReadOnlyMount",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialDeleteRefusesReadOnlyMountTest::RunTest(const FString& Parameters)
{
	// A mounted root that is not a writable content root, so nothing of the engine's is at risk.
	const FString Root = FString::Printf(TEXT("/CortexReadOnlyMat%s"),
		*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8));
	const FString PhysicalDir = FPaths::ConvertRelativePathToFull(
		FPaths::ProjectSavedDir() / TEXT("CortexReadOnlyDeleteTests") / Root.RightChop(1));
	IFileManager::Get().MakeDirectory(*PhysicalDir, true);
	FPackageName::RegisterMountPoint(Root + TEXT("/"), PhysicalDir / TEXT(""));

	// Weak: a delete that is wrongly accepted frees the asset.
	TArray<TWeakObjectPtr<UObject>> Assets;
	ON_SCOPE_EXIT
	{
		// Newest first: the instance goes before its parent.
		for (int32 Index = Assets.Num() - 1; Index >= 0; --Index)
		{
			UObject* const Asset = Assets[Index].Get();
			if (Asset != nullptr && IFileManager::Get().FileExists(
				*FCortexMaterialDeleteFixture::Filename(Asset->GetOutermost()->GetName())))
			{
				FCortexEditorUtils::DeleteLoadedAssets({Asset});
			}
		}
		FPackageName::UnRegisterMountPoint(Root + TEXT("/"), PhysicalDir / TEXT(""));
		IFileManager::Get().DeleteDirectory(*PhysicalDir, false, true);
	};

	auto Save = [this, &Assets](UObject* Asset)
	{
		Assets.Add(Asset);
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		return TestTrue(TEXT("The read-only fixture saves"), UPackage::SavePackage(Asset->GetOutermost(), Asset,
			*FCortexMaterialDeleteFixture::Filename(Asset->GetOutermost()->GetName()), SaveArgs));
	};

	const FString MaterialPackage = Root + TEXT("/M_ReadOnly");
	UMaterial* const Material = NewObject<UMaterial>(
		CreatePackage(*MaterialPackage), TEXT("M_ReadOnly"), RF_Public | RF_Standalone);
	const FString InstancePackage = Root + TEXT("/MI_ReadOnly");
	UMaterialInstanceConstant* const Instance = NewObject<UMaterialInstanceConstant>(
		CreatePackage(*InstancePackage), TEXT("MI_ReadOnly"), RF_Public | RF_Standalone);
	if (!Save(Material) || !Save(Instance))
	{
		return false;
	}

	FCortexMaterialDeleteFixture Fixture;
	TestEqual(TEXT("delete_material refuses a read-only root"),
		Fixture.Delete(TEXT("delete_material"), MaterialPackage, true).ErrorCode,
		CortexErrorCodes::InvalidField);
	TestEqual(TEXT("delete_instance refuses a read-only root"),
		Fixture.Delete(TEXT("delete_instance"), InstancePackage, true).ErrorCode,
		CortexErrorCodes::InvalidField);
	TestTrue(TEXT("The material file survives"),
		IFileManager::Get().FileExists(*FCortexMaterialDeleteFixture::Filename(MaterialPackage)));
	TestTrue(TEXT("The instance file survives"),
		IFileManager::Get().FileExists(*FCortexMaterialDeleteFixture::Filename(InstancePackage)));

	return true;
}
