#include "Misc/AutomationTest.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexMaterialCommandHandler.h"
#include "CortexTypes.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Materials/Material.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialInstanceConstant.h"
#include "UObject/Package.h"
#include "HAL/FileManager.h"

namespace
{
/**
 * Issue-371 compile fixture: a directory holding a material (optionally with a graph) plus an
 * instance, removed with its directory on destruction.
 */
struct FCortexMaterialCompileFixture
{
	FString Dir;
	FString MaterialPath;
	FString InstancePath;

	explicit FCortexMaterialCompileFixture(const TCHAR* Prefix)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
		Dir = FString::Printf(TEXT("/Game/Temp/CortexMatCompile_%s_%s"), Prefix, *Suffix);
		MaterialPath = FString::Printf(TEXT("%s/M_Compile_%s"), *Dir, *Suffix);
		InstancePath = FString::Printf(TEXT("%s/MI_Compile_%s"), *Dir, *Suffix);
	}

	FString MaterialObjectPath() const
	{
		return FString::Printf(TEXT("%s.%s"), *MaterialPath, *FPackageName::GetShortName(MaterialPath));
	}

	FString InstanceObjectPath() const
	{
		return FString::Printf(TEXT("%s.%s"), *InstancePath, *FPackageName::GetShortName(InstancePath));
	}

	void Cleanup() const
	{
		TArray<UObject*> Assets;
		if (UMaterialInstanceConstant* Instance =
			FindObject<UMaterialInstanceConstant>(nullptr, *InstanceObjectPath()))
		{
			Assets.Add(Instance);
		}
		if (UMaterial* Material = FindObject<UMaterial>(nullptr, *MaterialObjectPath()))
		{
			Assets.Add(Material);
		}
		if (Assets.Num() > 0)
		{
			FCortexEditorUtils::DeleteLoadedAssets(Assets);
		}
		IFileManager::Get().DeleteDirectory(
			*FPackageName::LongPackageNameToFilename(Dir), false, true);
	}

	~FCortexMaterialCompileFixture()
	{
		Cleanup();
	}
};

