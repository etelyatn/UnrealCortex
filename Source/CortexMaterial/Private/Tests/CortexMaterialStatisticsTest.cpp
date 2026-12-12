#include "Misc/AutomationTest.h"
#include "CortexEditorUtils.h"
#include "CortexMaterialCommandHandler.h"
#include "CortexTypes.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionTextureSample.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialInstanceConstant.h"
#include "MaterialShared.h"
#include "MaterialStatsCommon.h"
#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialStatisticsMaterialTest,
	"Cortex.Material.Statistics.MaterialAndInstance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

namespace
{
/** Issue-377 statistics fixture: a two-node graph with exactly one texture sample. */
struct FIssue377StatsFixture
{
	FString Dir;
	FString MaterialPath;
	FString InstancePath;

	explicit FIssue377StatsFixture(const TCHAR* Prefix)
	{
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
		Dir = FString::Printf(TEXT("/Game/Temp/CortexMatStats_%s_%s"), Prefix, *Suffix);
		MaterialPath = FString::Printf(TEXT("%s/M_Stats_%s"), *Dir, *Suffix);
		InstancePath = FString::Printf(TEXT("%s/MI_Stats_%s"), *Dir, *Suffix);
	}

	FString MaterialObjectPath() const
	{
		return FString::Printf(TEXT("%s.%s"), *MaterialPath, *FPackageName::GetShortName(MaterialPath));
	}

	FString InstanceObjectPath() const
	{
		return FString::Printf(TEXT("%s.%s"), *InstancePath, *FPackageName::GetShortName(InstancePath));
	}

	~FIssue377StatsFixture()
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
};
}

