#include "Misc/AutomationTest.h"
#include "CortexMaterialCommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/Guid.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceConstant.h"

namespace
{
	bool AddMaterialParameterNode(
		FCortexMaterialCommandHandler& Handler,
		const FString& MaterialPath,
		const TCHAR* ExpressionClass,
		const TCHAR* ParameterName,
		const TCHAR* MaterialInput)
	{
		TSharedPtr<FJsonObject> AddParams = MakeShared<FJsonObject>();
		AddParams->SetStringField(TEXT("asset_path"), MaterialPath);
		AddParams->SetStringField(TEXT("expression_class"), ExpressionClass);
		const FCortexCommandResult AddResult = Handler.Execute(TEXT("add_node"), AddParams);
		if (!AddResult.bSuccess || !AddResult.Data.IsValid())
		{
			return false;
		}

		FString NodeId;
		if (!AddResult.Data->TryGetStringField(TEXT("node_id"), NodeId))
		{
			return false;
		}

		TSharedPtr<FJsonObject> NameParams = MakeShared<FJsonObject>();
		NameParams->SetStringField(TEXT("asset_path"), MaterialPath);
		NameParams->SetStringField(TEXT("node_id"), NodeId);
		NameParams->SetStringField(TEXT("property_name"), TEXT("ParameterName"));
		NameParams->SetStringField(TEXT("value"), ParameterName);
		if (!Handler.Execute(TEXT("set_node_property"), NameParams).bSuccess)
		{
			return false;
		}

		TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
		ConnectParams->SetStringField(TEXT("asset_path"), MaterialPath);
		ConnectParams->SetStringField(TEXT("source_node"), NodeId);
		ConnectParams->SetNumberField(TEXT("source_output"), 0);
		ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
		ConnectParams->SetStringField(TEXT("target_input"), MaterialInput);
		return Handler.Execute(TEXT("connect"), ConnectParams).bSuccess;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialListParamsTest,
	"Cortex.Material.Param.ListParameters",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialListParamsTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestParams_%s"), *Suffix);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_Params_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *Dir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), Dir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	// List parameters
	TSharedPtr<FJsonObject> ListParams = MakeShared<FJsonObject>();
	ListParams->SetStringField(TEXT("asset_path"), MatPath);
	FCortexCommandResult Result = Handler.Execute(TEXT("list_parameters"), ListParams);

	TestTrue(TEXT("list_parameters should succeed"), Result.bSuccess);

	if (Result.Data.IsValid())
	{
		const TSharedPtr<FJsonObject>* ParametersObj = nullptr;
		TestTrue(TEXT("Should have parameters object"),
			Result.Data->TryGetObjectField(TEXT("parameters"), ParametersObj));

		if (ParametersObj && (*ParametersObj).IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* ScalarParams = nullptr;
			TestTrue(TEXT("Should have scalar array"),
				(*ParametersObj)->TryGetArrayField(TEXT("scalar"), ScalarParams));

			const TArray<TSharedPtr<FJsonValue>>* VectorParams = nullptr;
			TestTrue(TEXT("Should have vector array"),
				(*ParametersObj)->TryGetArrayField(TEXT("vector"), VectorParams));

			const TArray<TSharedPtr<FJsonValue>>* TextureParams = nullptr;
			TestTrue(TEXT("Should have texture array"),
				(*ParametersObj)->TryGetArrayField(TEXT("texture"), TextureParams));
		}
	}

	// Cleanup
	UObject* MatAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (MatAsset) MatAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialGetParamNotFoundTest,
	"Cortex.Material.Param.GetParameter.NotFound",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialGetParamNotFoundTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestGetParam_%s"), *Suffix);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_GetParam_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *Dir, *MatName);

	FCortexMaterialCommandHandler Handler;

	// Create material
	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), Dir);
	CreateParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), CreateParams);

	// Get non-existent parameter
	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), MatPath);
	GetParams->SetStringField(TEXT("parameter_name"), TEXT("NonExistentParam"));
	FCortexCommandResult Result = Handler.Execute(TEXT("get_parameter"), GetParams);

	TestFalse(TEXT("Should fail for non-existent parameter"), Result.bSuccess);
	TestEqual(TEXT("Error should be PARAMETER_NOT_FOUND"),
		Result.ErrorCode, CortexErrorCodes::ParameterNotFound);

	// Cleanup
	UObject* MatAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (MatAsset) MatAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialSetParamTest,
	"Cortex.Material.Param.SetParameter",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialSetParamTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestSetParent_%s"), *Suffix);
	const FString InstName = FString::Printf(TEXT("MI_TestSet_%s"), *Suffix);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_Set_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *Dir, *MatName);
	const FString InstPath = FString::Printf(TEXT("%s/%s"), *Dir, *InstName);

	FCortexMaterialCommandHandler Handler;

	// Create material + instance
	TSharedPtr<FJsonObject> MatParams = MakeShared<FJsonObject>();
	MatParams->SetStringField(TEXT("asset_path"), Dir);
	MatParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), MatParams);
	TestTrue(TEXT("scalar parameter node added"),
		AddMaterialParameterNode(Handler, MatPath,
			TEXT("MaterialExpressionScalarParameter"), TEXT("TestScalar"), TEXT("Roughness")));

	TSharedPtr<FJsonObject> InstParams = MakeShared<FJsonObject>();
	InstParams->SetStringField(TEXT("asset_path"), Dir);
	InstParams->SetStringField(TEXT("name"), InstName);
	InstParams->SetStringField(TEXT("parent_material"), MatPath);
	Handler.Execute(TEXT("create_instance"), InstParams);

	// Set a scalar parameter that exists on the parent material.
	TSharedPtr<FJsonObject> SetParams = MakeShared<FJsonObject>();
	SetParams->SetStringField(TEXT("asset_path"), InstPath);
	SetParams->SetStringField(TEXT("parameter_name"), TEXT("TestScalar"));
	SetParams->SetStringField(TEXT("parameter_type"), TEXT("scalar"));
	SetParams->SetNumberField(TEXT("value"), 0.5);
	FCortexCommandResult Result = Handler.Execute(TEXT("set_parameter"), SetParams);

	TestTrue(TEXT("set_parameter should succeed"), Result.bSuccess);

	// Cleanup
	UObject* InstAsset = LoadObject<UMaterialInstanceConstant>(nullptr, *InstPath);
	if (InstAsset) InstAsset->MarkAsGarbage();
	UObject* MatAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (MatAsset) MatAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialSetParamsBatchTest,
	"Cortex.Material.Param.SetParameters.Basic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialSetParamsBatchTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestBatchParent_%s"), *Suffix);
	const FString InstName = FString::Printf(TEXT("MI_TestBatch_%s"), *Suffix);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_Batch_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *Dir, *MatName);
	const FString InstPath = FString::Printf(TEXT("%s/%s"), *Dir, *InstName);

	FCortexMaterialCommandHandler Handler;

	// Create material + instance
	TSharedPtr<FJsonObject> MatParams = MakeShared<FJsonObject>();
	MatParams->SetStringField(TEXT("asset_path"), Dir);
	MatParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), MatParams);
	TestTrue(TEXT("scalar parameter node added"),
		AddMaterialParameterNode(Handler, MatPath,
			TEXT("MaterialExpressionScalarParameter"), TEXT("TestScalar"), TEXT("Roughness")));

	TSharedPtr<FJsonObject> InstParams = MakeShared<FJsonObject>();
	InstParams->SetStringField(TEXT("asset_path"), Dir);
	InstParams->SetStringField(TEXT("name"), InstName);
	InstParams->SetStringField(TEXT("parent_material"), MatPath);
	Handler.Execute(TEXT("create_instance"), InstParams);

	// Set multiple parameters in batch
	TArray<TSharedPtr<FJsonValue>> ParamsArray;

	TSharedRef<FJsonObject> Param1 = MakeShared<FJsonObject>();
	Param1->SetStringField(TEXT("parameter_name"), TEXT("TestScalar"));
	Param1->SetStringField(TEXT("parameter_type"), TEXT("scalar"));
	Param1->SetNumberField(TEXT("value"), 0.75);
	ParamsArray.Add(MakeShared<FJsonValueObject>(Param1));

	TSharedPtr<FJsonObject> SetParams = MakeShared<FJsonObject>();
	SetParams->SetStringField(TEXT("asset_path"), InstPath);
	SetParams->SetArrayField(TEXT("parameters"), ParamsArray);
	FCortexCommandResult Result = Handler.Execute(TEXT("set_parameters"), SetParams);

	TestTrue(TEXT("set_parameters should succeed"), Result.bSuccess);

	// Cleanup
	UObject* InstAsset = LoadObject<UMaterialInstanceConstant>(nullptr, *InstPath);
	if (InstAsset) InstAsset->MarkAsGarbage();
	UObject* MatAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (MatAsset) MatAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialSetParamsVectorObjectTest,
	"Cortex.Material.Param.SetParameters.VectorObject",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialSetParamsVectorObjectTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestVectorParent_%s"), *Suffix);
	const FString InstName = FString::Printf(TEXT("MI_TestVector_%s"), *Suffix);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_Vector_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *Dir, *MatName);
	const FString InstPath = FString::Printf(TEXT("%s/%s"), *Dir, *InstName);

	FCortexMaterialCommandHandler Handler;

	TSharedPtr<FJsonObject> MatParams = MakeShared<FJsonObject>();
	MatParams->SetStringField(TEXT("asset_path"), Dir);
	MatParams->SetStringField(TEXT("name"), MatName);
	Handler.Execute(TEXT("create_material"), MatParams);
	TestTrue(TEXT("vector parameter node added"),
		AddMaterialParameterNode(Handler, MatPath,
			TEXT("MaterialExpressionVectorParameter"), TEXT("TestColor"), TEXT("BaseColor")));

	TSharedPtr<FJsonObject> InstParams = MakeShared<FJsonObject>();
	InstParams->SetStringField(TEXT("asset_path"), Dir);
	InstParams->SetStringField(TEXT("name"), InstName);
	InstParams->SetStringField(TEXT("parent_material"), MatPath);
	Handler.Execute(TEXT("create_instance"), InstParams);

	TSharedRef<FJsonObject> VectorValue = MakeShared<FJsonObject>();
	VectorValue->SetNumberField(TEXT("R"), 1.0);
	VectorValue->SetNumberField(TEXT("G"), 0.0);
	VectorValue->SetNumberField(TEXT("B"), 0.0);
	VectorValue->SetNumberField(TEXT("A"), 1.0);

	TArray<TSharedPtr<FJsonValue>> ParamsArray;
	TSharedRef<FJsonObject> VectorParam = MakeShared<FJsonObject>();
	VectorParam->SetStringField(TEXT("parameter_name"), TEXT("TestColor"));
	VectorParam->SetStringField(TEXT("parameter_type"), TEXT("vector"));
	VectorParam->SetObjectField(TEXT("value"), VectorValue);
	ParamsArray.Add(MakeShared<FJsonValueObject>(VectorParam));

	TSharedPtr<FJsonObject> SetParams = MakeShared<FJsonObject>();
	SetParams->SetStringField(TEXT("asset_path"), InstPath);
	SetParams->SetArrayField(TEXT("parameters"), ParamsArray);

	FCortexCommandResult SetResult = Handler.Execute(TEXT("set_parameters"), SetParams);
	TestTrue(TEXT("set_parameters should succeed for vector object values"), SetResult.bSuccess);

	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), InstPath);
	FCortexCommandResult GetResult = Handler.Execute(TEXT("get_instance"), GetParams);

	TestTrue(TEXT("get_instance should succeed"), GetResult.bSuccess);

	if (GetResult.Data.IsValid())
	{
		const TSharedPtr<FJsonObject>* Overrides = nullptr;
		TestTrue(TEXT("Should include overrides"), GetResult.Data->TryGetObjectField(TEXT("overrides"), Overrides));

		if (Overrides && (*Overrides).IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* VectorOverrides = nullptr;
			TestTrue(TEXT("Should include vector overrides"), (*Overrides)->TryGetArrayField(TEXT("vector"), VectorOverrides));

			bool bFoundTestColor = false;
			if (VectorOverrides != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& EntryValue : *VectorOverrides)
				{
					const TSharedPtr<FJsonObject>* Entry = nullptr;
					if (!EntryValue->TryGetObject(Entry) || Entry == nullptr || !(*Entry).IsValid())
					{
						continue;
					}

					FString ParamName;
					if ((*Entry)->TryGetStringField(TEXT("name"), ParamName) && ParamName == TEXT("TestColor"))
					{
						bFoundTestColor = true;
						break;
					}
				}
			}

			TestTrue(TEXT("Vector override should be persisted"), bFoundTestColor);
		}
	}

	UObject* InstAsset = LoadObject<UMaterialInstanceConstant>(nullptr, *InstPath);
	if (InstAsset) InstAsset->MarkAsGarbage();
	UObject* MatAsset = LoadObject<UMaterial>(nullptr, *MatPath);
	if (MatAsset) MatAsset->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialSetParameterMissingValueTest,
	"Cortex.Material.Param.SetParameterMissingValue",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialSetParameterMissingValueTest::RunTest(const FString& Parameters)
{
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MatName = FString::Printf(TEXT("M_TestMissingValue_%s"), *Suffix);
	const FString InstName = FString::Printf(TEXT("MI_TestMissingValue_%s"), *Suffix);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/CortexMatTest_MissingValue_%s"), *Suffix);
	const FString MatPath = FString::Printf(TEXT("%s/%s"), *Dir, *MatName);
	const FString InstPath = FString::Printf(TEXT("%s/%s"), *Dir, *InstName);

	FCortexMaterialCommandHandler Handler;

	TSharedPtr<FJsonObject> MatParams = MakeShared<FJsonObject>();
	MatParams->SetStringField(TEXT("asset_path"), Dir);
	MatParams->SetStringField(TEXT("name"), MatName);
	TestTrue(TEXT("create_material succeeds"), Handler.Execute(TEXT("create_material"), MatParams).bSuccess);
	TestTrue(TEXT("scalar parameter node added"),
		AddMaterialParameterNode(Handler, MatPath,
			TEXT("MaterialExpressionScalarParameter"), TEXT("TestScalar"), TEXT("Roughness")));
	TestTrue(TEXT("vector parameter node added"),
		AddMaterialParameterNode(Handler, MatPath,
			TEXT("MaterialExpressionVectorParameter"), TEXT("TestColor"), TEXT("BaseColor")));
	TestTrue(TEXT("texture parameter node added"),
		AddMaterialParameterNode(Handler, MatPath,
			TEXT("MaterialExpressionTextureSampleParameter2D"), TEXT("TestTexture"), TEXT("EmissiveColor")));

	TSharedPtr<FJsonObject> InstParams = MakeShared<FJsonObject>();
	InstParams->SetStringField(TEXT("asset_path"), Dir);
	InstParams->SetStringField(TEXT("name"), InstName);
	InstParams->SetStringField(TEXT("parent_material"), MatPath);
	TestTrue(TEXT("create_instance succeeds"), Handler.Execute(TEXT("create_instance"), InstParams).bSuccess);

	// 'value' is a required parameter of set_parameter, so never supplying it is a missing field for
	// every parameter type, not an invalid parameter.
	const auto ExpectMissingValue = [this, &Handler, &InstPath](const TCHAR* ParameterType, const TCHAR* ParameterName)
	{
		TSharedPtr<FJsonObject> SetParams = MakeShared<FJsonObject>();
		SetParams->SetStringField(TEXT("asset_path"), InstPath);
		SetParams->SetStringField(TEXT("parameter_name"), ParameterName);
		SetParams->SetStringField(TEXT("parameter_type"), ParameterType);
		const FCortexCommandResult Result = Handler.Execute(TEXT("set_parameter"), SetParams);
		TestFalse(*FString::Printf(TEXT("%s set_parameter without value is refused"), ParameterType), Result.bSuccess);
		TestEqual(*FString::Printf(TEXT("%s set_parameter without value uses INVALID_FIELD"), ParameterType),
			Result.ErrorCode, CortexErrorCodes::InvalidField);
	};

	ExpectMissingValue(TEXT("scalar"), TEXT("TestScalar"));
	ExpectMissingValue(TEXT("vector"), TEXT("TestColor"));
	ExpectMissingValue(TEXT("texture"), TEXT("TestTexture"));

	// The refusals changed nothing: the instance recorded no overrides.
	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), InstPath);
	const FCortexCommandResult GetResult = Handler.Execute(TEXT("get_instance"), GetParams);
	const TSharedPtr<FJsonObject>* Overrides = nullptr;
	if (TestTrue(TEXT("get_instance reports overrides"),
		GetResult.Data.IsValid() && GetResult.Data->TryGetObjectField(TEXT("overrides"), Overrides)))
	{
		const TCHAR* const Categories[] = { TEXT("scalar"), TEXT("vector"), TEXT("texture") };
		for (const TCHAR* Category : Categories)
		{
			const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
			const int32 Count = ((*Overrides)->TryGetArrayField(Category, Entries) && Entries != nullptr) ? Entries->Num() : 0;
			TestEqual(*FString::Printf(TEXT("a refused %s write records no override"), Category), Count, 0);
		}
	}

	// A supplied value still writes.
	TSharedPtr<FJsonObject> ValidParams = MakeShared<FJsonObject>();
	ValidParams->SetStringField(TEXT("asset_path"), InstPath);
	ValidParams->SetStringField(TEXT("parameter_name"), TEXT("TestScalar"));
	ValidParams->SetStringField(TEXT("parameter_type"), TEXT("scalar"));
	ValidParams->SetNumberField(TEXT("value"), 0.25);
	TestTrue(TEXT("set_parameter with a supplied value succeeds"), Handler.Execute(TEXT("set_parameter"), ValidParams).bSuccess);

	UObject* InstAsset2 = LoadObject<UMaterialInstanceConstant>(nullptr, *InstPath);
	if (InstAsset2) InstAsset2->MarkAsGarbage();
	UObject* MatAsset2 = LoadObject<UMaterial>(nullptr, *MatPath);
	if (MatAsset2) MatAsset2->MarkAsGarbage();

	return true;
}
