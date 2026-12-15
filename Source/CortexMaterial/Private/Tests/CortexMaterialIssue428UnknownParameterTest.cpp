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
#include "Misc/EngineVersionComparison.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "PackageTools.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	void CleanupIssue428Packages(const TArray<FString>& AssetPaths)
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

	FCortexCommandRouter MakeIssue428Router()
	{
		FCortexCommandRouter Router;
		Router.RegisterDomain(TEXT("material"), TEXT("Cortex Material"), TEXT("1.0.0"),
			MakeShared<FCortexMaterialCommandHandler>());
		return Router;
	}

	FString Issue428ObjectPath(const FString& PackagePath)
	{
		return FString::Printf(TEXT("%s.%s"), *PackagePath, *FPackageName::GetShortName(PackagePath));
	}

	bool Issue428AddParamNode(
		FCortexCommandRouter& Router,
		const FString& MaterialPath,
		const TCHAR* ExpressionClass,
		const TCHAR* ParamName,
		const TCHAR* MaterialInput)
	{
		TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
		AddParams->SetStringField(TEXT("asset_path"), MaterialPath);
		AddParams->SetStringField(TEXT("expression_class"), ExpressionClass);
		const FCortexCommandResult Add = Router.Execute(TEXT("material.add_node"), AddParams);
		if (!Add.bSuccess || !Add.Data.IsValid())
		{
			return false;
		}

		FString NodeId;
		if (!Add.Data->TryGetStringField(TEXT("node_id"), NodeId))
		{
			return false;
		}

		TSharedPtr<FJsonObject> NameParams = MakeShared<FJsonObject>();
		NameParams->SetStringField(TEXT("asset_path"), MaterialPath);
		NameParams->SetStringField(TEXT("node_id"), NodeId);
		NameParams->SetStringField(TEXT("property_name"), TEXT("ParameterName"));
		NameParams->SetStringField(TEXT("value"), ParamName);
		if (!Router.Execute(TEXT("material.set_node_property"), NameParams).bSuccess)
		{
			return false;
		}

		TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
		ConnectParams->SetStringField(TEXT("asset_path"), MaterialPath);
		ConnectParams->SetStringField(TEXT("source_node"), NodeId);
		ConnectParams->SetNumberField(TEXT("source_output"), 0);
		ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
		ConnectParams->SetStringField(TEXT("target_input"), MaterialInput);
		return Router.Execute(TEXT("material.connect"), ConnectParams).bSuccess;
	}

	bool Issue428CreateMaterialAndInstance(
		FCortexCommandRouter& Router,
		const FString& Dir,
		const FString& MatName,
		const FString& InstName,
		FString& OutMatPath,
		FString& OutInstPath)
	{
		OutMatPath = FString::Printf(TEXT("%s/%s"), *Dir, *MatName);
		OutInstPath = FString::Printf(TEXT("%s/%s"), *Dir, *InstName);

		TSharedPtr<FJsonObject> MatParams = MakeShared<FJsonObject>();
		MatParams->SetStringField(TEXT("asset_path"), Dir);
		MatParams->SetStringField(TEXT("name"), MatName);
		if (!Router.Execute(TEXT("material.create_material"), MatParams).bSuccess)
		{
			return false;
		}

		TSharedPtr<FJsonObject> InstParams = MakeShared<FJsonObject>();
		InstParams->SetStringField(TEXT("asset_path"), Dir);
		InstParams->SetStringField(TEXT("name"), InstName);
		InstParams->SetStringField(TEXT("parent_material"), OutMatPath);
		return Router.Execute(TEXT("material.create_instance"), InstParams).bSuccess;
	}

	TSharedPtr<FJsonObject> Issue428ScalarRequest(
		const FString& InstancePath,
		const TCHAR* ParamName,
		const TCHAR* ParamType,
		double Value)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), InstancePath);
		Params->SetStringField(TEXT("parameter_name"), ParamName);
		if (ParamType != nullptr)
		{
			Params->SetStringField(TEXT("parameter_type"), ParamType);
		}
		Params->SetNumberField(TEXT("value"), Value);
		return Params;
	}

	TSharedPtr<FJsonObject> Issue428VectorRequest(
		const FString& InstancePath,
		const TCHAR* ParamName,
		const TCHAR* ParamType)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), InstancePath);
		Params->SetStringField(TEXT("parameter_name"), ParamName);
		if (ParamType != nullptr)
		{
			Params->SetStringField(TEXT("parameter_type"), ParamType);
		}
		TArray<TSharedPtr<FJsonValue>> Color;
		Color.Add(MakeShared<FJsonValueNumber>(1.0));
		Color.Add(MakeShared<FJsonValueNumber>(0.0));
		Color.Add(MakeShared<FJsonValueNumber>(0.0));
		Color.Add(MakeShared<FJsonValueNumber>(1.0));
		Params->SetArrayField(TEXT("value"), Color);
		return Params;
	}

	bool Issue428HasScalarOverride(const UMaterialInstanceConstant* Instance, FName Name)
	{
		return Instance != nullptr && Instance->ScalarParameterValues.ContainsByPredicate(
			[Name](const FScalarParameterValue& Entry)
			{
				return Entry.ParameterInfo.Name == Name;
			});
	}

	bool Issue428HasVectorOverride(const UMaterialInstanceConstant* Instance, FName Name)
	{
		return Instance != nullptr && Instance->VectorParameterValues.ContainsByPredicate(
			[Name](const FVectorParameterValue& Entry)
			{
				return Entry.ParameterInfo.Name == Name;
			});
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialIssue428UnknownNameTest,
	"Cortex.Material.Issue428.SetParameter.UnknownName",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexMaterialIssue428UnknownNameTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMat428Unknown_%s"), *Suffix);
	const FString MatName = FString::Printf(TEXT("M_AlphaRough_%s"), *Suffix);
	const FString InstName = FString::Printf(TEXT("MI_Bad_%s"), *Suffix);
	FCortexCommandRouter Router = MakeIssue428Router();

	FString MatPath;
	FString InstPath;
	if (!TestTrue(TEXT("material and instance creation succeed"),
		Issue428CreateMaterialAndInstance(Router, Dir, MatName, InstName, MatPath, InstPath)))
	{
		CleanupIssue428Packages({InstPath, MatPath});
		return false;
	}

	TestTrue(TEXT("scalar Alpha node added"),
		Issue428AddParamNode(Router, MatPath, TEXT("MaterialExpressionScalarParameter"), TEXT("Alpha"), TEXT("Roughness")));
	TestTrue(TEXT("scalar Roughness node added"),
		Issue428AddParamNode(Router, MatPath, TEXT("MaterialExpressionScalarParameter"), TEXT("Roughness"), TEXT("Metallic")));

	UMaterialInstanceConstant* Instance =
		FindObject<UMaterialInstanceConstant>(nullptr, *Issue428ObjectPath(InstPath));

	// Explicit type must not bypass the parent parameter lookup.
	const FCortexCommandResult ExplicitUnknown = Router.Execute(
		TEXT("material.set_parameter"),
		Issue428ScalarRequest(InstPath, TEXT("NoSuchParam"), TEXT("scalar"), 1.0));
	TestFalse(TEXT("explicit scalar unknown parameter is refused"), ExplicitUnknown.bSuccess);
	TestEqual(TEXT("unknown parameter uses PARAMETER_NOT_FOUND"),
		ExplicitUnknown.ErrorCode, CortexErrorCodes::ParameterNotFound);
	TestTrue(TEXT("unknown parameter message names the offending parameter"),
		ExplicitUnknown.ErrorMessage.Contains(TEXT("Parameter 'NoSuchParam' not found in parent material.")));
	TestTrue(TEXT("unknown parameter message lists available parameters"),
		ExplicitUnknown.ErrorMessage.Contains(TEXT("Available: ['Alpha', 'Roughness']")));
	TestFalse(TEXT("refused explicit scalar stores no override"),
		Issue428HasScalarOverride(Instance, TEXT("NoSuchParam")));

	// Auto-detected path reports the same refusal instead of a type-detection message.
	const FCortexCommandResult AutoUnknown = Router.Execute(
		TEXT("material.set_parameter"),
		Issue428ScalarRequest(InstPath, TEXT("NoSuchParam"), nullptr, 1.0));
	TestFalse(TEXT("auto-detected unknown parameter is refused"), AutoUnknown.bSuccess);
	TestEqual(TEXT("auto-detected unknown uses PARAMETER_NOT_FOUND"),
		AutoUnknown.ErrorCode, CortexErrorCodes::ParameterNotFound);
	TestTrue(TEXT("auto-detected unknown lists available parameters"),
		AutoUnknown.ErrorMessage.Contains(TEXT("Parameter 'NoSuchParam' not found in parent material. Available: ['Alpha', 'Roughness']")));
	TestFalse(TEXT("refused auto-detected scalar stores no override"),
		Issue428HasScalarOverride(Instance, TEXT("NoSuchParam")));

	// Existing parent parameters still apply through both paths.
	TestTrue(TEXT("explicit known scalar succeeds"),
		Router.Execute(TEXT("material.set_parameter"),
			Issue428ScalarRequest(InstPath, TEXT("Alpha"), TEXT("scalar"), 0.9)).bSuccess);
	TestTrue(TEXT("known auto-detected scalar succeeds"),
		Router.Execute(TEXT("material.set_parameter"),
			Issue428ScalarRequest(InstPath, TEXT("Roughness"), nullptr, 0.2)).bSuccess);
	TestTrue(TEXT("Alpha override stored"), Issue428HasScalarOverride(Instance, TEXT("Alpha")));
	TestTrue(TEXT("Roughness override stored"), Issue428HasScalarOverride(Instance, TEXT("Roughness")));
	TestFalse(TEXT("NoSuchParam was never stored"),
		Issue428HasScalarOverride(Instance, TEXT("NoSuchParam")));

	CleanupIssue428Packages({InstPath, MatPath});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialIssue428WrongTypeTest,
	"Cortex.Material.Issue428.SetParameter.WrongType",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexMaterialIssue428WrongTypeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMat428WrongType_%s"), *Suffix);
	const FString MatName = FString::Printf(TEXT("M_AlphaTint_%s"), *Suffix);
	const FString InstName = FString::Printf(TEXT("MI_WrongType_%s"), *Suffix);
	FCortexCommandRouter Router = MakeIssue428Router();

	FString MatPath;
	FString InstPath;
	if (!TestTrue(TEXT("material and instance creation succeed"),
		Issue428CreateMaterialAndInstance(Router, Dir, MatName, InstName, MatPath, InstPath)))
	{
		CleanupIssue428Packages({InstPath, MatPath});
		return false;
	}

	TestTrue(TEXT("scalar Alpha node added"),
		Issue428AddParamNode(Router, MatPath, TEXT("MaterialExpressionScalarParameter"), TEXT("Alpha"), TEXT("Roughness")));
	TestTrue(TEXT("vector Tint node added"),
		Issue428AddParamNode(Router, MatPath, TEXT("MaterialExpressionVectorParameter"), TEXT("Tint"), TEXT("BaseColor")));

	UMaterialInstanceConstant* Instance =
		FindObject<UMaterialInstanceConstant>(nullptr, *Issue428ObjectPath(InstPath));

	const FCortexCommandResult ScalarAsVector = Router.Execute(
		TEXT("material.set_parameter"),
		Issue428VectorRequest(InstPath, TEXT("Alpha"), TEXT("vector")));
	TestFalse(TEXT("scalar parameter set as vector is refused"), ScalarAsVector.bSuccess);
	TestEqual(TEXT("type mismatch uses PARAMETER_NOT_FOUND"),
		ScalarAsVector.ErrorCode, CortexErrorCodes::ParameterNotFound);
	TestTrue(TEXT("type mismatch names the parameter and requested type"),
		ScalarAsVector.ErrorMessage.Contains(TEXT("Parameter 'Alpha' is not a vector parameter on parent material")));
	TestTrue(TEXT("type mismatch lists available vector parameters"),
		ScalarAsVector.ErrorMessage.Contains(TEXT("Available vector parameters: ['Tint']")));
	TestFalse(TEXT("refused scalar-as-vector stores no vector override"),
		Issue428HasVectorOverride(Instance, TEXT("Alpha")));

	const FCortexCommandResult VectorAsScalar = Router.Execute(
		TEXT("material.set_parameter"),
		Issue428ScalarRequest(InstPath, TEXT("Tint"), TEXT("scalar"), 0.5));
	TestFalse(TEXT("vector parameter set as scalar is refused"), VectorAsScalar.bSuccess);
	TestTrue(TEXT("type mismatch names the parameter and requested type (scalar)"),
		VectorAsScalar.ErrorMessage.Contains(TEXT("Parameter 'Tint' is not a scalar parameter on parent material")));
	TestFalse(TEXT("refused vector-as-scalar stores no scalar override"),
		Issue428HasScalarOverride(Instance, TEXT("Tint")));

	TestTrue(TEXT("matching vector override succeeds"),
		Router.Execute(TEXT("material.set_parameter"),
			Issue428VectorRequest(InstPath, TEXT("Tint"), TEXT("vector"))).bSuccess);
	TestTrue(TEXT("Tint vector override stored"),
		Issue428HasVectorOverride(Instance, TEXT("Tint")));

	CleanupIssue428Packages({InstPath, MatPath});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialIssue428SetParametersTest,
	"Cortex.Material.Issue428.SetParameters.Batch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexMaterialIssue428SetParametersTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMat428Batch_%s"), *Suffix);
	const FString MatName = FString::Printf(TEXT("M_Alpha_%s"), *Suffix);
	const FString InstName = FString::Printf(TEXT("MI_Batch_%s"), *Suffix);
	FCortexCommandRouter Router = MakeIssue428Router();

	FString MatPath;
	FString InstPath;
	if (!TestTrue(TEXT("material and instance creation succeed"),
		Issue428CreateMaterialAndInstance(Router, Dir, MatName, InstName, MatPath, InstPath)))
	{
		CleanupIssue428Packages({InstPath, MatPath});
		return false;
	}
	TestTrue(TEXT("scalar Alpha node added"),
		Issue428AddParamNode(Router, MatPath, TEXT("MaterialExpressionScalarParameter"), TEXT("Alpha"), TEXT("Roughness")));

	UMaterialInstanceConstant* Instance =
		FindObject<UMaterialInstanceConstant>(nullptr, *Issue428ObjectPath(InstPath));

	auto MakeEntry = [](const TCHAR* Name, double Value)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("parameter_name"), Name);
		Entry->SetStringField(TEXT("parameter_type"), TEXT("scalar"));
		Entry->SetNumberField(TEXT("value"), Value);
		return MakeShared<FJsonValueObject>(Entry);
	};

	// All entries failed: the command fails with the entry diagnostic in details.
	TSharedPtr<FJsonObject> AllFailed = MakeShared<FJsonObject>();
	AllFailed->SetStringField(TEXT("asset_path"), InstPath);
	AllFailed->SetArrayField(TEXT("parameters"), {MakeEntry(TEXT("Ghost"), 0.5)});
	const FCortexCommandResult AllFailedResult = Router.Execute(TEXT("material.set_parameters"), AllFailed);
	TestFalse(TEXT("single unknown parameter fails set_parameters"), AllFailedResult.bSuccess);
	TestEqual(TEXT("all-failed set_parameters uses PARAMETER_NOT_FOUND"),
		AllFailedResult.ErrorCode, CortexErrorCodes::ParameterNotFound);
	const TArray<TSharedPtr<FJsonValue>>* AllFailedErrors = nullptr;
	if (TestTrue(TEXT("all-failed set_parameters details carry errors"),
		AllFailedResult.ErrorDetails.IsValid()
		&& AllFailedResult.ErrorDetails->TryGetArrayField(TEXT("errors"), AllFailedErrors)
		&& AllFailedErrors != nullptr && AllFailedErrors->Num() == 1))
	{
		FString EntryError;
		if (AllFailedErrors->Num() > 0)
		{
			AllFailedErrors->GetData()[0]->TryGetString(EntryError);
		}
		TestTrue(TEXT("all-failed entry error names Ghost and available parameters"),
			EntryError.Contains(TEXT("Parameter 'Ghost' not found in parent material."))
			&& EntryError.Contains(TEXT("Available: ['Alpha']")));
	}
	TestFalse(TEXT("refused unknown entry stores no override"),
		Issue428HasScalarOverride(Instance, TEXT("Ghost")));

	// Mixed entries keep partial success: Alpha applies, Ghost is reported and not stored.
	TSharedPtr<FJsonObject> Mixed = MakeShared<FJsonObject>();
	Mixed->SetStringField(TEXT("asset_path"), InstPath);
	Mixed->SetArrayField(TEXT("parameters"), {MakeEntry(TEXT("Alpha"), 0.4), MakeEntry(TEXT("Ghost"), 0.2)});
	const FCortexCommandResult MixedResult = Router.Execute(TEXT("material.set_parameters"), Mixed);
	TestTrue(TEXT("mixed valid/unknown set_parameters keeps partial success"), MixedResult.bSuccess);
	const TArray<TSharedPtr<FJsonValue>>* MixedErrors = nullptr;
	if (TestTrue(TEXT("partial success reports entry errors"),
		MixedResult.Data.IsValid()
		&& MixedResult.Data->TryGetArrayField(TEXT("errors"), MixedErrors)
		&& MixedErrors != nullptr && MixedErrors->Num() == 1))
	{
		FString EntryError;
		if (MixedErrors->Num() > 0)
		{
			MixedErrors->GetData()[0]->TryGetString(EntryError);
		}
		TestTrue(TEXT("partial error names Ghost"),
			EntryError.Contains(TEXT("Parameter 'Ghost' not found in parent material.")));
	}
	TestTrue(TEXT("valid Alpha override stored"), Issue428HasScalarOverride(Instance, TEXT("Alpha")));
	TestFalse(TEXT("unknown Ghost override not stored"), Issue428HasScalarOverride(Instance, TEXT("Ghost")));

	CleanupIssue428Packages({InstPath, MatPath});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialIssue428ParentChainTest,
	"Cortex.Material.Issue428.ParentInstance.Chain",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexMaterialIssue428ParentChainTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMat428Chain_%s"), *Suffix);
	const FString BaseName = FString::Printf(TEXT("M_Base_%s"), *Suffix);
	const FString ParentName = FString::Printf(TEXT("MI_Parent_%s"), *Suffix);
	const FString ChildName = FString::Printf(TEXT("MI_Child_%s"), *Suffix);
	FCortexCommandRouter Router = MakeIssue428Router();

	const FString BasePath = FString::Printf(TEXT("%s/%s"), *Dir, *BaseName);
	const FString ParentPath = FString::Printf(TEXT("%s/%s"), *Dir, *ParentName);
	const FString ChildPath = FString::Printf(TEXT("%s/%s"), *Dir, *ChildName);

	bool bOk = true;
	{
		TSharedPtr<FJsonObject> MatParams = MakeShared<FJsonObject>();
		MatParams->SetStringField(TEXT("asset_path"), Dir);
		MatParams->SetStringField(TEXT("name"), BaseName);
		bOk = TestTrue(TEXT("base material creation succeeds"),
			Router.Execute(TEXT("material.create_material"), MatParams).bSuccess) && bOk;
	}
	bOk = TestTrue(TEXT("base scalar Alpha node added"),
		Issue428AddParamNode(Router, BasePath, TEXT("MaterialExpressionScalarParameter"), TEXT("Alpha"), TEXT("Roughness"))) && bOk;

	auto CreateInstance = [&](const FString& Name, const FString& ParentPath)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Dir);
		Params->SetStringField(TEXT("name"), Name);
		Params->SetStringField(TEXT("parent_material"), ParentPath);
		return Router.Execute(TEXT("material.create_instance"), Params).bSuccess;
	};
	bOk = TestTrue(TEXT("parent instance creation succeeds"), CreateInstance(ParentName, BasePath)) && bOk;
	bOk = TestTrue(TEXT("child instance creation succeeds"), CreateInstance(ChildName, ParentPath)) && bOk;

	if (!bOk)
	{
		CleanupIssue428Packages({ChildPath, ParentPath, BasePath});
		return false;
	}

	// A stale override on the parent instance must not authorize a parameter the base
	// material does not declare.
	if (UMaterialInstanceConstant* ParentInstance =
		FindObject<UMaterialInstanceConstant>(nullptr, *Issue428ObjectPath(ParentPath)))
	{
		ParentInstance->ScalarParameterValues.Add(
			FScalarParameterValue(FMaterialParameterInfo(FName(TEXT("Ghost"))), 0.25f));
	}

	UMaterialInstanceConstant* Child =
		FindObject<UMaterialInstanceConstant>(nullptr, *Issue428ObjectPath(ChildPath));

	const FCortexCommandResult Unknown = Router.Execute(
		TEXT("material.set_parameter"),
		Issue428ScalarRequest(ChildPath, TEXT("Ghost"), TEXT("scalar"), 0.3));
	TestFalse(TEXT("unknown name refused on MI parent chain"), Unknown.bSuccess);
	TestEqual(TEXT("chain unknown uses PARAMETER_NOT_FOUND"),
		Unknown.ErrorCode, CortexErrorCodes::ParameterNotFound);
	TestTrue(TEXT("chain unknown lists inherited available parameter"),
		Unknown.ErrorMessage.Contains(TEXT("Parameter 'Ghost' not found in parent material. Available: ['Alpha']")));
	TestFalse(TEXT("chain unknown stores no override"),
		Issue428HasScalarOverride(Child, TEXT("Ghost")));

	TestTrue(TEXT("inherited valid parameter still applies"),
		Router.Execute(TEXT("material.set_parameter"),
			Issue428ScalarRequest(ChildPath, TEXT("Alpha"), TEXT("scalar"), 0.7)).bSuccess);
	TestTrue(TEXT("inherited Alpha override stored"), Issue428HasScalarOverride(Child, TEXT("Alpha")));

	CleanupIssue428Packages({ChildPath, ParentPath, BasePath});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialIssue428ComposeBatchTest,
	"Cortex.Material.Issue428.ComposeBatch.Validation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexMaterialIssue428ComposeBatchTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMat428Compose_%s"), *Suffix);
	const FString MatName = FString::Printf(TEXT("M_Compose428_%s"), *Suffix);
	const FString InstName = FString::Printf(TEXT("MI_Compose428_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *Dir, *MatName);
	const FString InstPath = FString::Printf(TEXT("%s/%s"), *Dir, *InstName);
	FCortexCommandRouter Router = MakeIssue428Router();

	TArray<TSharedPtr<FJsonValue>> Commands;
	auto AddCommand = [&Commands](const TCHAR* CommandName, const TSharedPtr<FJsonObject>& CommandParams)
	{
		TSharedPtr<FJsonObject> Command = MakeShared<FJsonObject>();
		Command->SetStringField(TEXT("command"), CommandName);
		Command->SetObjectField(TEXT("params"), CommandParams);
		Commands.Add(MakeShared<FJsonValueObject>(Command));
	};
	auto MakeParams = []() { return MakeShared<FJsonObject>(); };

	{
		TSharedPtr<FJsonObject> P = MakeParams();
		P->SetStringField(TEXT("asset_path"), Dir);
		P->SetStringField(TEXT("name"), MatName);
		AddCommand(TEXT("material.create_material"), P);
	}
	{
		TSharedPtr<FJsonObject> P = MakeParams();
		P->SetStringField(TEXT("asset_path"), TEXT("$steps[0].data.asset_path"));
		P->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionScalarParameter"));
		AddCommand(TEXT("material.add_node"), P);
	}
	{
		TSharedPtr<FJsonObject> P = MakeParams();
		P->SetStringField(TEXT("asset_path"), TEXT("$steps[0].data.asset_path"));
		P->SetStringField(TEXT("node_id"), TEXT("$steps[1].data.node_id"));
		P->SetStringField(TEXT("property_name"), TEXT("ParameterName"));
		P->SetStringField(TEXT("value"), TEXT("Roughness"));
		AddCommand(TEXT("material.set_node_property"), P);
	}
	{
		TSharedPtr<FJsonObject> P = MakeParams();
		P->SetStringField(TEXT("asset_path"), TEXT("$steps[0].data.asset_path"));
		P->SetStringField(TEXT("source_node"), TEXT("$steps[1].data.node_id"));
		P->SetNumberField(TEXT("source_output"), 0);
		P->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
		P->SetStringField(TEXT("target_input"), TEXT("Roughness"));
		AddCommand(TEXT("material.connect"), P);
	}
	{
		TSharedPtr<FJsonObject> P = MakeParams();
		P->SetStringField(TEXT("asset_path"), Dir);
		P->SetStringField(TEXT("name"), InstName);
		P->SetStringField(TEXT("parent_material"), TEXT("$steps[0].data.asset_path"));
		AddCommand(TEXT("material.create_instance"), P);
	}
	{
		TSharedPtr<FJsonObject> Entry = MakeParams();
		Entry->SetStringField(TEXT("parameter_name"), TEXT("Roughness"));
		Entry->SetStringField(TEXT("parameter_type"), TEXT("scalar"));
		Entry->SetNumberField(TEXT("value"), 0.8);
		TSharedPtr<FJsonObject> P = MakeParams();
		P->SetStringField(TEXT("asset_path"), TEXT("$steps[4].data.asset_path"));
		P->SetArrayField(TEXT("parameters"), {MakeShared<FJsonValueObject>(Entry)});
		AddCommand(TEXT("material.set_parameters"), P);
	}

	TSharedPtr<FJsonObject> BatchParams = MakeParams();
	BatchParams->SetBoolField(TEXT("stop_on_error"), true);
	BatchParams->SetArrayField(TEXT("commands"), Commands);
	const FCortexCommandResult Batch = Router.Execute(TEXT("batch"), BatchParams);
	TestTrue(TEXT("material_compose-shaped batch succeeds"), Batch.bSuccess);
	if (Batch.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Results = nullptr;
		if (TestTrue(TEXT("batch reports every step"),
			Batch.Data->TryGetArrayField(TEXT("results"), Results)
			&& Results != nullptr && Results->Num() == Commands.Num()))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Results)
			{
				const TSharedPtr<FJsonObject>* Entry = nullptr;
				if (Value.IsValid() && Value->TryGetObject(Entry) && Entry != nullptr && (*Entry).IsValid())
				{
					bool bStepSuccess = false;
					(*Entry)->TryGetBoolField(TEXT("success"), bStepSuccess);
					FString ErrorMessage;
					(*Entry)->TryGetStringField(TEXT("error_message"), ErrorMessage);
					TestTrue(*FString::Printf(TEXT("batch step succeeds: %s"), *ErrorMessage), bStepSuccess);
				}
			}
		}
	}

	UMaterialInstanceConstant* Instance =
		FindObject<UMaterialInstanceConstant>(nullptr, *Issue428ObjectPath(InstPath));
	TestTrue(TEXT("same-batch authored parameter override stored"),
		Issue428HasScalarOverride(Instance, TEXT("Roughness")));

	CleanupIssue428Packages({InstPath, MatPath});
	return true;
}