TSharedPtr<FJsonObject> MakeCompileParams(const FString& AssetPath, bool bAddExtraField = false)
{
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("asset_path"), AssetPath);
	if (bAddExtraField)
	{
		Params->SetBoolField(TEXT("not_a_compile_param"), true);
	}
	return Params;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialCompileMaterialAndInstanceTest,
	"Cortex.Material.Compile.MaterialAndInstance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialCompileMaterialAndInstanceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexCommandRouter Router;
	Router.RegisterDomain(
		TEXT("material"), TEXT("Cortex Material"), TEXT("1.0.1"), MakeShared<FCortexMaterialCommandHandler>());

	FCortexMaterialCompileFixture Fixture(TEXT("Graph"));

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateParams->SetStringField(TEXT("name"), FPackageName::GetShortName(Fixture.MaterialPath));
	const FCortexCommandResult CreateResult = Router.Execute(TEXT("material.create_material"), CreateParams);
	TestTrue(TEXT("create_material succeeds"), CreateResult.bSuccess);

	TSharedPtr<FJsonObject> AddConstantParams = MakeShared<FJsonObject>();
	AddConstantParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	AddConstantParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionConstant3Vector"));
	const FCortexCommandResult AddConstant = Router.Execute(TEXT("material.add_node"), AddConstantParams);
	TestTrue(TEXT("Constant3Vector node is added"), AddConstant.bSuccess);

	FString ConstantNodeId;
	if (AddConstant.Data.IsValid())
	{
		AddConstant.Data->TryGetStringField(TEXT("node_id"), ConstantNodeId);
	}
	TestFalse(TEXT("Constant3Vector node id is returned"), ConstantNodeId.IsEmpty());

	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	ConnectParams->SetStringField(TEXT("source_node"), ConstantNodeId);
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("BaseColor"));
	const FCortexCommandResult ConnectResult = Router.Execute(TEXT("material.connect"), ConnectParams);
	TestTrue(TEXT("Constant connects to BaseColor"), ConnectResult.bSuccess);

	const FCortexCommandResult Compile = Router.Execute(
		TEXT("material.compile"), MakeCompileParams(Fixture.MaterialPath));
	TestTrue(TEXT("compile succeeds for a material"), Compile.bSuccess);
	if (!Compile.Data.IsValid())
	{
		return false;
	}

	FString AssetKind;
	FString CompileStatus;
	FString Platform;
	FString Quality;
	Compile.Data->TryGetStringField(TEXT("asset_kind"), AssetKind);
	Compile.Data->TryGetStringField(TEXT("compile_status"), CompileStatus);
	Compile.Data->TryGetStringField(TEXT("platform"), Platform);
	Compile.Data->TryGetStringField(TEXT("quality"), Quality);
	TestEqual(TEXT("material compile reports material kind"), AssetKind, FString(TEXT("material")));
	TestEqual(TEXT("material compile_status is compiled"), CompileStatus, FString(TEXT("compiled")));
	TestFalse(TEXT("compile platform is reported"), Platform.IsEmpty());
	TestFalse(TEXT("compile quality is reported"), Quality.IsEmpty());

	const TArray<TSharedPtr<FJsonValue>>* MaterialErrors = nullptr;
	TestTrue(TEXT("compile reports shader_errors on a material"),
		Compile.Data->TryGetArrayField(TEXT("shader_errors"), MaterialErrors) && MaterialErrors);
	if (MaterialErrors)
	{
		for (const TSharedPtr<FJsonValue>& ErrorValue : *MaterialErrors)
		{
			FString ErrorText;
			if (ErrorValue.IsValid() && ErrorValue->TryGetString(ErrorText))
			{
				AddInfo(FString::Printf(TEXT("unexpected shader error: %s"), *ErrorText));
			}
		}
		TestEqual(TEXT("compiled material has no shader errors"), MaterialErrors->Num(), 0);
	}

	double TimingMs = -1.0;
	TestTrue(TEXT("compile reports timing_ms"), Compile.Data->TryGetNumberField(TEXT("timing_ms"), TimingMs));
	TestTrue(TEXT("compile timing is non-negative"), TimingMs >= 0.0);

	TSharedPtr<FJsonObject> CreateInstanceParams = MakeShared<FJsonObject>();
	CreateInstanceParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateInstanceParams->SetStringField(TEXT("name"), FPackageName::GetShortName(Fixture.InstancePath));
	CreateInstanceParams->SetStringField(TEXT("parent_material"), Fixture.MaterialPath);
	const FCortexCommandResult CreateInstanceResult =
		Router.Execute(TEXT("material.create_instance"), CreateInstanceParams);
	TestTrue(TEXT("create_instance succeeds"), CreateInstanceResult.bSuccess);

	const FCortexCommandResult InstanceCompile = Router.Execute(
		TEXT("material.compile"), MakeCompileParams(Fixture.InstancePath));
	TestTrue(TEXT("compile succeeds for a material instance"), InstanceCompile.bSuccess);
	TestTrue(TEXT("instance compile returns data"), InstanceCompile.Data.IsValid());
	if (InstanceCompile.Data.IsValid())
	{
		FString InstanceKind;
		FString InstanceStatus;
		InstanceCompile.Data->TryGetStringField(TEXT("asset_kind"), InstanceKind);
		InstanceCompile.Data->TryGetStringField(TEXT("compile_status"), InstanceStatus);
		TestEqual(TEXT("instance compile reports material_instance kind"),
			InstanceKind, FString(TEXT("material_instance")));
		TestEqual(TEXT("instance compile_status is compiled"),
			InstanceStatus, FString(TEXT("compiled")));
	}

	TSharedPtr<FJsonObject> DisconnectParams = MakeShared<FJsonObject>();
	DisconnectParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	DisconnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	DisconnectParams->SetStringField(TEXT("target_input"), TEXT("BaseColor"));
	const FCortexCommandResult DisconnectResult =
		Router.Execute(TEXT("material.disconnect"), DisconnectParams);
	TestTrue(TEXT("BaseColor disconnect succeeds"), DisconnectResult.bSuccess);

	TSharedPtr<FJsonObject> AddBrokenParams = MakeShared<FJsonObject>();
	AddBrokenParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	AddBrokenParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionTextureSample"));
	const FCortexCommandResult AddBroken = Router.Execute(TEXT("material.add_node"), AddBrokenParams);
	TestTrue(TEXT("textureless sample node is added to the parent"), AddBroken.bSuccess);

	FString BrokenNodeId;
	if (AddBroken.Data.IsValid())
	{
		AddBroken.Data->TryGetStringField(TEXT("node_id"), BrokenNodeId);
	}

	TSharedPtr<FJsonObject> ConnectBrokenParams = MakeShared<FJsonObject>();
	ConnectBrokenParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	ConnectBrokenParams->SetStringField(TEXT("source_node"), BrokenNodeId);
	ConnectBrokenParams->SetNumberField(TEXT("source_output"), 0);
	ConnectBrokenParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectBrokenParams->SetStringField(TEXT("target_input"), TEXT("BaseColor"));
	const FCortexCommandResult ConnectBrokenResult =
		Router.Execute(TEXT("material.connect"), ConnectBrokenParams);
	TestTrue(TEXT("textureless sample connects to BaseColor"), ConnectBrokenResult.bSuccess);

	const FCortexCommandResult InstanceRecompile = Router.Execute(
		TEXT("material.compile"), MakeCompileParams(Fixture.InstancePath));
	TestTrue(TEXT("instance compile still answers after a parent change"), InstanceRecompile.bSuccess);
	TestTrue(TEXT("instance recompile returns data"), InstanceRecompile.Data.IsValid());
	if (InstanceRecompile.Data.IsValid())
	{
		FString BrokenStatus;
		InstanceRecompile.Data->TryGetStringField(TEXT("compile_status"), BrokenStatus);
		TestEqual(TEXT("instance compile reflects the broken parent shader"),
			BrokenStatus, FString(TEXT("failed")));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialCompileRefusalTest,
	"Cortex.Material.Compile.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialCompileRefusalTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexCommandRouter Router;
	Router.RegisterDomain(
		TEXT("material"), TEXT("Cortex Material"), TEXT("1.0.1"), MakeShared<FCortexMaterialCommandHandler>());

	FCortexMaterialCompileFixture Fixture(TEXT("Refusal"));

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateParams->SetStringField(TEXT("name"), FPackageName::GetShortName(Fixture.MaterialPath));
	Router.Execute(TEXT("material.create_material"), CreateParams);

	const FCortexCommandResult MissingPath =
		Router.Execute(TEXT("material.compile"), MakeShared<FJsonObject>());
	TestFalse(TEXT("compile without asset_path is refused"), MissingPath.bSuccess);
	TestEqual(TEXT("missing asset_path is INVALID_FIELD"),
		MissingPath.ErrorCode, CortexErrorCodes::InvalidField);

	const FCortexCommandResult UnknownParam = Router.Execute(
		TEXT("material.compile"), MakeCompileParams(Fixture.MaterialPath, true));
	TestFalse(TEXT("compile with an undeclared param is refused"), UnknownParam.bSuccess);
	TestEqual(TEXT("undeclared param is INVALID_FIELD"),
		UnknownParam.ErrorCode, CortexErrorCodes::InvalidField);

	const FCortexCommandResult UnknownAsset = Router.Execute(
		TEXT("material.compile"), MakeCompileParams(Fixture.Dir + TEXT("/M_DoesNotExist")));
	TestFalse(TEXT("compile of a missing asset is refused"), UnknownAsset.bSuccess);
	TestEqual(TEXT("missing asset is MATERIAL_NOT_FOUND"),
		UnknownAsset.ErrorCode, CortexErrorCodes::MaterialNotFound);

	// A compile inside a batch can read a shader map keyed before the batch's deferred
	// PostEditChange, so the command refuses batch execution instead of reporting stale shaders.
	TSharedPtr<FJsonObject> BatchCompileCommand = MakeShared<FJsonObject>();
	BatchCompileCommand->SetStringField(TEXT("command"), TEXT("material.compile"));
	BatchCompileCommand->SetObjectField(TEXT("params"), MakeCompileParams(Fixture.MaterialPath));
	TArray<TSharedPtr<FJsonValue>> BatchCommands;
	BatchCommands.Add(MakeShared<FJsonValueObject>(BatchCompileCommand));
	TSharedPtr<FJsonObject> BatchParams = MakeShared<FJsonObject>();
	BatchParams->SetBoolField(TEXT("stop_on_error"), true);
	BatchParams->SetArrayField(TEXT("commands"), BatchCommands);
	const FCortexCommandResult BatchCompile = Router.Execute(TEXT("batch"), BatchParams);
	TestTrue(TEXT("batch transport answers for a refused inner compile"), BatchCompile.bSuccess);
	if (BatchCompile.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* BatchResults = nullptr;
		TestTrue(TEXT("batch reports a result for the compile step"),
			BatchCompile.Data->TryGetArrayField(TEXT("results"), BatchResults) && BatchResults);
		if (BatchResults && BatchResults->Num() == 1)
		{
			const TSharedPtr<FJsonObject>* Entry = nullptr;
			if ((*BatchResults)[0].IsValid() && (*BatchResults)[0]->TryGetObject(Entry) && Entry)
			{
				bool bStepSuccess = true;
				FString StepCode;
				(*Entry)->TryGetBoolField(TEXT("success"), bStepSuccess);
				(*Entry)->TryGetStringField(TEXT("error_code"), StepCode);
				TestFalse(TEXT("compile inside a batch is refused"), bStepSuccess);
				TestEqual(TEXT("batch compile refusal is INVALID_OPERATION"),
					StepCode, CortexErrorCodes::InvalidOperation);
			}
		}
	}

	// A chain whose instances never reach a base material must be refused, not compiled as the
	// engine's default surface fallback.
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString MiddlePath = FString::Printf(TEXT("%s/MI_CompileMiddle_%s"), *Fixture.Dir, *Suffix);
	const FString ChildPath = FString::Printf(TEXT("%s/MI_CompileChild_%s"), *Fixture.Dir, *Suffix);

	TSharedPtr<FJsonObject> CreateMiddleParams = MakeShared<FJsonObject>();
	CreateMiddleParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateMiddleParams->SetStringField(TEXT("name"), FPackageName::GetShortName(MiddlePath));
	CreateMiddleParams->SetStringField(TEXT("parent_material"), Fixture.MaterialPath);
	const FCortexCommandResult CreateMiddle =
		Router.Execute(TEXT("material.create_instance"), CreateMiddleParams);
	TestTrue(TEXT("middle instance is created"), CreateMiddle.bSuccess);

	TSharedPtr<FJsonObject> CreateChildParams = MakeShared<FJsonObject>();
	CreateChildParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateChildParams->SetStringField(TEXT("name"), FPackageName::GetShortName(ChildPath));
	CreateChildParams->SetStringField(TEXT("parent_material"), MiddlePath);
	const FCortexCommandResult CreateChild =
		Router.Execute(TEXT("material.create_instance"), CreateChildParams);
	TestTrue(TEXT("child instance is created"), CreateChild.bSuccess);

	UMaterialInstanceConstant* Middle = FindObject<UMaterialInstanceConstant>(
		nullptr, *FString::Printf(TEXT("%s.%s"), *MiddlePath, *FPackageName::GetShortName(MiddlePath)));
	UMaterialInstanceConstant* Child = FindObject<UMaterialInstanceConstant>(
		nullptr, *FString::Printf(TEXT("%s.%s"), *ChildPath, *FPackageName::GetShortName(ChildPath)));
	TestNotNull(TEXT("middle instance is loaded"), Middle);
	TestNotNull(TEXT("child instance is loaded"), Child);
	if (Middle && Child)
	{
		Middle->Parent = nullptr;
		const FCortexCommandResult OrphanChain =
			Router.Execute(TEXT("material.compile"), MakeCompileParams(ChildPath));
		TestFalse(TEXT("compile of an indirectly parentless instance is refused"), OrphanChain.bSuccess);
		TestEqual(TEXT("orphaned instance chain is INVALID_FIELD"),
			OrphanChain.ErrorCode, CortexErrorCodes::InvalidField);
	}

	TArray<UObject*> OrphanAssets;
	if (Child)
	{
		OrphanAssets.Add(Child);
	}
	if (Middle)
	{
		OrphanAssets.Add(Middle);
	}
	if (OrphanAssets.Num() > 0)
	{
		FCortexEditorUtils::DeleteLoadedAssets(OrphanAssets);
	}

	// A material function is a UMaterialInterface subset that cannot be compiled as a surface.
	const FString FunctionName = FString::Printf(TEXT("MF_Compile_%s"),
		*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8));
	UPackage* FunctionPackage = CreatePackage(*(Fixture.Dir + TEXT("/") + FunctionName));
	UMaterialFunction* Function = NewObject<UMaterialFunction>(
		FunctionPackage, *FunctionName, RF_Public | RF_Standalone | RF_Transactional);

	const FCortexCommandResult FunctionCompile = Router.Execute(
		TEXT("material.compile"), MakeCompileParams(Function->GetPathName()));
	TestFalse(TEXT("compile of a material function is refused"), FunctionCompile.bSuccess);
	TestEqual(TEXT("material function refusal is INVALID_FIELD"),
		FunctionCompile.ErrorCode, CortexErrorCodes::InvalidField);

	Function->MarkAsGarbage();
	FunctionPackage->SetDirtyFlag(false);
	FunctionPackage->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialCompileShaderFailureTest,
	"Cortex.Material.Compile.ShaderFailure",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialCompileShaderFailureTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexCommandRouter Router;
	Router.RegisterDomain(
		TEXT("material"), TEXT("Cortex Material"), TEXT("1.0.1"), MakeShared<FCortexMaterialCommandHandler>());

	FCortexMaterialCompileFixture Fixture(TEXT("Failure"));

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateParams->SetStringField(TEXT("name"), FPackageName::GetShortName(Fixture.MaterialPath));
	Router.Execute(TEXT("material.create_material"), CreateParams);

	// TextureSample without a Texture is a translator-level error ("Missing input texture"), so the
	// failure surfaces from the compile itself instead of from a warning.
	TSharedPtr<FJsonObject> AddTextureParams = MakeShared<FJsonObject>();
	AddTextureParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	AddTextureParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionTextureSample"));
	const FCortexCommandResult AddTexture = Router.Execute(TEXT("material.add_node"), AddTextureParams);
	TestTrue(TEXT("TextureSample node is added"), AddTexture.bSuccess);

	FString TextureNodeId;
	if (AddTexture.Data.IsValid())
	{
		AddTexture.Data->TryGetStringField(TEXT("node_id"), TextureNodeId);
	}

	TSharedPtr<FJsonObject> ConnectParams = MakeShared<FJsonObject>();
	ConnectParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	ConnectParams->SetStringField(TEXT("source_node"), TextureNodeId);
	ConnectParams->SetNumberField(TEXT("source_output"), 0);
	ConnectParams->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectParams->SetStringField(TEXT("target_input"), TEXT("BaseColor"));
	const FCortexCommandResult ConnectResult = Router.Execute(TEXT("material.connect"), ConnectParams);
	TestTrue(TEXT("textureless sample connects to BaseColor"), ConnectResult.bSuccess);

	const FCortexCommandResult Compile = Router.Execute(
		TEXT("material.compile"), MakeCompileParams(Fixture.MaterialPath));
	TestTrue(TEXT("a shader failure is data, not a command error"), Compile.bSuccess);
	if (!Compile.Data.IsValid())
	{
		return false;
	}

	FString CompileStatus;
	Compile.Data->TryGetStringField(TEXT("compile_status"), CompileStatus);
	TestEqual(TEXT("compile_status is failed"), CompileStatus, FString(TEXT("failed")));

	const TArray<TSharedPtr<FJsonValue>>* ShaderErrors = nullptr;
	TestTrue(TEXT("failed compile reports shader_errors"),
		Compile.Data->TryGetArrayField(TEXT("shader_errors"), ShaderErrors) && ShaderErrors);
	if (ShaderErrors)
	{
		TestTrue(TEXT("failed compile reports at least one shader error"), ShaderErrors->Num() > 0);
		bool bMentionsMissingTexture = false;
		for (const TSharedPtr<FJsonValue>& ErrorValue : *ShaderErrors)
		{
			FString ErrorText;
			if (ErrorValue.IsValid() && ErrorValue->TryGetString(ErrorText))
			{
				AddInfo(FString::Printf(TEXT("shader error: %s"), *ErrorText));
				bMentionsMissingTexture |= ErrorText.Contains(TEXT("texture"), ESearchCase::IgnoreCase);
			}
		}
		TestTrue(TEXT("failed compile names the missing texture"), bMentionsMissingTexture);
	}

	return true;
}
