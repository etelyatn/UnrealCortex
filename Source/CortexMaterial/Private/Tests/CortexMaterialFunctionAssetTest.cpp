#include "Misc/AutomationTest.h"
#include "CortexEditorUtils.h"
#include "CortexMaterialCommandHandler.h"
#include "CortexTypes.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/ObjectLibrary.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Materials/Material.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialInstanceConstant.h"
#include "HAL/FileManager.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialFunctionLifecycleTest,
	"Cortex.Material.FunctionAsset.Lifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

namespace
{
/** Issue-377 material-function fixture paths; assets are created through the command handler. */
struct FIssue377FunctionFixture
{
	FString Dir;
	FString FunctionName;
	FString FunctionPath;

	explicit FIssue377FunctionFixture(const TCHAR* Prefix)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
		Dir = FString::Printf(TEXT("/Game/Temp/CortexMatFunc_%s_%s"), Prefix, *Suffix);
		FunctionName = FString::Printf(TEXT("MF_%s_%s"), Prefix, *Suffix);
		FunctionPath = FString::Printf(TEXT("%s/%s"), *Dir, *FunctionName);
	}

	FString FunctionObjectPath() const
	{
		return FString::Printf(TEXT("%s.%s"), *FunctionPath, *FunctionName);
	}

	TSharedPtr<FJsonObject> CreateParams() const
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Dir);
		Params->SetStringField(TEXT("name"), FunctionName);
		return Params;
	}

	void Cleanup() const
	{
		if (UMaterialFunction* Function = FindObject<UMaterialFunction>(nullptr, *FunctionObjectPath()))
		{
			TArray<UObject*> Assets;
			Assets.Add(Function);
			FCortexEditorUtils::DeleteLoadedAssets(Assets);
		}
		IFileManager::Get().DeleteDirectory(
			*FPackageName::LongPackageNameToFilename(Dir), false, true);
	}
};
}

