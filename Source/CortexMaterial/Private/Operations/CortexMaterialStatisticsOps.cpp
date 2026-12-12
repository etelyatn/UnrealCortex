#include "Operations/CortexMaterialStatisticsOps.h"

#include "CortexMaterialModule.h"
#include "Operations/CortexMaterialAssetOps.h"
#include "DataDrivenShaderPlatformInfo.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "MaterialShared.h"
#include "MaterialStatsCommon.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInterface.h"
#include "RHI.h"
#include "RHIStrings.h"
#include "SceneTypes.h"

namespace
{
	FString QualityLevelName(EMaterialQualityLevel::Type Quality)
	{
		return LexToString(Quality);
	}

	bool ParseQualityLevel(const FString& Value, EMaterialQualityLevel::Type& OutQuality)
	{
		if (Value.Equals(TEXT("low"), ESearchCase::IgnoreCase))
		{
			OutQuality = EMaterialQualityLevel::Low;
			return true;
		}
		if (Value.Equals(TEXT("medium"), ESearchCase::IgnoreCase))
		{
			OutQuality = EMaterialQualityLevel::Medium;
			return true;
		}
		if (Value.Equals(TEXT("high"), ESearchCase::IgnoreCase))
		{
			OutQuality = EMaterialQualityLevel::High;
			return true;
		}
		if (Value.Equals(TEXT("epic"), ESearchCase::IgnoreCase))
		{
			OutQuality = EMaterialQualityLevel::Epic;
			return true;
		}
		if (Value.IsNumeric())
		{
			const int32 Numeric = FCString::Atoi(*Value);
			if (Numeric >= 0 && Numeric < EMaterialQualityLevel::Num)
			{
				OutQuality = static_cast<EMaterialQualityLevel::Type>(Numeric);
				return true;
			}
		}
		return false;
	}

	/**
	 * Reproduces the Stats panel's representative-shader loop with exported APIs. The panel's own
	 * helper that returns this list is not exported outside the MaterialEditor module.
	 */
	void CollectRepresentativeInstructions(
		const FMaterialResource* Resource,
		TArray<TSharedPtr<FJsonValue>>& OutShaders)
	{
		const FMaterialShaderMap* ShaderMap = Resource ? Resource->GetGameThreadShaderMap() : nullptr;
		if (ShaderMap == nullptr)
		{
			return;
		}

		TMap<FName, TArray<FMaterialStatsUtils::FRepresentativeShaderInfo>> TypesAndDescriptions;
		FMaterialStatsUtils::GetRepresentativeShaderTypesAndDescriptions(TypesAndDescriptions, Resource);

		TStaticArray<bool, static_cast<int32>(ERepresentativeShader::Num)> Added(InPlace, false);

		auto AddShader = [&OutShaders, &Added](const FMaterialStatsUtils::FRepresentativeShaderInfo& Info, int32 Instructions)
		{
			if (Added[static_cast<int32>(Info.ShaderType)])
			{
				return;
			}
			Added[static_cast<int32>(Info.ShaderType)] = true;

			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetNumberField(TEXT("shader_type_index"), static_cast<int32>(Info.ShaderType));
			Entry->SetStringField(TEXT("description"), Info.ShaderDescription);
			Entry->SetNumberField(TEXT("instructions"), Instructions);
			OutShaders.Add(MakeShared<FJsonValueObject>(Entry));
		};

		if (Resource->IsUIMaterial())
		{
			for (const TPair<FName, TArray<FMaterialStatsUtils::FRepresentativeShaderInfo>>& Pair : TypesAndDescriptions)
			{
				for (const FMaterialStatsUtils::FRepresentativeShaderInfo& Info : Pair.Value)
				{
					FShaderType* ShaderType = FindShaderTypeByName(FHashedName(Info.ShaderName));
					if (ShaderType == nullptr)
					{
						continue;
					}
					AddShader(Info, static_cast<int32>(ShaderMap->GetMaxNumInstructionsForShader(ShaderType)));
				}
			}
			return;
		}

		for (const TPair<FName, TArray<FMaterialStatsUtils::FRepresentativeShaderInfo>>& Pair : TypesAndDescriptions)
		{
			FVertexFactoryType* FactoryType = FindVertexFactoryType(FHashedName(Pair.Key));
			if (FactoryType == nullptr)
			{
				continue;
			}

			const FMeshMaterialShaderMap* MeshShaderMap = ShaderMap->GetMeshShaderMap(FactoryType);
			if (MeshShaderMap == nullptr)
			{
				continue;
			}

			TMap<FHashedName, TShaderRef<FShader>> ShaderList;
			MeshShaderMap->GetShaderList(*ShaderMap, ShaderList);

			for (const FMaterialStatsUtils::FRepresentativeShaderInfo& Info : Pair.Value)
			{
				TShaderRef<FShader>* ShaderEntry = ShaderList.Find(FHashedName(Info.ShaderName));
				if (ShaderEntry == nullptr || !ShaderEntry->IsValid())
				{
					continue;
				}

				FShaderType* ShaderType = ShaderEntry->GetType();
				const uint32 Instructions = MeshShaderMap->GetMaxNumInstructionsForShader(*ShaderMap, ShaderType);
				AddShader(Info, static_cast<int32>(Instructions));
			}
		}
	}