bool FCortexMaterialStatisticsMaterialTest::RunTest(const FString& Parameters)
{
	FCortexMaterialCommandHandler Handler;
	FIssue377StatsFixture Fixture(TEXT("Graph"));

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateParams->SetStringField(TEXT("name"), FPackageName::GetShortName(Fixture.MaterialPath));
	const FCortexCommandResult CreateResult = Handler.Execute(TEXT("create_material"), CreateParams);
	TestTrue(TEXT("create_material succeeds"), CreateResult.bSuccess);

	TSharedPtr<FJsonObject> AddTextureParams = MakeShared<FJsonObject>();
	AddTextureParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	AddTextureParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionTextureSample"));
	const FCortexCommandResult AddTexture = Handler.Execute(TEXT("add_node"), AddTextureParams);
	TestTrue(TEXT("TextureSample node is added"), AddTexture.bSuccess);

	FString TextureNodeId;
	if (AddTexture.Data.IsValid())
	{
		AddTexture.Data->TryGetStringField(TEXT("node_id"), TextureNodeId);
	}
	TestFalse(TEXT("TextureSample node id is returned"), TextureNodeId.IsEmpty());

	TSharedPtr<FJsonObject> AddConstantParams = MakeShared<FJsonObject>();
	AddConstantParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	AddConstantParams->SetStringField(TEXT("expression_class"), TEXT("MaterialExpressionConstant3Vector"));
	const FCortexCommandResult AddConstant = Handler.Execute(TEXT("add_node"), AddConstantParams);
	TestTrue(TEXT("Constant3Vector node is added"), AddConstant.bSuccess);

	FString ConstantNodeId;
	if (AddConstant.Data.IsValid())
	{
		AddConstant.Data->TryGetStringField(TEXT("node_id"), ConstantNodeId);
	}

	// Attach the engine's default texture through the normal property route.
	UTexture2D* DefaultTexture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture"));
	TestNotNull(TEXT("Engine default texture is available"), DefaultTexture);

	TSharedPtr<FJsonObject> SetTextureParams = MakeShared<FJsonObject>();
	SetTextureParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	SetTextureParams->SetStringField(TEXT("node_id"), TextureNodeId);
	SetTextureParams->SetStringField(TEXT("property_name"), TEXT("Texture"));
	SetTextureParams->SetStringField(TEXT("value"), TEXT("/Engine/EngineResources/DefaultTexture"));
	const FCortexCommandResult SetTexture = Handler.Execute(TEXT("set_node_property"), SetTextureParams);
	TestTrue(TEXT("TextureSample texture is set"), SetTexture.bSuccess);

	TSharedPtr<FJsonObject> ConnectTexture = MakeShared<FJsonObject>();
	ConnectTexture->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	ConnectTexture->SetStringField(TEXT("source_node"), TextureNodeId);
	ConnectTexture->SetNumberField(TEXT("source_output"), 0);
	ConnectTexture->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectTexture->SetStringField(TEXT("target_input"), TEXT("BaseColor"));
	const FCortexCommandResult ConnectTextureResult = Handler.Execute(TEXT("connect"), ConnectTexture);
	TestTrue(TEXT("TextureSample connects to BaseColor"), ConnectTextureResult.bSuccess);

	TSharedPtr<FJsonObject> ConnectConstant = MakeShared<FJsonObject>();
	ConnectConstant->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	ConnectConstant->SetStringField(TEXT("source_node"), ConstantNodeId);
	ConnectConstant->SetNumberField(TEXT("source_output"), 0);
	ConnectConstant->SetStringField(TEXT("target_node"), TEXT("MaterialResult"));
	ConnectConstant->SetStringField(TEXT("target_input"), TEXT("EmissiveColor"));
	const FCortexCommandResult ConnectConstantResult = Handler.Execute(TEXT("connect"), ConnectConstant);
	TestTrue(TEXT("Constant connects to EmissiveColor"), ConnectConstantResult.bSuccess);

	TSharedPtr<FJsonObject> StatsParams = MakeShared<FJsonObject>();
	StatsParams->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	StatsParams->SetStringField(TEXT("platform"), TEXT("PCD3D_SM6"));
	StatsParams->SetBoolField(TEXT("compile"), true);
	const FCortexCommandResult Stats = Handler.Execute(TEXT("get_statistics"), StatsParams);
	TestTrue(TEXT("get_statistics succeeds on a material"), Stats.bSuccess);
	if (!Stats.Data.IsValid())
	{
		return false;
	}

	bool bCompiled = false;
	Stats.Data->TryGetBoolField(TEXT("compiled"), bCompiled);
	TestTrue(TEXT("compiled is true for compile=true"), bCompiled);

	FString Platform;
	Stats.Data->TryGetStringField(TEXT("platform"), Platform);
	TestEqual(TEXT("platform is echoed"), Platform, FString(TEXT("PCD3D_SM6")));

	FString AssetKind;
	Stats.Data->TryGetStringField(TEXT("asset_kind"), AssetKind);
	TestEqual(TEXT("asset_kind is material"), AssetKind, FString(TEXT("material")));

	const TArray<TSharedPtr<FJsonValue>>* ShaderErrors = nullptr;
	if (Stats.Data->TryGetArrayField(TEXT("shader_errors"), ShaderErrors) && ShaderErrors)
	{
		for (const TSharedPtr<FJsonValue>& ErrorValue : *ShaderErrors)
		{
			FString ErrorText;
			if (ErrorValue.IsValid() && ErrorValue->TryGetString(ErrorText))
			{
				AddInfo(FString::Printf(TEXT("shader error: %s"), *ErrorText));
			}
		}
		TestEqual(TEXT("compiled material has no shader errors"), ShaderErrors->Num(), 0);
	}

	const TArray<TSharedPtr<FJsonValue>>* Representative = nullptr;
	TestTrue(TEXT("representative_shaders is present"),
		Stats.Data->TryGetArrayField(TEXT("representative_shaders"), Representative) && Representative);
	if (Representative)
	{
		TestTrue(TEXT("at least one representative shader is reported"), Representative->Num() > 0);
		int32 MaxInstructions = 0;
		for (const TSharedPtr<FJsonValue>& Entry : *Representative)
		{
			const TSharedPtr<FJsonObject>* Obj = nullptr;
			if (Entry.IsValid() && Entry->TryGetObject(Obj) && Obj && (*Obj).IsValid())
			{
				int32 Instructions = 0;
				(*Obj)->TryGetNumberField(TEXT("instructions"), Instructions);
				MaxInstructions = FMath::Max(MaxInstructions, Instructions);
			}
		}
		int32 InstructionCount = -1;
		Stats.Data->TryGetNumberField(TEXT("instruction_count"), InstructionCount);
		TestEqual(TEXT("instruction_count is the max representative count"), InstructionCount, MaxInstructions);
	}

	const TSharedPtr<FJsonObject>* TextureSamples = nullptr;
	TestTrue(TEXT("texture_samples is present"),
		Stats.Data->TryGetObjectField(TEXT("texture_samples"), TextureSamples) && TextureSamples);
	if (TextureSamples && (*TextureSamples).IsValid())
	{
		int32 PixelSamples = 0;
		(*TextureSamples)->TryGetNumberField(TEXT("ps"), PixelSamples);
		TestTrue(TEXT("a texture sample is counted in the pixel shader"), PixelSamples >= 1);
	}

	const TSharedPtr<FJsonObject>* SamplerCount = nullptr;
	TestTrue(TEXT("sampler_count is present"),
		Stats.Data->TryGetObjectField(TEXT("sampler_count"), SamplerCount) && SamplerCount);
	if (SamplerCount && (*SamplerCount).IsValid())
	{
		int32 Used = 0;
		(*SamplerCount)->TryGetNumberField(TEXT("used"), Used);
		TestTrue(TEXT("one texture sampler is used"), Used >= 1);
	}

	// Engine parity: the command's numbers must match a direct read of the same Stats-panel APIs.
	if (UMaterial* CompiledMaterial = FindObject<UMaterial>(nullptr, *Fixture.MaterialObjectPath()))
	{
		CompiledMaterial->UpdateCachedExpressionData();
		FMaterialResourceStats* CheckResource = new FMaterialResourceStats();
		CheckResource->SetMaterial(CompiledMaterial, nullptr, SP_PCD3D_SM6, EMaterialQualityLevel::High);
		CheckResource->CacheShaders();
		{
			TArray<FMaterial*> MaterialsToCompile;
			MaterialsToCompile.Add(CheckResource);
			FMaterial::FinishCompilation(TEXT("Issue377Parity"), MaterialsToCompile);
		}

		uint32 ParVSSamples = 0;
		uint32 ParPSSamples = 0;
		CheckResource->GetEstimatedNumTextureSamples(ParVSSamples, ParPSSamples);
		const int32 ParSamplers = CheckResource->GetSamplerUsage();
		if (TextureSamples && (*TextureSamples).IsValid())
		{
			int32 CommandPSSamples = -1;
			(*TextureSamples)->TryGetNumberField(TEXT("ps"), CommandPSSamples);
			TestEqual(TEXT("texture_samples.ps matches the engine resource"),
				CommandPSSamples, static_cast<int32>(ParPSSamples));
		}
		if (SamplerCount && (*SamplerCount).IsValid())
		{
			int32 CommandSamplers = -1;
			(*SamplerCount)->TryGetNumberField(TEXT("used"), CommandSamplers);
			TestEqual(TEXT("sampler_count.used matches the engine resource"), CommandSamplers, ParSamplers);
		}

		TMap<FName, TArray<FMaterialStatsUtils::FRepresentativeShaderInfo>> EngineTypes;
		FMaterialStatsUtils::GetRepresentativeShaderTypesAndDescriptions(EngineTypes, CheckResource);
		TSet<FString> EngineDescriptions;
		for (const TPair<FName, TArray<FMaterialStatsUtils::FRepresentativeShaderInfo>>& Pair : EngineTypes)
		{
			for (const FMaterialStatsUtils::FRepresentativeShaderInfo& EngineInfo : Pair.Value)
			{
				EngineDescriptions.Add(EngineInfo.ShaderDescription);
			}
		}
		if (Representative)
		{
			for (const TSharedPtr<FJsonValue>& Entry : *Representative)
			{
				const TSharedPtr<FJsonObject>* Obj = nullptr;
				FString Description;
				if (Entry.IsValid() && Entry->TryGetObject(Obj) && Obj && (*Obj).IsValid()
					&& (*Obj)->TryGetStringField(TEXT("description"), Description))
				{
					TestTrue(*FString::Printf(TEXT("representative shader '%s' comes from the Stats-panel list"), *Description),
						EngineDescriptions.Contains(Description));
				}
			}
		}

		CheckResource->PrepareDestroy_GameThread();
		TArray<TRefCountPtr<FMaterial>> CheckMaterials;
		CheckMaterials.Emplace(CheckResource);
		FMaterial::DeleteMaterialsOnRenderThread(CheckMaterials);
	}

	TSharedPtr<FJsonObject> CreateInstanceParams = MakeShared<FJsonObject>();
	CreateInstanceParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateInstanceParams->SetStringField(TEXT("name"), FPackageName::GetShortName(Fixture.InstancePath));
	CreateInstanceParams->SetStringField(TEXT("parent_material"), Fixture.MaterialPath);
	const FCortexCommandResult CreateInstanceResult = Handler.Execute(TEXT("create_instance"), CreateInstanceParams);
	TestTrue(TEXT("create_instance succeeds"), CreateInstanceResult.bSuccess);

	TSharedPtr<FJsonObject> InstanceStatsParams = MakeShared<FJsonObject>();
	InstanceStatsParams->SetStringField(TEXT("asset_path"), Fixture.InstancePath);
	InstanceStatsParams->SetStringField(TEXT("platform"), TEXT("PCD3D_SM6"));
	InstanceStatsParams->SetBoolField(TEXT("compile"), true);
	const FCortexCommandResult InstanceStats = Handler.Execute(TEXT("get_statistics"), InstanceStatsParams);
	TestTrue(TEXT("get_statistics succeeds on an instance"), InstanceStats.bSuccess);
	if (InstanceStats.Data.IsValid())
	{
		bool bInstanceCompiled = false;
		InstanceStats.Data->TryGetBoolField(TEXT("compiled"), bInstanceCompiled);
		TestTrue(TEXT("instance compile succeeds"), bInstanceCompiled);

		FString InstanceKind;
		InstanceStats.Data->TryGetStringField(TEXT("asset_kind"), InstanceKind);
		TestEqual(TEXT("asset_kind is material_instance"), InstanceKind, FString(TEXT("material_instance")));

		const TSharedPtr<FJsonObject>* InstanceSamples = nullptr;
		if (InstanceStats.Data->TryGetObjectField(TEXT("texture_samples"), InstanceSamples)
			&& InstanceSamples && (*InstanceSamples).IsValid())
		{
			int32 PixelSamples = 0;
			(*InstanceSamples)->TryGetNumberField(TEXT("ps"), PixelSamples);
			TestTrue(TEXT("instance reports the inherited texture sample"), PixelSamples >= 1);
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMaterialStatisticsRefusalTest,
	"Cortex.Material.Statistics.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMaterialStatisticsRefusalTest::RunTest(const FString& Parameters)
{
	FCortexMaterialCommandHandler Handler;
	FIssue377StatsFixture Fixture(TEXT("Refusal"));

	TSharedPtr<FJsonObject> CreateParams = MakeShared<FJsonObject>();
	CreateParams->SetStringField(TEXT("asset_path"), Fixture.Dir);
	CreateParams->SetStringField(TEXT("name"), FPackageName::GetShortName(Fixture.MaterialPath));
	Handler.Execute(TEXT("create_material"), CreateParams);

	TSharedPtr<FJsonObject> BadPlatform = MakeShared<FJsonObject>();
	BadPlatform->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	BadPlatform->SetStringField(TEXT("platform"), TEXT("Not_A_Shader_Platform"));
	const FCortexCommandResult BadPlatformResult = Handler.Execute(TEXT("get_statistics"), BadPlatform);
	TestFalse(TEXT("unknown platform is refused"), BadPlatformResult.bSuccess);
	TestEqual(TEXT("unknown platform is INVALID_FIELD"),
		BadPlatformResult.ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> BadQuality = MakeShared<FJsonObject>();
	BadQuality->SetStringField(TEXT("asset_path"), Fixture.MaterialPath);
	BadQuality->SetStringField(TEXT("quality"), TEXT("impossible"));
	const FCortexCommandResult BadQualityResult = Handler.Execute(TEXT("get_statistics"), BadQuality);
	TestFalse(TEXT("unknown quality is refused"), BadQualityResult.bSuccess);
	TestEqual(TEXT("unknown quality is INVALID_FIELD"),
		BadQualityResult.ErrorCode, CortexErrorCodes::InvalidField);

	const FString FunctionName = FString::Printf(TEXT("MF_Stats_%s"),
		*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8));
	UPackage* FunctionPackage = CreatePackage(*(Fixture.Dir + TEXT("/") + FunctionName));
	UMaterialFunction* Function = NewObject<UMaterialFunction>(
		FunctionPackage, *FunctionName, RF_Public | RF_Standalone | RF_Transactional);

	TSharedPtr<FJsonObject> FunctionStats = MakeShared<FJsonObject>();
	FunctionStats->SetStringField(TEXT("asset_path"), Function->GetPathName());
	const FCortexCommandResult FunctionStatsResult = Handler.Execute(TEXT("get_statistics"), FunctionStats);
	TestFalse(TEXT("statistics on a material function is refused"), FunctionStatsResult.bSuccess);
	TestEqual(TEXT("material function refusal is INVALID_FIELD"),
		FunctionStatsResult.ErrorCode, CortexErrorCodes::InvalidField);

	Function->MarkAsGarbage();
	FunctionPackage->SetDirtyFlag(false);
	FunctionPackage->MarkAsGarbage();

	return true;
}
