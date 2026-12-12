#include "Misc/AutomationTest.h"
#include "CortexEditorUtils.h"
#include "CortexMaterialCommandHandler.h"
#include "CortexTypes.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Editor.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialCollectionRuntimeTest,
	"Cortex.Material.CollectionRuntime.SeededAndDrivable",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

namespace
{
/** Issue-377 collection fixture paths. */
struct FIssue377CollectionFixture
{
	FString Dir;
	FString CollectionName;
	FString CollectionPath;
	FString MaterialPath;

	explicit FIssue377CollectionFixture(const TCHAR* Prefix)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
		Dir = FString::Printf(TEXT("/Game/Temp/CortexMatMpc_%s_%s"), Prefix, *Suffix);
		CollectionName = FString::Printf(TEXT("MPC_%s_%s"), Prefix, *Suffix);
		CollectionPath = FString::Printf(TEXT("%s/%s"), *Dir, *CollectionName);
		MaterialPath = FString::Printf(TEXT("%s/M_Mpc_%s"), *Dir, *Suffix);
	}

	FString CollectionObjectPath() const
	{
		return FString::Printf(TEXT("%s.%s"), *CollectionPath, *CollectionName);
	}

	FString MaterialObjectPath() const
	{
		return FString::Printf(TEXT("%s.%s"), *MaterialPath, *FPackageName::GetShortName(MaterialPath));
	}

	~FIssue377CollectionFixture()
	{
		TArray<UObject*> Assets;
		if (UMaterial* Material = FindObject<UMaterial>(nullptr, *MaterialObjectPath()))
		{
			Assets.Add(Material);
		}
		if (UMaterialParameterCollection* Collection =
			FindObject<UMaterialParameterCollection>(nullptr, *CollectionObjectPath()))
		{
			Assets.Add(Collection);
		}
		if (Assets.Num() > 0)
		{
			FCortexEditorUtils::DeleteLoadedAssets(Assets);
		}
		IFileManager::Get().DeleteDirectory(
			*FPackageName::LongPackageNameToFilename(Dir), false, true);
	}
};
}