	void ExtractStatistics(const FMaterialResource* Resource, TSharedPtr<FJsonObject>& OutData)
	{
		TArray<TSharedPtr<FJsonValue>> ShaderErrors;
		uint32 SamplersUsed = 0;
		uint32 MaxSamplers = 0;
		uint32 VSSamples = 0;
		uint32 PSSamples = 0;
		uint32 VirtualTextureLookups = 0;
		uint32 VirtualTextureStacks = 0;
		uint32 UVScalars = 0;
		uint32 CustomInterpolatorScalars = 0;

		if (Resource != nullptr)
		{
			for (const FString& Error : Resource->GetCompileErrors())
			{
				ShaderErrors.Add(MakeShared<FJsonValueString>(Error));
			}

			SamplersUsed = static_cast<uint32>(FMath::Max(Resource->GetSamplerUsage(), 0));
			MaxSamplers = GetExpectedFeatureLevelMaxTextureSamplers(Resource->GetFeatureLevel());
			Resource->GetEstimatedNumTextureSamples(VSSamples, PSSamples);
			VirtualTextureLookups = Resource->GetEstimatedNumVirtualTextureLookups();
			VirtualTextureStacks = Resource->GetNumVirtualTextureStacks();
			Resource->GetUserInterpolatorUsage(UVScalars, CustomInterpolatorScalars);
		}

		TArray<TSharedPtr<FJsonValue>> RepresentativeShaders;
		int32 InstructionCount = 0;
		if (Resource != nullptr && Resource->GetGameThreadShaderMap() != nullptr)
		{
			CollectRepresentativeInstructions(Resource, RepresentativeShaders);
			for (const TSharedPtr<FJsonValue>& Value : RepresentativeShaders)
			{
				const TSharedPtr<FJsonObject>* Entry = nullptr;
				if (!Value.IsValid() || !Value->TryGetObject(Entry) || Entry == nullptr)
				{
					continue;
				}
				int32 Instructions = 0;
				(*Entry)->TryGetNumberField(TEXT("instructions"), Instructions);
				InstructionCount = FMath::Max(InstructionCount, Instructions);
			}
		}

		TSharedPtr<FJsonObject> TextureSamples = MakeShared<FJsonObject>();
		TextureSamples->SetNumberField(TEXT("vs"), VSSamples);
		TextureSamples->SetNumberField(TEXT("ps"), PSSamples);

		TSharedPtr<FJsonObject> SamplerCount = MakeShared<FJsonObject>();
		SamplerCount->SetNumberField(TEXT("used"), SamplersUsed);
		SamplerCount->SetNumberField(TEXT("max"), MaxSamplers);

		TSharedPtr<FJsonObject> Interpolators = MakeShared<FJsonObject>();
		Interpolators->SetNumberField(TEXT("uv"), UVScalars);
		Interpolators->SetNumberField(TEXT("custom"), CustomInterpolatorScalars);
		Interpolators->SetNumberField(TEXT("total"), UVScalars + CustomInterpolatorScalars);

		OutData->SetNumberField(TEXT("instruction_count"), InstructionCount);
		OutData->SetArrayField(TEXT("representative_shaders"), RepresentativeShaders);
		OutData->SetObjectField(TEXT("texture_samples"), TextureSamples);
		OutData->SetObjectField(TEXT("sampler_count"), SamplerCount);
		OutData->SetObjectField(TEXT("interpolator_scalars"), Interpolators);
		OutData->SetNumberField(TEXT("virtual_texture_samples"), VirtualTextureLookups);
		OutData->SetNumberField(TEXT("virtual_texture_stacks"), VirtualTextureStacks);
		OutData->SetArrayField(TEXT("shader_errors"), ShaderErrors);
	}
}

