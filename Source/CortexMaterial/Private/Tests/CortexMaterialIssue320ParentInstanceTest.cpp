#include "Misc/AutomationTest.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CortexCommandRouter.h"
#include "CortexMaterialCommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialParameterCollection.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "PackageTools.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	void CleanupCreatedPackages(const TArray<FString>& AssetPaths)
	{
		TArray<UPackage*> LoadedPackages;
		TArray<FString> Filenames;
		for (const FString& AssetPath : AssetPaths)
		{
			const FString PkgName = FPackageName::ObjectPathToPackageName(AssetPath);
			Filenames.Add(FPackageName::LongPackageNameToFilename(PkgName, FPackageName::GetAssetPackageExtension()));
			if (UPackage* Pkg = FindPackage(nullptr, *PkgName))
			{
				TArray<UObject*> Objects;
#if UE_VERSION_OLDER_THAN(5, 8, 0)
				GetObjectsWithPackage(Pkg, Objects, false);
#else
				GetObjectsWithPackage(Pkg, Objects, EGetObjectsFlags::None);
#endif
				for (UObject* Obj : Objects)
				{
					if (Obj)
					{
						Obj->ClearFlags(RF_Public | RF_Standalone);
						Obj->MarkAsGarbage();
					}
				}
				Pkg->SetDirtyFlag(false);
				LoadedPackages.Add(Pkg);
			}
		}

		if (LoadedPackages.Num() > 0)
		{
			FText UnloadError;
			UPackageTools::UnloadPackages(LoadedPackages, UnloadError, true);
		}

		for (const FString& Filename : Filenames)
		{
			IFileManager::Get().Delete(*Filename, false, true);
		}

		if (Filenames.Num() > 0)
		{
			IAssetRegistry& Registry = FAssetRegistryModule::GetRegistry();
			Registry.ScanModifiedAssetFiles(Filenames);
			Registry.WaitForCompletion();
		}
	}

	FCortexCommandRouter MakeMaterialRouter()
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("material"), TEXT("Cortex Material"), TEXT("1.0.0"),
			MakeShared<FCortexMaterialCommandHandler>());
		return Router;
	}

	TSharedPtr<FJsonObject> MakeCreateMaterialParams(const FString& Dir, const FString& Name)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Dir);
		Params->SetStringField(TEXT("name"), Name);
		return Params;
	}

	TSharedPtr<FJsonObject> MakeCreateInstanceParams(
		const FString& Dir,
		const FString& Name,
		const FString& ParentPath,
		const TCHAR* ParentKey = TEXT("parent_material"))
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Dir);
		Params->SetStringField(TEXT("name"), Name);
		Params->SetStringField(ParentKey, ParentPath);
		return Params;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialIssue320CreateFromMaterialInstanceTest,
	"Cortex.Material.Issue320.ParentInstance.CreateFromMaterialInstance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialIssue320CreateFromMaterialInstanceTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_320Create_%s"), *Suffix);
	const FString BaseName = FString::Printf(TEXT("M_Base_%s"), *Suffix);
	const FString ParentInstName = FString::Printf(TEXT("MI_Parent_%s"), *Suffix);
	const FString ChildInstName = FString::Printf(TEXT("MI_Child_%s"), *Suffix);
	const FString GrandChildInstName = FString::Printf(TEXT("MI_GrandChild_%s"), *Suffix);

	const FString BasePath = FString::Printf(TEXT("%s/%s"), *Dir, *BaseName);
	const FString ParentInstPath = FString::Printf(TEXT("%s/%s"), *Dir, *ParentInstName);
	const FString ChildInstPath = FString::Printf(TEXT("%s/%s"), *Dir, *ChildInstName);
	const FString GrandChildInstPath = FString::Printf(TEXT("%s/%s"), *Dir, *GrandChildInstName);

	FCortexCommandRouter Router = MakeMaterialRouter();

	TestTrue(TEXT("create_material should succeed"),
		Router.Execute(TEXT("material.create_material"), MakeCreateMaterialParams(Dir, BaseName)).bSuccess);
	TestTrue(TEXT("create_instance for MI_Parent should succeed"),
		Router.Execute(TEXT("material.create_instance"), MakeCreateInstanceParams(Dir, ParentInstName, BasePath)).bSuccess);

	// Creating a child instance whose parent is itself a MaterialInstanceConstant must succeed.
	const FCortexCommandResult ChildResult = Router.Execute(
		TEXT("material.create_instance"),
		MakeCreateInstanceParams(Dir, ChildInstName, ParentInstPath));
	TestTrue(
		*FString::Printf(TEXT("create_instance with MI parent should succeed: %s"), *ChildResult.ErrorMessage),
		ChildResult.bSuccess);

	if (ChildResult.Data.IsValid())
	{
		FString ReturnedPath;
		ChildResult.Data->TryGetStringField(TEXT("asset_path"), ReturnedPath);
		TestEqual(TEXT("child asset_path should match"), ReturnedPath, ChildInstPath);

		FString ReturnedParent;
		ChildResult.Data->TryGetStringField(TEXT("parent_material"), ReturnedParent);
		TestEqual(TEXT("child parent_material should match MI_Parent"), ReturnedParent, ParentInstPath);
	}

	// Verify the "parent" alias also accepts a MaterialInstanceConstant (multi-level MI -> MI -> MI).
	const FCortexCommandResult GrandChildResult = Router.Execute(
		TEXT("material.create_instance"),
		MakeCreateInstanceParams(Dir, GrandChildInstName, ChildInstPath, TEXT("parent")));
	TestTrue(
		*FString::Printf(TEXT("create_instance via parent alias with MI parent should succeed: %s"), *GrandChildResult.ErrorMessage),
		GrandChildResult.bSuccess);

	UMaterialInstanceConstant* ParentInst = LoadObject<UMaterialInstanceConstant>(nullptr, *ParentInstPath);
	UMaterialInstanceConstant* ChildInst = LoadObject<UMaterialInstanceConstant>(nullptr, *ChildInstPath);
	UMaterialInstanceConstant* GrandChildInst = LoadObject<UMaterialInstanceConstant>(nullptr, *GrandChildInstPath);
	if (TestNotNull(TEXT("MI_Parent loaded"), ParentInst)
		&& TestNotNull(TEXT("MI_Child loaded"), ChildInst)
		&& TestNotNull(TEXT("MI_GrandChild loaded"), GrandChildInst))
	{
		TestEqual(TEXT("MI_Child->Parent should be MI_Parent"), ChildInst->Parent.Get(), Cast<UMaterialInterface>(ParentInst));
		TestEqual(TEXT("MI_GrandChild->Parent should be MI_Child"), GrandChildInst->Parent.Get(), Cast<UMaterialInterface>(ChildInst));
	}

	// get_instance should report MI_Parent as parent_material.
	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), ChildInstPath);
	const FCortexCommandResult GetResult = Router.Execute(TEXT("material.get_instance"), GetParams);
	TestTrue(TEXT("get_instance on MI_Child should succeed"), GetResult.bSuccess);
	if (GetResult.Data.IsValid())
	{
		FString GetParentPath;
		GetResult.Data->TryGetStringField(TEXT("parent_material"), GetParentPath);
		TestTrue(TEXT("get_instance parent_material should reference MI_Parent"), GetParentPath.StartsWith(ParentInstPath));
	}

	// Scan saved packages so AssetRegistry has package dependency edges synchronously in headless tests.
	TArray<FString> SavedFiles;
	for (const FString& Path : {ParentInstPath, ChildInstPath, GrandChildInstPath})
	{
		SavedFiles.Add(FPackageName::LongPackageNameToFilename(Path, FPackageName::GetAssetPackageExtension()));
	}
	IAssetRegistry::GetChecked().ScanFilesSynchronous(SavedFiles, true);

	// list_instances filtered by parent_material=MI_Parent should find MI_Child.
	TSharedPtr<FJsonObject> ListParams = MakeShared<FJsonObject>();
	ListParams->SetStringField(TEXT("path"), Dir);
	ListParams->SetStringField(TEXT("parent_material"), ParentInstPath);
	const FCortexCommandResult ListResult = Router.Execute(TEXT("material.list_instances"), ListParams);
	TestTrue(TEXT("list_instances filtered by MI_Parent should succeed"), ListResult.bSuccess);
	if (ListResult.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Instances = nullptr;
		if (TestTrue(TEXT("list_instances should return instances array"),
			ListResult.Data->TryGetArrayField(TEXT("instances"), Instances)) && Instances)
		{
			TestEqual(TEXT("Exactly MI_Child should directly reference MI_Parent"), Instances->Num(), 1);
			if (Instances->Num() == 1)
			{
				const TSharedPtr<FJsonObject>* Entry = nullptr;
				if ((*Instances)[0]->TryGetObject(Entry) && Entry && (*Entry).IsValid())
				{
					FString FoundName;
					(*Entry)->TryGetStringField(TEXT("name"), FoundName);
					TestEqual(TEXT("Filtered instance should be MI_Child"), FoundName, ChildInstName);
				}
			}
		}
	}

	CleanupCreatedPackages({GrandChildInstPath, ChildInstPath, ParentInstPath, BasePath});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialIssue320InheritedParametersTest,
	"Cortex.Material.Issue320.ParentInstance.InheritedParameters",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialIssue320InheritedParametersTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_320Params_%s"), *Suffix);
	const FString BaseName = FString::Printf(TEXT("M_BaseParams_%s"), *Suffix);
	const FString ParentInstName = FString::Printf(TEXT("MI_ParentParams_%s"), *Suffix);
	const FString ChildInstName = FString::Printf(TEXT("MI_ChildParams_%s"), *Suffix);

	const FString BasePath = FString::Printf(TEXT("%s/%s"), *Dir, *BaseName);
	const FString ParentInstPath = FString::Printf(TEXT("%s/%s"), *Dir, *ParentInstName);
	const FString ChildInstPath = FString::Printf(TEXT("%s/%s"), *Dir, *ChildInstName);

	FCortexCommandRouter Router = MakeMaterialRouter();

	TestTrue(TEXT("create_material should succeed"),
		Router.Execute(TEXT("material.create_material"), MakeCreateMaterialParams(Dir, BaseName)).bSuccess);

	auto AddParamNode = [&](const TCHAR* ExprClass, const TCHAR* ParamName, const TCHAR* MaterialInput, TFunction<void(const FString&)> Configure)
	{
		TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
		AddParams->SetStringField(TEXT("asset_path"), BasePath);
		AddParams->SetStringField(TEXT("expression_class"), ExprClass);
		const FCortexCommandResult AddResult = Router.Execute(TEXT("material.add_node"), AddParams);
		if (!TestTrue(FString::Printf(TEXT("add_node %s should succeed"), ParamName), AddResult.bSuccess) || !AddResult.Data.IsValid())
		{
			return;
		}
		FString NodeId;
		AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId);

		TSharedPtr<FJsonObject> NameParams = MakeShared<FJsonObject>();
		NameParams->SetStringField(TEXT("asset_path"), BasePath);
		NameParams->SetStringField(TEXT("node_id"), NodeId);
		NameParams->SetStringField(TEXT("property_name"), TEXT("ParameterName"));
		NameParams->SetStringField(TEXT("value"), ParamName);
		TestTrue(FString::Printf(TEXT("set ParameterName %s"), ParamName),
			Router.Execute(TEXT("material.set_node_property"), NameParams).bSuccess);

		if (Configure)
		{
			Configure(NodeId);
		}

		TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
		ConnectParams->SetStringField(TEXT("asset_path"), BasePath);
		ConnectParams->SetStringField(TEXT("source_node"), NodeId);
		ConnectParams->SetNumberField(TEXT("source_output"), 0);
		ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
		ConnectParams->SetStringField(TEXT("target_input"), MaterialInput);
		TestTrue(FString::Printf(TEXT("connect %s -> %s"), ParamName, MaterialInput),
			Router.Execute(TEXT("material.connect"), ConnectParams).bSuccess);
	};

	AddParamNode(TEXT("MaterialExpressionScalarParameter"), TEXT("Roughness"), TEXT("Roughness"), [&](const FString& NodeId)
	{
		TSharedPtr<FJsonObject> ValParams = MakeShared<FJsonObject>();
		ValParams->SetStringField(TEXT("asset_path"), BasePath);
		ValParams->SetStringField(TEXT("node_id"), NodeId);
		ValParams->SetStringField(TEXT("property_name"), TEXT("DefaultValue"));
		ValParams->SetNumberField(TEXT("value"), 0.2);
		TestTrue(TEXT("set Roughness DefaultValue"),
			Router.Execute(TEXT("material.set_node_property"), ValParams).bSuccess);
	});

	AddParamNode(TEXT("MaterialExpressionScalarParameter"), TEXT("Metallic"), TEXT("Metallic"), [&](const FString& NodeId)
	{
		TSharedPtr<FJsonObject> ValParams = MakeShared<FJsonObject>();
		ValParams->SetStringField(TEXT("asset_path"), BasePath);
		ValParams->SetStringField(TEXT("node_id"), NodeId);
		ValParams->SetStringField(TEXT("property_name"), TEXT("DefaultValue"));
		ValParams->SetNumberField(TEXT("value"), 0.1);
		TestTrue(TEXT("set Metallic DefaultValue"),
			Router.Execute(TEXT("material.set_node_property"), ValParams).bSuccess);
	});

	AddParamNode(TEXT("MaterialExpressionVectorParameter"), TEXT("TintColor"), TEXT("BaseColor"), nullptr);

	// Create MI_Parent from M_Base and override Roughness = 0.5.
	TestTrue(TEXT("create_instance MI_Parent should succeed"),
		Router.Execute(TEXT("material.create_instance"), MakeCreateInstanceParams(Dir, ParentInstName, BasePath)).bSuccess);
	{
		TSharedPtr<FJsonObject> SetParentParam = MakeShared<FJsonObject>();
		SetParentParam->SetStringField(TEXT("asset_path"), ParentInstPath);
		SetParentParam->SetStringField(TEXT("parameter_name"), TEXT("Roughness"));
		SetParentParam->SetNumberField(TEXT("value"), 0.5);
		TestTrue(TEXT("set Roughness on MI_Parent should succeed"),
			Router.Execute(TEXT("material.set_parameter"), SetParentParam).bSuccess);
	}

	// Create MI_Child from MI_Parent.
	const FCortexCommandResult CreateChildResult = Router.Execute(
		TEXT("material.create_instance"),
		MakeCreateInstanceParams(Dir, ChildInstName, ParentInstPath));
	if (!TestTrue(
		*FString::Printf(TEXT("create_instance MI_Child from MI_Parent should succeed: %s"), *CreateChildResult.ErrorMessage),
		CreateChildResult.bSuccess))
	{
		CleanupCreatedPackages({ChildInstPath, ParentInstPath, BasePath});
		return true;
	}

	// set_parameter with parameter_type omitted must auto-detect from MI_Parent's inherited parameter set:
	// 1) Roughness (overridden on MI_Parent)
	{
		TSharedPtr<FJsonObject> SetChildScalar = MakeShared<FJsonObject>();
		SetChildScalar->SetStringField(TEXT("asset_path"), ChildInstPath);
		SetChildScalar->SetStringField(TEXT("parameter_name"), TEXT("Roughness"));
		SetChildScalar->SetNumberField(TEXT("value"), 0.9);
		const FCortexCommandResult SetRes = Router.Execute(TEXT("material.set_parameter"), SetChildScalar);
		TestTrue(TEXT("set_parameter Roughness (type auto-detected from MI_Parent) should succeed"), SetRes.bSuccess);
	}
	// 2) TintColor (defined on M_Base, not overridden on MI_Parent)
	{
		TSharedPtr<FJsonObject> SetChildVec = MakeShared<FJsonObject>();
		SetChildVec->SetStringField(TEXT("asset_path"), ChildInstPath);
		SetChildVec->SetStringField(TEXT("parameter_name"), TEXT("TintColor"));
		TArray<TSharedPtr<FJsonValue>> ColorArr;
		ColorArr.Add(MakeShared<FJsonValueNumber>(0.0));
		ColorArr.Add(MakeShared<FJsonValueNumber>(1.0));
		ColorArr.Add(MakeShared<FJsonValueNumber>(0.0));
		ColorArr.Add(MakeShared<FJsonValueNumber>(1.0));
		SetChildVec->SetArrayField(TEXT("value"), ColorArr);
		const FCortexCommandResult SetRes = Router.Execute(TEXT("material.set_parameter"), SetChildVec);
		TestTrue(TEXT("set_parameter TintColor (type auto-detected through MI_Parent -> M_Base) should succeed"), SetRes.bSuccess);
	}

	// get_parameter should return MI_Child's override (0.9) and M_Base's un-overridden Metallic (0.1).
	{
		TSharedPtr<FJsonObject> GetRough = MakeShared<FJsonObject>();
		GetRough->SetStringField(TEXT("asset_path"), ChildInstPath);
		GetRough->SetStringField(TEXT("parameter_name"), TEXT("Roughness"));
		const FCortexCommandResult Res = Router.Execute(TEXT("material.get_parameter"), GetRough);
		TestTrue(TEXT("get_parameter Roughness on MI_Child should succeed"), Res.bSuccess);
		if (Res.Data.IsValid())
		{
			double Val = 0.0;
			Res.Data->TryGetNumberField(TEXT("value"), Val);
			TestEqual(TEXT("Roughness on MI_Child should be 0.9"), static_cast<float>(Val), 0.9f);
		}

		TSharedPtr<FJsonObject> GetMetal = MakeShared<FJsonObject>();
		GetMetal->SetStringField(TEXT("asset_path"), ChildInstPath);
		GetMetal->SetStringField(TEXT("parameter_name"), TEXT("Metallic"));
		const FCortexCommandResult MetalRes = Router.Execute(TEXT("material.get_parameter"), GetMetal);
		TestTrue(TEXT("get_parameter Metallic on MI_Child should succeed"), MetalRes.bSuccess);
		if (MetalRes.Data.IsValid())
		{
			double Val = 0.0;
			MetalRes.Data->TryGetNumberField(TEXT("value"), Val);
			TestEqual(TEXT("Metallic on MI_Child should inherit 0.1"), static_cast<float>(Val), 0.1f);
		}
	}

	// reset_parameter on MI_Child for Roughness should revert to MI_Parent's override (0.5), not M_Base's 0.2.
	{
		TSharedPtr<FJsonObject> ResetParams = MakeShared<FJsonObject>();
		ResetParams->SetStringField(TEXT("asset_path"), ChildInstPath);
		ResetParams->SetStringField(TEXT("parameter_name"), TEXT("Roughness"));
		TestTrue(TEXT("reset_parameter Roughness on MI_Child should succeed"),
			Router.Execute(TEXT("material.reset_parameter"), ResetParams).bSuccess);

		TSharedPtr<FJsonObject> GetRough = MakeShared<FJsonObject>();
		GetRough->SetStringField(TEXT("asset_path"), ChildInstPath);
		GetRough->SetStringField(TEXT("parameter_name"), TEXT("Roughness"));
		const FCortexCommandResult Res = Router.Execute(TEXT("material.get_parameter"), GetRough);
		TestTrue(TEXT("get_parameter Roughness after reset should succeed"), Res.bSuccess);
		if (Res.Data.IsValid())
		{
			double Val = 0.0;
			Res.Data->TryGetNumberField(TEXT("value"), Val);
			TestEqual(TEXT("Roughness on MI_Child after reset should revert to MI_Parent (0.5)"), static_cast<float>(Val), 0.5f);
		}
	}

	// list_parameters on MI_Child should see MI_Parent's 0.5 as default_value for Roughness.
	{
		TSharedPtr<FJsonObject> ListParams = MakeShared<FJsonObject>();
		ListParams->SetStringField(TEXT("asset_path"), ChildInstPath);
		const FCortexCommandResult ListRes = Router.Execute(TEXT("material.list_parameters"), ListParams);
		TestTrue(TEXT("list_parameters on MI_Child should succeed"), ListRes.bSuccess);
		const TSharedPtr<FJsonObject>* ParamsObj = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* ScalarArr = nullptr;
		if (ListRes.Data.IsValid()
			&& ListRes.Data->TryGetObjectField(TEXT("parameters"), ParamsObj)
			&& ParamsObj && (*ParamsObj).IsValid()
			&& (*ParamsObj)->TryGetArrayField(TEXT("scalar"), ScalarArr)
			&& ScalarArr)
		{
			bool bFoundRoughness = false;
			for (const TSharedPtr<FJsonValue>& Item : *ScalarArr)
			{
				const TSharedPtr<FJsonObject>* Obj = nullptr;
				if (!Item->TryGetObject(Obj) || !Obj || !(*Obj).IsValid())
				{
					continue;
				}
				FString ParamName;
				if ((*Obj)->TryGetStringField(TEXT("name"), ParamName) && ParamName == TEXT("Roughness"))
				{
					bFoundRoughness = true;
					double DefaultVal = 0.0;
					(*Obj)->TryGetNumberField(TEXT("default_value"), DefaultVal);
					TestEqual(TEXT("MI_Child list_parameters default_value for Roughness should reflect MI_Parent (0.5)"),
						static_cast<float>(DefaultVal), 0.5f);
				}
			}
			TestTrue(TEXT("Roughness should be listed in MI_Child parameters"), bFoundRoughness);
		}
	}

	CleanupCreatedPackages({ChildInstPath, ParentInstPath, BasePath});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialIssue320InvalidParentTypeTest,
	"Cortex.Material.Issue320.ParentInstance.InvalidParentType",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialIssue320InvalidParentTypeTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_320Invalid_%s"), *Suffix);
	const FString MpcName = FString::Printf(TEXT("MPC_NotAMaterial_%s"), *Suffix);
	const FString MpcPath = FString::Printf(TEXT("%s/%s"), *Dir, *MpcName);
	const FString InstName = FString::Printf(TEXT("MI_InvalidParent_%s"), *Suffix);

	FCortexCommandRouter Router = MakeMaterialRouter();

	// Create a non-material asset (UMaterialParameterCollection) on disk.
	TSharedPtr<FJsonObject> CreateMpc = MakeShared<FJsonObject>();
	CreateMpc->SetStringField(TEXT("asset_path"), Dir);
	CreateMpc->SetStringField(TEXT("name"), MpcName);
	TestTrue(TEXT("create_collection should succeed"),
		Router.Execute(TEXT("material.create_collection"), CreateMpc).bSuccess);

	// Using an existing non-material asset as parent must report INVALID_FIELD, not MATERIAL_NOT_FOUND.
	const FCortexCommandResult NonMatResult = Router.Execute(
		TEXT("material.create_instance"),
		MakeCreateInstanceParams(Dir, InstName, MpcPath));
	TestFalse(TEXT("create_instance with MPC parent should fail"), NonMatResult.bSuccess);
	TestEqual(TEXT("Non-material existing asset should fail with INVALID_FIELD, not MATERIAL_NOT_FOUND"),
		NonMatResult.ErrorCode, CortexErrorCodes::InvalidField);

	// Using a transient UMaterialInstanceDynamic as parent must also fail with INVALID_FIELD, not MATERIAL_NOT_FOUND.
	const FString DmiPkgName = FString::Printf(TEXT("%s/MID_Transient_%s"), *Dir, *Suffix);
	UPackage* DmiPkg = CreatePackage(*DmiPkgName);
	UMaterialInstanceDynamic* TransientDmi = UMaterialInstanceDynamic::Create(nullptr, DmiPkg);
	TransientDmi->Rename(*FString::Printf(TEXT("MID_Transient_%s"), *Suffix), DmiPkg, REN_DontCreateRedirectors);
	const FCortexCommandResult DmiResult = Router.Execute(
		TEXT("material.create_instance"),
		MakeCreateInstanceParams(Dir, FString::Printf(TEXT("MI_FromDMI_%s"), *Suffix), TransientDmi->GetPathName()));
	TestFalse(TEXT("create_instance with UMaterialInstanceDynamic parent should fail"), DmiResult.bSuccess);
	TestEqual(TEXT("UMaterialInstanceDynamic parent should fail with INVALID_FIELD"),
		DmiResult.ErrorCode, CortexErrorCodes::InvalidField);

	// A genuinely non-existent parent path must still report MATERIAL_NOT_FOUND.
	const FCortexCommandResult MissingResult = Router.Execute(
		TEXT("material.create_instance"),
		MakeCreateInstanceParams(Dir, InstName, TEXT("/Game/Temp/DoesNotExist_320/M_Missing")));
	TestFalse(TEXT("create_instance with missing parent should fail"), MissingResult.bSuccess);
	TestEqual(TEXT("Missing parent should fail with MATERIAL_NOT_FOUND"),
		MissingResult.ErrorCode, CortexErrorCodes::MaterialNotFound);

	TransientDmi->MarkAsGarbage();
	DmiPkg->SetDirtyFlag(false);
	DmiPkg->MarkAsGarbage();
	CleanupCreatedPackages({MpcPath});
	return true;
}