bool FCortexMaterialFunctionLifecycleTest::RunTest(const FString& Parameters)
{
	FCortexMaterialCommandHandler Handler;
	FIssue377FunctionFixture Fixture(TEXT("Life"));
	ON_SCOPE_EXIT
	{
		Fixture.Cleanup();
	};

	const FCortexCommandResult Create = Handler.Execute(TEXT("create_material_function"), Fixture.CreateParams());
	TestTrue(TEXT("create_material_function succeeds"), Create.bSuccess);
	if (Create.Data.IsValid())
	{
		FString ReturnedPath;
		Create.Data->TryGetStringField(TEXT("asset_path"), ReturnedPath);
		TestEqual(TEXT("create returns the function path"), ReturnedPath, Fixture.FunctionPath);
	}

	UMaterialFunction* Function = FindObject<UMaterialFunction>(nullptr, *Fixture.FunctionObjectPath());
	TestNotNull(TEXT("function asset exists"), Function);

	const FCortexCommandResult Duplicate = Handler.Execute(TEXT("create_material_function"), Fixture.CreateParams());
	TestFalse(TEXT("duplicate create is refused"), Duplicate.bSuccess);
	TestEqual(TEXT("duplicate create is ASSET_ALREADY_EXISTS"),
		Duplicate.ErrorCode, CortexErrorCodes::AssetAlreadyExists);

	TSharedPtr<FJsonObject> ListParams = MakeShared<FJsonObject>();
	ListParams->SetStringField(TEXT("path"), Fixture.Dir);
	const FCortexCommandResult List = Handler.Execute(TEXT("list_material_functions"), ListParams);
	TestTrue(TEXT("list_material_functions succeeds"), List.bSuccess);
	if (List.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Functions = nullptr;
		if (List.Data->TryGetArrayField(TEXT("functions"), Functions) && Functions)
		{
			TestEqual(TEXT("the created function is listed"), Functions->Num(), 1);
		}
	}

	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), Fixture.FunctionPath);
	const FCortexCommandResult Get = Handler.Execute(TEXT("get_material_function"), GetParams);
	TestTrue(TEXT("get_material_function succeeds"), Get.bSuccess);
	if (Get.Data.IsValid())
	{
		FString Name;
		Get.Data->TryGetStringField(TEXT("name"), Name);
		TestEqual(TEXT("function name is returned"), Name, Fixture.FunctionName);

		int32 NodeCount = -1;
		Get.Data->TryGetNumberField(TEXT("node_count"), NodeCount);
		TestEqual(TEXT("empty function has no expression nodes"), NodeCount, 0);
	}

	TSharedPtr<FJsonObject> UpdateParams = MakeShared<FJsonObject>();
	UpdateParams->SetStringField(TEXT("asset_path"), Fixture.FunctionPath);
	UpdateParams->SetStringField(TEXT("description"), TEXT("Issue 377 test function"));
	UpdateParams->SetStringField(TEXT("user_exposed_caption"), TEXT("Test Caption"));
	UpdateParams->SetBoolField(TEXT("expose_to_library"), true);
	TArray<TSharedPtr<FJsonValue>> Categories;
	Categories.Add(MakeShared<FJsonValueString>(TEXT("CortexTests")));
	UpdateParams->SetArrayField(TEXT("library_categories"), Categories);
	const FCortexCommandResult Update = Handler.Execute(TEXT("update_material_function"), UpdateParams);
	TestTrue(TEXT("update_material_function succeeds"), Update.bSuccess);

	const FCortexCommandResult GetUpdated = Handler.Execute(TEXT("get_material_function"), GetParams);
	TestTrue(TEXT("get after update succeeds"), GetUpdated.bSuccess);
	if (GetUpdated.Data.IsValid())
	{
		FString Description;
		GetUpdated.Data->TryGetStringField(TEXT("description"), Description);
		TestEqual(TEXT("description update is persisted in memory"), Description, FString(TEXT("Issue 377 test function")));

		FString Caption;
		GetUpdated.Data->TryGetStringField(TEXT("user_exposed_caption"), Caption);
		TestEqual(TEXT("caption update is persisted in memory"), Caption, FString(TEXT("Test Caption")));

		bool bExposed = false;
		GetUpdated.Data->TryGetBoolField(TEXT("expose_to_library"), bExposed);
		TestTrue(TEXT("expose_to_library update is persisted"), bExposed);

		const TArray<TSharedPtr<FJsonValue>>* ReturnedCategories = nullptr;
		if (GetUpdated.Data->TryGetArrayField(TEXT("library_categories"), ReturnedCategories) && ReturnedCategories)
		{
			TestEqual(TEXT("library categories update is persisted"), ReturnedCategories->Num(), 1);
		}
	}

	TSharedPtr<FJsonObject> PublishParams = MakeShared<FJsonObject>();
	PublishParams->SetStringField(TEXT("asset_path"), Fixture.FunctionPath);
	const FCortexCommandResult Publish = Handler.Execute(TEXT("publish_material_function"), PublishParams);
	TestTrue(TEXT("publish_material_function succeeds"), Publish.bSuccess);
	if (Publish.Data.IsValid())
	{
		bool bPublished = false;
		Publish.Data->TryGetBoolField(TEXT("published"), bPublished);
		TestTrue(TEXT("publish reports published"), bPublished);
	}

	TSharedPtr<FJsonObject> DeleteParams = MakeShared<FJsonObject>();
	DeleteParams->SetStringField(TEXT("asset_path"), Fixture.FunctionPath);
	const FCortexCommandResult Delete = Handler.Execute(TEXT("delete_material_function"), DeleteParams);
	TestTrue(TEXT("delete_material_function succeeds"), Delete.bSuccess);
	TestNull(TEXT("function asset is gone"), FindObject<UMaterialFunction>(nullptr, *Fixture.FunctionObjectPath()));

	const FCortexCommandResult DeleteAgain = Handler.Execute(TEXT("delete_material_function"), DeleteParams);
	TestFalse(TEXT("deleting a missing function is refused"), DeleteAgain.bSuccess);
	TestEqual(TEXT("missing function delete is MATERIAL_NOT_FOUND"),
		DeleteAgain.ErrorCode, CortexErrorCodes::MaterialNotFound);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialFunctionCallCompileTest,
	"Cortex.Material.FunctionAsset.CallFromMaterial",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialFunctionCallCompileTest::RunTest(const FString& Parameters)
{
	FCortexMaterialCommandHandler Handler;
	FIssue377FunctionFixture Fixture(TEXT("Call"));

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MaterialPath = FString::Printf(TEXT("%s/M_FuncCall_%s"), *Fixture.Dir, *Suffix);
	ON_SCOPE_EXIT
	{
		TArray<UObject*> Assets;
		if (UMaterial* Material = FindObject<UMaterial>(nullptr,
			*FString::Printf(TEXT("%s.%s"), *MaterialPath, *FPackageName::GetShortName(MaterialPath))))
		{
			Assets.Add(Material);
		}
		if (UMaterialFunction* Function = FindObject<UMaterialFunction>(nullptr, *Fixture.FunctionObjectPath()))
		{
			Assets.Add(Function);
		}
		if (Assets.Num() > 0)
		{
			FCortexEditorUtils::DeleteLoadedAssets(Assets);
		}
		IFileManager::Get().DeleteDirectory(
			*FPackageName::LongPackageNameToFilename(Fixture.Dir), false, true);
	};

	const FCortexCommandResult CreateFunction = Handler.Execute(TEXT("create_material_function"), Fixture.CreateParams());
	TestTrue(TEXT("create_material_function succeeds"), CreateFunction.bSuccess);

	TSharedPtr<FJsonObject> AddOutputParams = MakeShared<FJsonObject>();
	AddOutputParams->SetStringField(TEXT("asset_path"), Fixture.FunctionPath);
	AddOutputParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionFunctionOutput"));
	const FCortexCommandResult AddOutput = Handler.Execute(TEXT("add_node"), AddOutputParams);
	TestTrue(TEXT("FunctionOutput node is added"), AddOutput.bSuccess);
	FString OutputNodeId;
	if (AddOutput.Data.IsValid())
	{
		AddOutput.Data->TryGetStringField(TEXT("node_id"), OutputNodeId);
	}

	TSharedPtr<FJsonObject> AddConstantParams = MakeShared<FJsonObject>();
	AddConstantParams->SetStringField(TEXT("asset_path"), Fixture.FunctionPath);
	AddConstantParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionConstant3Vector"));
	const FCortexCommandResult AddConstant = Handler.Execute(TEXT("add_node"), AddConstantParams);
	TestTrue(TEXT("Constant node is added to the function"), AddConstant.bSuccess);
	FString ConstantNodeId;
	if (AddConstant.Data.IsValid())
	{
		AddConstant.Data->TryGetStringField(TEXT("node_id"), ConstantNodeId);
	}

	TSharedPtr<FJsonObject> SetConstantParams = MakeShared<FJsonObject>();
	SetConstantParams->SetStringField(TEXT("asset_path"), Fixture.FunctionPath);
	SetConstantParams->SetStringField(TEXT("node_id"), ConstantNodeId);
	SetConstantParams->SetStringField(TEXT("property_name"), TEXT("Constant"));
	TSharedPtr<FJsonObject> ConstantValue = MakeShared<FJsonObject>();
	ConstantValue->SetNumberField(TEXT("R"), 0.1);
	ConstantValue->SetNumberField(TEXT("G"), 0.2);
	ConstantValue->SetNumberField(TEXT("B"), 0.3);
	ConstantValue->SetNumberField(TEXT("A"), 1.0);
	SetConstantParams->SetObjectField(TEXT("value"), ConstantValue);
	const FCortexCommandResult SetConstant = Handler.Execute(TEXT("set_node_property"), SetConstantParams);
	TestTrue(TEXT("constant value is set inside the function"), SetConstant.bSuccess);

	TSharedPtr<FJsonObject> ConnectFunction = MakeShared<FJsonObject>();
	ConnectFunction->SetStringField(TEXT("asset_path"), Fixture.FunctionPath);
	ConnectFunction->SetStringField(TEXT("source_node"), ConstantNodeId);
	ConnectFunction->SetNumberField(TEXT("source_output"), 0);
	ConnectFunction->SetStringField(TEXT("target_node"), OutputNodeId);
	ConnectFunction->SetStringField(TEXT("target_input"), TEXT("A"));
	const FCortexCommandResult ConnectFunctionResult = Handler.Execute(TEXT("connect"), ConnectFunction);
	TestTrue(TEXT("constant connects to the function output"), ConnectFunctionResult.bSuccess);

	TSharedPtr<FJsonObject> PublishParams = MakeShared<FJsonObject>();
	PublishParams->SetStringField(TEXT("asset_path"), Fixture.FunctionPath);
	const FCortexCommandResult Publish = Handler.Execute(TEXT("publish_material_function"), PublishParams);
	TestTrue(TEXT("function publishes"), Publish.bSuccess);

	TSharedPtr<FJsonObject> GetFunctionParams = MakeShared<FJsonObject>();
	GetFunctionParams->SetStringField(TEXT("asset_path"), Fixture.FunctionPath);
	const FCortexCommandResult GetFunction = Handler.Execute(TEXT("get_material_function"), GetFunctionParams);
	TestTrue(TEXT("get_material_function succeeds after authoring"), GetFunction.bSuccess);
	if (GetFunction.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Outputs = nullptr;
		TestTrue(TEXT("function reports its output signature"),
			GetFunction.Data->TryGetArrayField(TEXT("outputs"), Outputs) && Outputs);
		if (Outputs)
		{
			TestEqual(TEXT("function has exactly one output"), Outputs->Num(), 1);
		}
	}

	TSharedPtr<FJsonObject> CreateMaterialParams = MakeShared<FJsonObject>();
	CreateMaterialParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateMaterialParams->SetStringField(TEXT("name"), FPackageName::GetShortName(MaterialPath));
	const FCortexCommandResult CreateMaterial = Handler.Execute(TEXT("create_material"), CreateMaterialParams);
	TestTrue(TEXT("material creation succeeds"), CreateMaterial.bSuccess);

	TSharedPtr<FJsonObject> AddCallParams = MakeShared<FJsonObject>();
	AddCallParams->SetStringField(TEXT("asset_path"), MaterialPath);
	AddCallParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionMaterialFunctionCall"));
	const FCortexCommandResult AddCall = Handler.Execute(TEXT("add_node"), AddCallParams);
	TestTrue(TEXT("MaterialFunctionCall node is added"), AddCall.bSuccess);
	FString CallNodeId;
	if (AddCall.Data.IsValid())
	{
		AddCall.Data->TryGetStringField(TEXT("node_id"), CallNodeId);
	}

	TSharedPtr<FJsonObject> SetFunctionParams = MakeShared<FJsonObject>();
	SetFunctionParams->SetStringField(TEXT("asset_path"), MaterialPath);
	SetFunctionParams->SetStringField(TEXT("node_id"), CallNodeId);
	SetFunctionParams->SetStringField(TEXT("property_name"), TEXT("MaterialFunction"));
	SetFunctionParams->SetStringField(TEXT("value"), Fixture.FunctionPath);
	const FCortexCommandResult SetFunction = Handler.Execute(TEXT("set_node_property"), SetFunctionParams);
	TestTrue(TEXT("MaterialFunction property is set from the asset path"), SetFunction.bSuccess);

	TSharedPtr<FJsonObject> ConnectMaterial = MakeShared<FJsonObject>();
	ConnectMaterial->SetStringField(TEXT("asset_path"), MaterialPath);
	ConnectMaterial->SetStringField(TEXT("source_node"), CallNodeId);
	ConnectMaterial->SetNumberField(TEXT("source_output"), 0);
	ConnectMaterial->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectMaterial->SetStringField(TEXT("target_input"), TEXT("BaseColor"));
	const FCortexCommandResult ConnectMaterialResult = Handler.Execute(TEXT("connect"), ConnectMaterial);
	TestTrue(TEXT("function call output connects to BaseColor"), ConnectMaterialResult.bSuccess);

	TSharedPtr<FJsonObject> StatsParams = MakeShared<FJsonObject>();
	StatsParams->SetStringField(TEXT("asset_path"), MaterialPath);
	StatsParams->SetStringField(TEXT("platform"), TEXT("PCD3D_SM6"));
	StatsParams->SetBoolField(TEXT("compile"), true);
	const FCortexCommandResult Stats = Handler.Execute(TEXT("get_statistics"), StatsParams);
	TestTrue(TEXT("the material calling the function compiles"), Stats.bSuccess);
	if (Stats.Data.IsValid())
	{
		bool bCompiled = false;
		Stats.Data->TryGetBoolField(TEXT("compiled"), bCompiled);
		TestTrue(TEXT("compiled is true"), bCompiled);

		const TArray<TSharedPtr<FJsonValue>>* ShaderErrors = nullptr;
		if (Stats.Data->TryGetArrayField(TEXT("shader_errors"), ShaderErrors) && ShaderErrors)
		{
			TestEqual(TEXT("no shader errors"), ShaderErrors->Num(), 0);
		}
	}

	// A saved UObjectLibrary strongly references the function so the Asset Registry records a real
	// package dependency for the delete guard.
	const FString ReferencerName = FString::Printf(TEXT("OL_FuncRef_%s"),
		*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8));
	const FString ReferencerPath = FString::Printf(TEXT("%s/%s"), *Fixture.Dir, *ReferencerName);
	UPackage* ReferencerPackage = CreatePackage(*ReferencerPath);
	UObjectLibrary* Referencer = NewObject<UObjectLibrary>(
		ReferencerPackage, *ReferencerName, RF_Public | RF_Standalone);
	Referencer->ObjectBaseClass = UObject::StaticClass();
	Referencer->bHasBlueprintClasses = false;
	Referencer->UseWeakReferences(false);
	if (UMaterialFunction* FunctionAsset = FindObject<UMaterialFunction>(nullptr, *Fixture.FunctionObjectPath()))
	{
		Referencer->AddObject(FunctionAsset);
	}
	const FString ReferencerFilename = FPackageName::LongPackageNameToFilename(
		ReferencerPath, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	TestTrue(TEXT("the referencing library saves"),
		UPackage::SavePackage(ReferencerPackage, Referencer, *ReferencerFilename, SaveArgs));

	const FString FunctionFilename = FPackageName::LongPackageNameToFilename(
		Fixture.FunctionPath, FPackageName::GetAssetPackageExtension());
	FAssetRegistryModule& AssetRegistryModule =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	AssetRegistryModule.Get().ScanFilesSynchronous({FunctionFilename, ReferencerFilename}, true);

	TSharedPtr<FJsonObject> DeleteReferencedParams = MakeShared<FJsonObject>();
	DeleteReferencedParams->SetStringField(TEXT("asset_path"), Fixture.FunctionPath);
	const FCortexCommandResult DeleteReferenced =
		Handler.Execute(TEXT("delete_material_function"), DeleteReferencedParams);
	TestFalse(TEXT("referenced function delete is refused"), DeleteReferenced.bSuccess);
	TestEqual(TEXT("referenced function delete is HAS_REFERENCES"),
		DeleteReferenced.ErrorCode, CortexErrorCodes::HasReferences);

	Referencer->MarkAsGarbage();

	return true;
}