FCortexCommandResult FCortexMaterialStatisticsOps::GetStatistics(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: asset_path"));
	}

	FString PlatformName;
	Params->TryGetStringField(TEXT("platform"), PlatformName);
	const EShaderPlatform ShaderPlatform = PlatformName.IsEmpty()
		? GMaxRHIShaderPlatform
		: FGenericDataDrivenShaderPlatformInfo::GetShaderPlatformFromName(FName(*PlatformName));
	if (ShaderPlatform == SP_NumPlatforms
		|| !FGenericDataDrivenShaderPlatformInfo::IsValid(FStaticShaderPlatform(ShaderPlatform)))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Unknown shader platform: %s"), *PlatformName));
	}

	EMaterialQualityLevel::Type Quality = EMaterialQualityLevel::High;
	FString QualityName;
	if (Params->TryGetStringField(TEXT("quality"), QualityName) && !QualityName.IsEmpty()
		&& !ParseQualityLevel(QualityName, Quality))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Unknown quality level: %s"), *QualityName));
	}

	bool bCompile = false;
	Params->TryGetBoolField(TEXT("compile"), bCompile);

	FCortexCommandResult LoadError;
	UMaterialInterface* MaterialInterface = FCortexMaterialAssetOps::LoadMaterialInterface(AssetPath, LoadError);
	if (MaterialInterface == nullptr)
	{
		return LoadError;
	}

	UMaterialInstance* Instance = Cast<UMaterialInstance>(MaterialInterface);
	UMaterial* BaseMaterial = Cast<UMaterial>(MaterialInterface);
	if (BaseMaterial == nullptr && Instance != nullptr)
	{
		BaseMaterial = Instance->GetMaterial();
	}
	if (BaseMaterial == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Statistics require a material or material instance: %s"), *AssetPath));
	}

	const FMaterialResource* Resource = nullptr;
	FMaterialResourceStats* CompiledResource = nullptr;

	if (bCompile)
	{
		BaseMaterial->UpdateCachedExpressionData();
		if (Instance != nullptr)
		{
			Instance->UpdateCachedData();
		}

		CompiledResource = new FMaterialResourceStats();
		CompiledResource->SetMaterial(BaseMaterial, Instance, ShaderPlatform, Quality);
		CompiledResource->CacheShaders();
		{
			TArray<FMaterial*> MaterialsToCompile;
			MaterialsToCompile.Add(CompiledResource);
			FMaterial::FinishCompilation(*MaterialInterface->GetName(), MaterialsToCompile);
		}
		Resource = CompiledResource;
	}
	else
	{
		Resource = MaterialInterface->GetMaterialResource(ShaderPlatform, Quality);
	}

	ON_SCOPE_EXIT
	{
		if (CompiledResource != nullptr)
		{
			// CacheShaders/FinishCompilation enqueue render commands that hold a debug reference to
			// the resource. Delete on the render thread so those commands release first, exactly as
			// the Stats panel's ClearResources does for a finished compile.
			CompiledResource->PrepareDestroy_GameThread();
			TArray<TRefCountPtr<FMaterial>> MaterialsToDeleteOnRenderThread;
			MaterialsToDeleteOnRenderThread.Emplace(CompiledResource);
			FMaterial::DeleteMaterialsOnRenderThread(MaterialsToDeleteOnRenderThread);
		}
	};

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetStringField(TEXT("asset_kind"), Instance != nullptr ? TEXT("material_instance") : TEXT("material"));
	Data->SetStringField(TEXT("platform"),
		FGenericDataDrivenShaderPlatformInfo::GetName(ShaderPlatform).ToString());
	Data->SetStringField(TEXT("quality"), QualityLevelName(Quality));

	FString FeatureLevelName;
	GetFeatureLevelName(GetMaxSupportedFeatureLevel(ShaderPlatform), FeatureLevelName);
	Data->SetStringField(TEXT("feature_level"), FeatureLevelName);

	// The Stats panel treats a finished compile with a game-thread shader map as reportable even
	// when the map's finalize flag lags the completion callback.
	const bool bCompiled = Resource != nullptr
		&& Resource->GetGameThreadShaderMap() != nullptr
		&& Resource->IsCompilationFinished();
	Data->SetBoolField(TEXT("compiled"), bCompiled);
	Data->SetBoolField(TEXT("offline_compiler_available"),
		FMaterialStatsUtils::IsPlatformOfflineCompilerAvailable(ShaderPlatform));
	Data->SetStringField(TEXT("statistics_basis"),
		TEXT("Material Editor Stats panel sources: representative shader instruction counts, estimated texture samples, sampler usage, interpolator scalars, virtual texture lookups/stacks"));

	ExtractStatistics(Resource, Data);

	if (Resource == nullptr)
	{
		Data->SetArrayField(TEXT("shader_errors"), TArray<TSharedPtr<FJsonValue>>());
	}

	return FCortexCommandRouter::Success(Data);
}
