#include "Operations/CortexMaterialCompileOps.h"

#include "CortexMaterialModule.h"
#include "Operations/CortexMaterialAssetOps.h"
#include "DataDrivenShaderPlatformInfo.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/PlatformTime.h"
#include "MaterialShared.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInterface.h"
#include "RHI.h"
#include "ShaderCompiler.h"
#include "UnrealEngine.h"

namespace
{
	FString EffectiveQualityName(EMaterialQualityLevel::Type ResourceQuality)
	{
		// The engine stores the default scalability quality as Num when the asset needs no explicit
		// quality permutation; report the quality rendering actually applies.
		const EMaterialQualityLevel::Type ReportedQuality = ResourceQuality == EMaterialQualityLevel::Num
			? GetCachedScalabilityCVars().MaterialQualityLevel
			: ResourceQuality;
		return LexToString(ReportedQuality);
	}

	void AddShaderErrors(const TArray<FString>& Errors, TArray<TSharedPtr<FJsonValue>>& OutErrors)
	{
		for (const FString& Error : Errors)
		{
			OutErrors.Add(MakeShared<FJsonValueString>(Error));
		}
	}
}

FCortexCommandResult FCortexMaterialCompileOps::Compile(const TSharedPtr<FJsonObject>& Params)
{
	// Batch edits defer PostEditChange (and with it the material id regeneration that keys the shader
	// map) until the batch ends, so a compile inside a batch can read a stale map and miss the edit.
	if (FCortexCommandRouter::IsInBatch())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("material.compile cannot run inside a batch: batch edits defer PostEditChange, so the "
				 "shader map key can be stale. Run it as a separate call after the batch."));
	}

	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField, TEXT("Missing required param: asset_path"));
	}

	FCortexCommandResult LoadError;
	UMaterialInterface* MaterialInterface = FCortexMaterialAssetOps::LoadMaterialInterface(AssetPath, LoadError);
	if (MaterialInterface == nullptr)
	{
		return LoadError;
	}

	UMaterial* BaseMaterial = Cast<UMaterial>(MaterialInterface);
	UMaterialInstance* Instance = Cast<UMaterialInstance>(MaterialInterface);
	if (BaseMaterial == nullptr && Instance != nullptr)
	{
		// GetMaterial() silently falls back to the default surface material when the chain has no
		// base material, so walk the chain instead of trusting the fallback.
		UMaterialInterface* Cursor = Instance->Parent;
		while (Cursor != nullptr && !Cursor->IsA<UMaterial>())
		{
			const UMaterialInstance* CursorInstance = Cast<UMaterialInstance>(Cursor);
			if (CursorInstance == nullptr)
			{
				Cursor = nullptr;
				break;
			}
			Cursor = CursorInstance->Parent;
		}
		BaseMaterial = Cast<UMaterial>(Cursor);
		if (BaseMaterial == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Material instance chain has no base material: %s"), *AssetPath));
		}
	}
	if (BaseMaterial == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Compilation requires a material or material instance: %s"), *AssetPath));
	}

	const double StartSeconds = FPlatformTime::Seconds();

	BaseMaterial->UpdateCachedExpressionData();
	if (Instance != nullptr)
	{
		Instance->UpdateCachedData();
	}

	const EShaderPlatform ShaderPlatform = GMaxRHIShaderPlatform;

	// The renderer delegates an instance without its own static permutation to the nearest ancestor
	// that has one (or to the base material). Resolve that same owner: an instance-owned shader map
	// would hash base-property overrides the renderer never asks for.
	UMaterialInstance* ResourceInstance = Instance;
	while (ResourceInstance != nullptr && !ResourceInstance->bHasStaticPermutationResource)
	{
		ResourceInstance = Cast<UMaterialInstance>(ResourceInstance->Parent);
	}

	// Allocate the same resource the renderer would: the engine normalizes the quality level to Num
	// when the asset needs no explicit quality permutation, and the quality is part of the shader map
	// key, so a hardcoded level could compile a map no render uses.
	TArray<FMaterialResource*> ResourcesToCompile;
	FMaterialResource* Resource = FindOrCreateMaterialResource(
		ResourcesToCompile,
		BaseMaterial,
		ResourceInstance,
		ShaderPlatform,
		GetCachedScalabilityCVars().MaterialQualityLevel);
	if (Resource == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Failed to allocate a material resource for %s"), *AssetPath));
	}

	ON_SCOPE_EXIT
	{
		// Compilation enqueues render commands that hold a reference to the resource; delete on the
		// render thread exactly as the Material Editor Stats panel releases a finished compile.
		Resource->PrepareDestroy_GameThread();
		TArray<TRefCountPtr<FMaterial>> MaterialsToDeleteOnRenderThread;
		MaterialsToDeleteOnRenderThread.Emplace(Resource);
		FMaterial::DeleteMaterialsOnRenderThread(MaterialsToDeleteOnRenderThread);
	};

	// Background mode still submits the compile jobs; the explicit wait below blocks on them.
	// Synchronous mode is not used: with the editor's per-shader job cache it clears the shader map
	// the compiler published because full-map DDC success is not recorded (UE 5.8). The engine also
	// converts Default to Synchronous when asynchronous compiling is disabled, so that configuration
	// prepares the map instead and submits its jobs explicitly.
	if (GShaderCompilingManager->AllowAsynchronousShaderCompiling())
	{
		Resource->CacheShaders(EMaterialShaderPrecompileMode::Default);
	}
	else
	{
		Resource->CacheShaders(EMaterialShaderPrecompileMode::None);
		if (!Resource->IsGameThreadShaderMapComplete())
		{
			Resource->SubmitCompileJobs_GameThread(EShaderCompileJobPriority::High);
		}
	}
	{
		TArray<FMaterial*> MaterialsToFinish;
		MaterialsToFinish.Add(Resource);
		FMaterial::FinishCompilation(*MaterialInterface->GetName(), MaterialsToFinish);
	}

	// The published-map completeness flag is the engine's own check (IsComplete over the map's shader
	// set). IsCompilationFinalized is not used: with the editor's per-shader job cache enabled the
	// compiler does not set it on a live map, yet rendering consumes the map.
	const bool bHasCompleteShaderMap = Resource->GetGameThreadShaderMap() != nullptr
		&& Resource->IsGameThreadShaderMapComplete()
		&& Resource->IsCompilationFinished();
	const TArray<FString>& CompileErrors = Resource->GetCompileErrors();
	const bool bCompiled = bHasCompleteShaderMap && CompileErrors.Num() == 0;

	TArray<TSharedPtr<FJsonValue>> ShaderErrors;
	AddShaderErrors(CompileErrors, ShaderErrors);
	if (!bCompiled && ShaderErrors.Num() == 0)
	{
		ShaderErrors.Add(MakeShared<FJsonValueString>(
			TEXT("Shader map unavailable after compilation; see the Output Log (LogMaterial)")));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), AssetPath);
	Data->SetStringField(TEXT("asset_kind"), Instance != nullptr ? TEXT("material_instance") : TEXT("material"));
	Data->SetStringField(TEXT("platform"), FGenericDataDrivenShaderPlatformInfo::GetName(ShaderPlatform).ToString());
	Data->SetStringField(TEXT("quality"), EffectiveQualityName(Resource->GetQualityLevel()));
	Data->SetStringField(TEXT("compile_status"), bCompiled ? TEXT("compiled") : TEXT("failed"));
	Data->SetArrayField(TEXT("shader_errors"), ShaderErrors);
	Data->SetNumberField(TEXT("timing_ms"), (FPlatformTime::Seconds() - StartSeconds) * 1000.0);

	return FCortexCommandRouter::Success(Data);
}