bool FCortexMaterialCollectionRuntimeTest::RunTest(const FString& Parameters)
{
	FCortexMaterialCommandHandler Handler;
	FIssue377CollectionFixture Fixture(TEXT("Run"));

	TSharedPtr<FJsonObject> CreateCollectionParams = MakeShared<FJsonObject>();
	CreateCollectionParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateCollectionParams->SetStringField(TEXT("name"), Fixture.CollectionName);
	TArray<TSharedPtr<FJsonValue>> CollectionParameters;
	{
		TSharedPtr<FJsonObject> Scalar = MakeShared<FJsonObject>();
		Scalar->SetStringField(TEXT("name"), TEXT("Intensity"));
		Scalar->SetStringField(TEXT("type"), TEXT("scalar"));
		Scalar->SetNumberField(TEXT("default_value"), 2.0);
		CollectionParameters.Add(MakeShared<FJsonValueObject>(Scalar));

		TSharedPtr<FJsonObject> Vector = MakeShared<FJsonObject>();
		Vector->SetStringField(TEXT("name"), TEXT("Tint"));
		Vector->SetStringField(TEXT("type"), TEXT("vector"));
		TArray<TSharedPtr<FJsonValue>> TintValue;
		TintValue.Add(MakeShared<FJsonValueNumber>(1.0));
		TintValue.Add(MakeShared<FJsonValueNumber>(0.0));
		TintValue.Add(MakeShared<FJsonValueNumber>(0.0));
		TintValue.Add(MakeShared<FJsonValueNumber>(1.0));
		Vector->SetArrayField(TEXT("default_value"), TintValue);
		CollectionParameters.Add(MakeShared<FJsonValueObject>(Vector));
	}
	CreateCollectionParams->SetArrayField(TEXT("parameters"), CollectionParameters);
	const FCortexCommandResult CreateCollection = Handler.Execute(TEXT("create_collection"), CreateCollectionParams);
	TestTrue(TEXT("create_collection with parameters succeeds"), CreateCollection.bSuccess);

	TSharedPtr<FJsonObject> GetCollectionParams = MakeShared<FJsonObject>();
	GetCollectionParams->SetStringField(TEXT("asset_path"), Fixture.CollectionPath);
	const FCortexCommandResult GetCollection = Handler.Execute(TEXT("get_collection"), GetCollectionParams);
	TestTrue(TEXT("get_collection succeeds"), GetCollection.bSuccess);
	if (GetCollection.Data.IsValid())
	{
		int32 ParameterCount = -1;
		GetCollection.Data->TryGetNumberField(TEXT("parameter_count"), ParameterCount);
		TestEqual(TEXT("both seeded parameters are stored"), ParameterCount, 2);
	}

	UMaterialParameterCollection* Collection =
		FindObject<UMaterialParameterCollection>(nullptr, *Fixture.CollectionObjectPath());
	TestNotNull(TEXT("collection asset exists"), Collection);
	if (Collection == nullptr)
	{
		return false;
	}

	TSharedPtr<FJsonObject> CreateMaterialParams = MakeShared<FJsonObject>();
	CreateMaterialParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateMaterialParams->SetStringField(TEXT("name"), FPackageName::GetShortName(Fixture.MaterialPath));
	const FCortexCommandResult CreateMaterial = Handler.Execute(TEXT("create_material"), CreateMaterialParams);
	TestTrue(TEXT("material creation succeeds"), CreateMaterial.bSuccess);

	TSharedPtr<FJsonObject> AddCollectionNodeParams = MakeShared<FJsonObject>();
	AddCollectionNodeParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	AddCollectionNodeParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionCollectionParameter"));
	const FCortexCommandResult AddCollectionNode = Handler.Execute(TEXT("add_node"), AddCollectionNodeParams);
	TestTrue(TEXT("CollectionParameter node is added"), AddCollectionNode.bSuccess);
	FString NodeId;
	if (AddCollectionNode.Data.IsValid())
	{
		AddCollectionNode.Data->TryGetStringField(TEXT("node_id"), NodeId);
	}

	TSharedPtr<FJsonObject> SetCollectionParams = MakeShared<FJsonObject>();
	SetCollectionParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	SetCollectionParams->SetStringField(TEXT("node_id"), NodeId);
	SetCollectionParams->SetStringField(TEXT("property_name"), TEXT("Collection"));
	SetCollectionParams->SetStringField(TEXT("value"), Fixture.CollectionPath);
	const FCortexCommandResult SetCollection = Handler.Execute(TEXT("set_node_property"), SetCollectionParams);
	TestTrue(TEXT("Collection reference is set from the asset path"), SetCollection.bSuccess);

	TSharedPtr<FJsonObject> SetParameterNameParams = MakeShared<FJsonObject>();
	SetParameterNameParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	SetParameterNameParams->SetStringField(TEXT("node_id"), NodeId);
	SetParameterNameParams->SetStringField(TEXT("property_name"), TEXT("ParameterName"));
	SetParameterNameParams->SetStringField(TEXT("value"), TEXT("Tint"));
	const FCortexCommandResult SetParameterName = Handler.Execute(TEXT("set_node_property"), SetParameterNameParams);
	TestTrue(TEXT("ParameterName is set"), SetParameterName.bSuccess);

	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	ConnectParams->SetStringField(TEXT("source_node"), NodeId);
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("BaseColor"));
	const FCortexCommandResult Connect = Handler.Execute(TEXT("connect"), ConnectParams);
	TestTrue(TEXT("collection parameter connects to BaseColor"), Connect.bSuccess);

	TSharedPtr<FJsonObject> StatsParams = MakeShared<FJsonObject>();
	StatsParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	StatsParams->SetStringField(TEXT("platform"), TEXT("PCD3D_SM6"));
	StatsParams->SetBoolField(TEXT("compile"), true);
	const FCortexCommandResult Stats = Handler.Execute(TEXT("get_statistics"), StatsParams);
	TestTrue(TEXT("a material reading the collection compiles"), Stats.bSuccess);
	if (Stats.Data.IsValid())
	{
		bool bCompiled = false;
		Stats.Data->TryGetBoolField(TEXT("compiled"), bCompiled);
		TestTrue(TEXT("compiled is true"), bCompiled);
		const TArray<TSharedPtr<FJsonValue>>* ShaderErrors = nullptr;
		if (Stats.Data->TryGetArrayField(TEXT("shader_errors"), ShaderErrors) && ShaderErrors)
		{
			TestEqual(TEXT("no shader errors from the collection reference"), ShaderErrors->Num(), 0);
		}
	}

	const FGuid StateBefore = Collection->StateId;

	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	TestNotNull(TEXT("editor world is available"), World);
	UMaterialParameterCollectionInstance* CollectionInstance =
		World ? World->GetParameterCollectionInstance(Collection) : nullptr;
	TestNotNull(TEXT("world collection instance exists after create"), CollectionInstance);
	if (CollectionInstance)
	{
		FLinearColor InitialTint = FLinearColor::Black;
		CollectionInstance->GetVectorParameterValue(TEXT("Tint"), InitialTint);
		TestTrue(TEXT("world instance reads the seeded tint"),
			InitialTint.R > 0.99f && InitialTint.G < 0.01f && InitialTint.B < 0.01f);
	}

	TSharedPtr<FJsonObject> SetValueParams = MakeShared<FJsonObject>();
	SetValueParams->SetStringField(TEXT("asset_path"), Fixture.CollectionPath);
	SetValueParams->SetStringField(TEXT("parameter_name"), TEXT("Tint"));
	TArray<TSharedPtr<FJsonValue>> NewTint;
	NewTint.Add(MakeShared<FJsonValueNumber>(0.0));
	NewTint.Add(MakeShared<FJsonValueNumber>(1.0));
	NewTint.Add(MakeShared<FJsonValueNumber>(0.0));
	NewTint.Add(MakeShared<FJsonValueNumber>(1.0));
	SetValueParams->SetArrayField(TEXT("value"), NewTint);
	const FCortexCommandResult SetValue = Handler.Execute(TEXT("set_collection_parameter"), SetValueParams);
	TestTrue(TEXT("set_collection_parameter succeeds"), SetValue.bSuccess);

	if (CollectionInstance)
	{
		FLinearColor UpdatedTint = FLinearColor::Black;
		CollectionInstance->GetVectorParameterValue(TEXT("Tint"), UpdatedTint);
		TestTrue(TEXT("world instance reads the new value without reinstancing"),
			UpdatedTint.G > 0.99f && UpdatedTint.R < 0.01f && UpdatedTint.B < 0.01f);
	}

	TestEqual(TEXT("a value change does not regenerate the collection StateId"), Collection->StateId, StateBefore);

	// Refusals must not leave the collection inside a pending edit: a later value write still works.
	TSharedPtr<FJsonObject> MissingSet = MakeShared<FJsonObject>();
	MissingSet->SetStringField(TEXT("asset_path"), Fixture.CollectionPath);
	MissingSet->SetStringField(TEXT("parameter_name"), TEXT("Missing"));
	MissingSet->SetNumberField(TEXT("value"), 1.0);
	const FCortexCommandResult MissingSetResult = Handler.Execute(TEXT("set_collection_parameter"), MissingSet);
	TestFalse(TEXT("missing parameter set is refused"), MissingSetResult.bSuccess);

	TSharedPtr<FJsonObject> MissingRemove = MakeShared<FJsonObject>();
	MissingRemove->SetStringField(TEXT("asset_path"), Fixture.CollectionPath);
	MissingRemove->SetStringField(TEXT("parameter_name"), TEXT("Missing"));
	const FCortexCommandResult MissingRemoveResult = Handler.Execute(TEXT("remove_collection_parameter"), MissingRemove);
	TestFalse(TEXT("missing parameter removal is refused"), MissingRemoveResult.bSuccess);

	TSharedPtr<FJsonObject> BadTypeAdd = MakeShared<FJsonObject>();
	BadTypeAdd->SetStringField(TEXT("asset_path"), Fixture.CollectionPath);
	BadTypeAdd->SetStringField(TEXT("parameter_name"), TEXT("Broken"));
	BadTypeAdd->SetStringField(TEXT("parameter_type"), TEXT("not_a_type"));
	BadTypeAdd->SetNumberField(TEXT("default_value"), 1.0);
	const FCortexCommandResult BadTypeAddResult = Handler.Execute(TEXT("add_collection_parameter"), BadTypeAdd);
	TestFalse(TEXT("unknown parameter type is refused"), BadTypeAddResult.bSuccess);

	const FCortexCommandResult SetAfterRefusals = Handler.Execute(TEXT("set_collection_parameter"), SetValueParams);
	TestTrue(TEXT("collection remains writable after refusals"), SetAfterRefusals.bSuccess);

	// A scalar and a vector may share a name through add_collection_parameter. A value whose shape
	// matches neither must be refused, never indexed as an array.
	auto AddParameter = [&Handler, &Fixture](const TCHAR* Type, const TSharedPtr<FJsonValue>& DefaultValue)
	{
		TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
		AddParams->SetStringField(TEXT("asset_path"), Fixture.CollectionPath);
		AddParams->SetStringField(TEXT("parameter_name"), TEXT("Dup"));
		AddParams->SetStringField(TEXT("parameter_type"), Type);
		AddParams->SetField(TEXT("default_value"), DefaultValue);
		return Handler.Execute(TEXT("add_collection_parameter"), AddParams);
	};
	TestTrue(TEXT("duplicate-name scalar is added"),
		AddParameter(TEXT("scalar"), MakeShared<FJsonValueNumber>(1.0)).bSuccess);
	TArray<TSharedPtr<FJsonValue>> DupVector;
	DupVector.Add(MakeShared<FJsonValueNumber>(0.0));
	DupVector.Add(MakeShared<FJsonValueNumber>(0.0));
	DupVector.Add(MakeShared<FJsonValueNumber>(0.0));
	DupVector.Add(MakeShared<FJsonValueNumber>(1.0));
	TestTrue(TEXT("duplicate-name vector is added"),
		AddParameter(TEXT("vector"), MakeShared<FJsonValueArray>(DupVector)).bSuccess);

	auto SetDup = [&Handler, &Fixture](const TSharedPtr<FJsonValue>& Value)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Fixture.CollectionPath);
		Params->SetStringField(TEXT("parameter_name"), TEXT("Dup"));
		Params->SetField(TEXT("value"), Value);
		return Handler.Execute(TEXT("set_collection_parameter"), Params);
	};

	const FCortexCommandResult DupString = SetDup(MakeShared<FJsonValueString>(TEXT("oops")));
	TestFalse(TEXT("a string value is refused for a scalar/vector name pair"), DupString.bSuccess);
	TestEqual(TEXT("string shape refusal is INVALID_PARAMETER"),
		DupString.ErrorCode, CortexErrorCodes::InvalidParameter);

	TArray<TSharedPtr<FJsonValue>> ShortVector;
	ShortVector.Add(MakeShared<FJsonValueNumber>(1.0));
	ShortVector.Add(MakeShared<FJsonValueNumber>(2.0));
	const FCortexCommandResult DupShort = SetDup(MakeShared<FJsonValueArray>(ShortVector));
	TestFalse(TEXT("a short array is refused instead of indexed"), DupShort.bSuccess);
	TestEqual(TEXT("short array refusal is INVALID_PARAMETER"),
		DupShort.ErrorCode, CortexErrorCodes::InvalidParameter);

	TestTrue(TEXT("a number still sets the scalar member"), SetDup(MakeShared<FJsonValueNumber>(2.0)).bSuccess);
	TestTrue(TEXT("a four-component array still sets the vector member"),
		SetDup(MakeShared<FJsonValueArray>(DupVector)).bSuccess);

	return true;
}
