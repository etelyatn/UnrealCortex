#include "Operations/CortexCOBakeOps.h"

#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "Containers/Ticker.h"
#include "FileHelpers.h"
#include "Misc/App.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "MuCO/CustomizableObject.h"
#include "MuCO/CustomizableObjectInstance.h"
#include "MuCO/CustomizableObjectInstancePrivate.h"
#include "MuCO/CustomizableObjectSystem.h"
#include "MuCO/CustomizableObjectSystemPrivate.h"
#include "MuCO/ICustomizableObjectEditorModule.h"
#include "MuCOE/CompilationOptions.h"
#include "MuCOE/CompileRequest.h"
#include "MuCOE/CustomizableObjectInstanceBakingUtils.h"
#include "MuCOE/ICustomizableObjectEditorModulePrivate.h"
#include "MuT/UnrealPixelFormatOverride.h"
#include "Operations/CortexCOAsset.h"
#include "Operations/CortexCOJobs.h"
#include "Operations/CortexCOOptions.h"

namespace CortexCO
{
	namespace
	{
		bool ValidateBaseName(const FString& BaseName, FString& OutError)
		{
			if (BaseName.IsEmpty())
			{
				OutError = TEXT("base_name must not be empty");
				return false;
			}
			if (BaseName == TEXT(".") || BaseName == TEXT("..") || BaseName.Len() > 128)
			{
				OutError = TEXT("base_name is not a valid asset name");
				return false;
			}
			const FString InvalidChars = FPaths::GetInvalidFileSystemChars();
			for (const TCHAR Char : BaseName)
			{
				if (InvalidChars.Contains(FString(1, &Char)) || Char == TEXT('/') || Char == TEXT('\\') || Char == TEXT('.'))
				{
					OutError = FString::Printf(TEXT("base_name contains an invalid character: %s"), *BaseName);
					return false;
				}
			}
			if (!FPackageName::IsValidLongPackageName(FString::Printf(TEXT("/Game/%s"), *BaseName)))
			{
				OutError = TEXT("base_name is not a valid asset name");
				return false;
			}
			return true;
		}

		FString SaveTypeToString(EPackageSaveResolutionType Type)
		{
			switch (Type)
			{
			case EPackageSaveResolutionType::NewFile:
				return TEXT("new_file");
			case EPackageSaveResolutionType::ReusedFile:
				return TEXT("reused_file");
			default:
				return TEXT("none");
			}
		}

		FString UpdateResultToStringForBake(EUpdateResult Result)
		{
			switch (Result)
			{
			case EUpdateResult::Success:
				return TEXT("success");
			case EUpdateResult::Warning:
				return TEXT("warning");
			case EUpdateResult::Error:
				return TEXT("error");
			case EUpdateResult::ErrorOptimized:
				return TEXT("error_optimized");
			case EUpdateResult::ErrorReplaced:
				return TEXT("error_replaced");
			case EUpdateResult::ErrorDiscarded:
				return TEXT("error_discarded");
			case EUpdateResult::Error16BitBoneIndex:
				return TEXT("error_16_bit_bone_index");
			case EUpdateResult::ErrorUncompiled:
				return TEXT("error_uncompiled");
			default:
				return TEXT("unknown");
			}
		}

		void FinalizeBakeUpdate(
			const TSharedPtr<FCortexCOJob>& Job,
			const TSharedPtr<FCortexCOJobRegistry>& Registry,
			const EUpdateResult UpdateResult)
		{
			if (!Job.IsValid() || Job->bTerminal)
			{
				return;
			}
			UCustomizableObjectInstance* Clone = Job->CloneObject.Get();
			if (Clone == nullptr)
			{
				if (Registry.IsValid())
				{
					Registry->MarkTerminal(Job, false, TEXT("Bake clone is no longer valid"));
				}
				return;
			}

			const UCustomizableInstancePrivate* Private = Clone->GetPrivate();
			const bool bUpdateSuccess = UpdateResult == EUpdateResult::Success
				|| UpdateResult == EUpdateResult::Warning;
			const bool bMeshSuccess = Private != nullptr && Private->SkeletalMeshStatus == ESkeletalMeshStatus::Success;
			if (!bUpdateSuccess || !bMeshSuccess)
			{
				TSharedPtr<FJsonObject> Scalars = MakeShared<FJsonObject>();
				Scalars->SetBoolField(TEXT("bake_succeeded"), false);
				Scalars->SetStringField(TEXT("update_result"), UpdateResultToStringForBake(UpdateResult));
				Scalars->SetNumberField(TEXT("saved_packages_total"), 0);
				Scalars->SetBoolField(TEXT("saved_packages_truncated"), false);
				Scalars->SetNumberField(TEXT("error_count"), Job->BakeCompileErrorCount);
				Scalars->SetNumberField(TEXT("warning_count"), Job->BakeCompileWarningCount);
				Job->ResultScalars = Scalars;
				if (Registry.IsValid())
				{
					Registry->MarkTerminal(Job, false, TEXT("Bake update did not generate a skeletal mesh"));
				}
				return;
			}

			if (!Job->BakeConfig.IsValid())
			{
				if (Registry.IsValid())
				{
					Registry->MarkTerminal(Job, false, TEXT("Bake job has no baking configuration"));
				}
				return;
			}
			FBakingConfiguration Config = *Job->BakeConfig;

			TMap<UPackage*, const FResourceBakingData> SavedPackages;
			bool bBakeOk = BakeCustomizableObjectInstance(*Clone, Config, true, SavedPackages);
			// Engine baking saves through PromptForCheckoutAndSave, which returns PR_Cancelled in
			// unattended processes even with bPromptToSave=false. Save the packages directly in
			// that mode so bake jobs are testable and usable from commandlets.
			if (!bBakeOk && SavedPackages.Num() > 0 && FApp::IsUnattended())
			{
				TArray<UPackage*> PackagesToSave;
				PackagesToSave.Reserve(SavedPackages.Num());
				for (const TPair<UPackage*, const FResourceBakingData>& Pair : SavedPackages)
				{
					if (Pair.Key != nullptr)
					{
						PackagesToSave.Add(Pair.Key);
					}
				}
				bBakeOk = PackagesToSave.Num() > 0 && UEditorLoadingAndSavingUtils::SavePackages(PackagesToSave, false);
			}

			TArray<TPair<FString, TSharedPtr<FJsonObject>>> Sorted;
			Sorted.Reserve(SavedPackages.Num());
			for (const TPair<UPackage*, const FResourceBakingData>& Pair : SavedPackages)
			{
				if (Pair.Key == nullptr)
				{
					continue;
				}
				const FResourceBakingData& Data = Pair.Value;
				const FString AssetPath = Pair.Key->GetName();
				TSharedPtr<FJsonObject> EntryObj = MakeShared<FJsonObject>();
				EntryObj->SetStringField(TEXT("asset_path"), AssetPath);
				EntryObj->SetStringField(TEXT("save_type"), SaveTypeToString(Data.SaveResolutionType));
				EntryObj->SetStringField(TEXT("resource"), Data.ResourceName);
				EntryObj->SetStringField(TEXT("prefix"), Data.Prefix);
				EntryObj->SetStringField(TEXT("unique_suffix"), Data.UniqueAssetNameValueSuffix);
				Sorted.Add(TPair<FString, TSharedPtr<FJsonObject>>(AssetPath, EntryObj));
			}
			Sorted.Sort([](const TPair<FString, TSharedPtr<FJsonObject>>& A, const TPair<FString, TSharedPtr<FJsonObject>>& B)
			{
				return A.Key < B.Key;
			});

			Job->SavedPackagesTotal = Sorted.Num();
			for (int32 Index = 0; Index < Sorted.Num(); ++Index)
			{
				Job->SavedPackages.Add(MakeShared<FJsonValueObject>(Sorted[Index].Value));
			}

			Job->bBakeSucceeded = bBakeOk;
			TSharedPtr<FJsonObject> Scalars = MakeShared<FJsonObject>();
			Scalars->SetBoolField(TEXT("bake_succeeded"), bBakeOk);
			Scalars->SetStringField(TEXT("update_result"), UpdateResultToStringForBake(UpdateResult));
			Scalars->SetNumberField(TEXT("saved_packages_total"), Sorted.Num());
			Scalars->SetBoolField(TEXT("saved_packages_truncated"), false);
			Scalars->SetNumberField(TEXT("error_count"), Job->BakeCompileErrorCount);
			Scalars->SetNumberField(TEXT("warning_count"), Job->BakeCompileWarningCount);
			Job->ResultScalars = Scalars;

			if (Registry.IsValid())
			{
				Registry->MarkTerminal(Job, bBakeOk, bBakeOk ? FString() : TEXT("Bake failed to save one or more packages"));
			}
		}

		void FinalizeBakeCompile(
			const TSharedPtr<FCortexCOJob>& Job,
			const TSharedPtr<FCortexCOJobRegistry>& Registry,
			const FCompileCallbackParams& Params)
		{
			if (!Job.IsValid() || Job->bTerminal)
			{
				return;
			}
			TSharedPtr<FCompilationRequest> Request = Job->CompileRequest;
			ECompilationResultPrivate RequestResult = ECompilationResultPrivate::Unknown;
			int32 ErrorCount = 0;
			int32 WarningCount = 0;
			if (Request.IsValid())
			{
				RequestResult = Request->GetCompilationResult();
				ErrorCount = Request->Errors.Num();
				WarningCount = Request->Warnings.Num();
				for (const FText& Error : Request->Errors)
				{
					TSharedPtr<FJsonObject> Diag = MakeShared<FJsonObject>();
					Diag->SetStringField(TEXT("severity"), TEXT("error"));
					Diag->SetStringField(TEXT("message"), Error.ToString());
					Job->Diagnostics.Add(MakeShared<FJsonValueObject>(Diag));
				}
				for (const FText& Warning : Request->Warnings)
				{
					TSharedPtr<FJsonObject> Diag = MakeShared<FJsonObject>();
					Diag->SetStringField(TEXT("severity"), TEXT("warning"));
					Diag->SetStringField(TEXT("message"), Warning.ToString());
					Job->Diagnostics.Add(MakeShared<FJsonValueObject>(Diag));
				}
			}

			UCustomizableObjectInstance* Clone = Job->CloneObject.Get();
			UCustomizableObject* Object = Clone != nullptr ? Clone->GetCustomizableObject() : nullptr;
			const bool bCompileOk = !Params.bRequestFailed && !Params.bErrors
				&& RequestResult != ECompilationResultPrivate::Errors && ErrorCount == 0
				&& Object != nullptr && Object->IsCompiled();

			FString CompileResult;
			if (Params.bRequestFailed)
			{
				CompileResult = TEXT("request_failed");
			}
			else if (RequestResult == ECompilationResultPrivate::Errors || Params.bErrors || ErrorCount > 0)
			{
				CompileResult = TEXT("errors");
			}
			else if (RequestResult == ECompilationResultPrivate::Warnings || Params.bWarnings || WarningCount > 0)
			{
				CompileResult = TEXT("warnings");
			}
			else
			{
				CompileResult = TEXT("success");
			}
			Job->BakeCompileErrorCount = ErrorCount;
			Job->BakeCompileWarningCount = WarningCount;

			if (!bCompileOk)
			{
				TSharedPtr<FJsonObject> Scalars = MakeShared<FJsonObject>();
				Scalars->SetBoolField(TEXT("bake_succeeded"), false);
				Scalars->SetStringField(TEXT("compile_result"), CompileResult);
				Scalars->SetNumberField(TEXT("error_count"), ErrorCount);
				Scalars->SetNumberField(TEXT("warning_count"), WarningCount);
				Scalars->SetNumberField(TEXT("saved_packages_total"), 0);
				Scalars->SetBoolField(TEXT("saved_packages_truncated"), false);
				Job->ResultScalars = Scalars;
				if (Registry.IsValid())
				{
					Registry->MarkTerminal(Job, false, TEXT("Bake compile failed"));
				}
				return;
			}

			PrepareUnrealCompression();
			TSharedRef<FUpdateContextPrivate> Context = MakeShared<FUpdateContextPrivate>();
			Context->Instance = Clone;
			Context->bForce = true;
			Context->bBake = true;
			Context->bIsHighPriority = true;
			Context->PixelFormatOverride = UnrealPixelFormatFunc;
			TWeakPtr<FCortexCOJob> WeakJob = Job;
			TWeakPtr<FCortexCOJobRegistry> WeakRegistry = Job->Registry;
			Context->UpdateNativeCallback.AddLambda(
				[WeakJob, WeakRegistry](const FUpdateContext& UpdateContext)
				{
					// This runs inside a task of Mutable's game-thread pipe, and saving the baked packages flushes streaming,
					// which pumps that pipe again: fatal from UE 5.9. Bake on the next tick instead.
					FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
						[WeakJob, WeakRegistry, UpdateResult = UpdateContext.UpdateResult](float)
						{
							TSharedPtr<FCortexCOJob> JobPtr = WeakJob.Pin();
							TSharedPtr<FCortexCOJobRegistry> RegistryPtr = WeakRegistry.Pin();
							if (JobPtr.IsValid())
							{
								FinalizeBakeUpdate(JobPtr, RegistryPtr, UpdateResult);
							}
							return false;
						}));
				});
			Job->UpdateContext = Context;

			UCustomizableObjectSystem* System = UCustomizableObjectSystem::GetInstance();
			if (System == nullptr || System->GetPrivate() == nullptr)
			{
				Job->ResultScalars = MakeShared<FJsonObject>();
				Job->ResultScalars->SetBoolField(TEXT("bake_succeeded"), false);
				if (Registry.IsValid())
				{
					Registry->MarkTerminal(Job, false, TEXT("CustomizableObjectSystem is not available"));
				}
				return;
			}
			System->GetPrivate()->EnqueueUpdateSkeletalMesh(Context);
		}
	}

	FCortexCommandResult Bake(const TSharedPtr<FJsonObject>& Params, FCortexCOJobRegistry& Registry)
	{
		FString InstancePath;
		FString OutputPath;
		if (!Params.IsValid()
			|| !Params->TryGetStringField(TEXT("instance"), InstancePath) || InstancePath.IsEmpty()
			|| !Params->TryGetStringField(TEXT("output_path"), OutputPath) || OutputPath.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("instance and output_path are required"));
		}

		bool bDryRun = false;
		bool bSave = false;
		bool bExportAll = false;
		FString FieldError;
		if (Params->HasField(TEXT("dry_run")))
		{
			if (!Params->TryGetBoolField(TEXT("dry_run"), bDryRun))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("dry_run must be a boolean"));
			}
		}
		if (Params->HasField(TEXT("save")))
		{
			if (!Params->TryGetBoolField(TEXT("save"), bSave))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("save must be a boolean"));
			}
		}
		if (Params->HasField(TEXT("export_all_resources")))
		{
			if (!Params->TryGetBoolField(TEXT("export_all_resources"), bExportAll))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("export_all_resources must be a boolean"));
			}
		}

		FBakingConfiguration BakeConfig;
		FCortexCommandResult OptionsError;
		if (!ParseBakeOptions(Params, BakeConfig, OptionsError))
		{
			return OptionsError;
		}

		if (!bDryRun && !bSave)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetBoolField(TEXT("requires_save"), true);
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::SaveRequired,
				TEXT("bake writes packages and requires save:true"),
				Details);
		}

		UCustomizableObjectInstance* Instance = nullptr;
		FString ErrorCode;
		FString Error;
		if (!LoadInstance(InstancePath, Instance, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}
		UCustomizableObject* Object = Instance->GetCustomizableObject();
		if (Object == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Instance has no CustomizableObject assigned"));
		}

		FString BaseName = Instance->GetName();
		if (Params->HasField(TEXT("base_name")))
		{
			if (!Params->TryGetStringField(TEXT("base_name"), BaseName) || BaseName.IsEmpty())
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("base_name must be a non-empty string"));
			}
		}

		// Path and name validation before any engine calls that could log.
		if (!FPackageName::IsValidLongPackageName(OutputPath))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("output_path is not a valid long package folder: %s"), *OutputPath));
		}
		FString MountError;
		if (!FCortexEditorUtils::IsWritableMountedContentPath(OutputPath, MountError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("output_path is not under a writable mounted content path: %s"), *MountError));
		}
		FString BaseNameError;
		if (!ValidateBaseName(BaseName, BaseNameError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, BaseNameError);
		}
		const FString PackagePath = OutputPath / BaseName;
		if (!FPackageName::IsValidLongPackageName(PackagePath))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(TEXT("Output package path is invalid: %s"), *PackagePath));
		}
		const FString OutputObjectPath = FString::Printf(TEXT("%s.%s"), *PackagePath, *BaseName);
		if (OutputObjectPath.Equals(Object->GetPathName(), ESearchCase::IgnoreCase)
			|| PackagePath.Equals(Object->GetOutermost()->GetName(), ESearchCase::IgnoreCase))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Baking would overwrite the owning CustomizableObject asset"));
		}

		if (!Object->IsCompiled())
		{
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::ObjectNotCompiled,
				TEXT("CustomizableObject is not compiled; run compile and get_job first"));
		}
		if (!IsMutableActive())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, TEXT("Mutable is not active"));
		}
		UCustomizableObject* Root = nullptr;
		if (!ResolveRootObjectGuarded(Object, Root, Error))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("object"), Object->GetPathName());
			return FCortexCommandRouter::Error(CortexCustomizableObjectErrorCodes::ParentGraphInvalid, Error, Details);
		}

		if (TSharedPtr<FCortexCOJob> ActiveBake = Registry.FindActiveBake())
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("job_id"), ActiveBake->IdString);
			Details->SetStringField(TEXT("job_kind"), ActiveBake->KindToString());
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::JobInProgress,
				TEXT("Another bake job is already active"),
				Details);
		}
		if (TSharedPtr<FCortexCOJob> ActiveRoot = Registry.FindActiveForRootAny(Root))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("job_id"), ActiveRoot->IdString);
			Details->SetStringField(TEXT("job_kind"), ActiveRoot->KindToString());
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::JobInProgress,
				TEXT("Another job is active for this CustomizableObject root"),
				Details);
		}
		if (TSharedPtr<FCortexCOJob> ActiveInstance = Registry.FindActiveForInstanceAny(Instance))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("job_id"), ActiveInstance->IdString);
			Details->SetStringField(TEXT("job_kind"), ActiveInstance->KindToString());
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::JobInProgress,
				TEXT("Another job is active for this instance"),
				Details);
		}
		ICustomizableObjectEditorModule* EditorModule = ICustomizableObjectEditorModule::Get();
		if (EditorModule != nullptr && EditorModule->IsCompiling(*Root))
		{
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::CompileInProgress,
				TEXT("The CustomizableObject is compiling"));
		}

		BakeConfig.OutputPath = OutputPath;
		BakeConfig.OutputFilesBaseName = BaseName;
		BakeConfig.bExportAllResourcesOnBake = bExportAll;
		const TSharedPtr<FJsonObject> BakeOptionsJson = BakeOptionsToJson(BakeConfig);

		if (bDryRun)
		{
			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetBoolField(TEXT("dry_run"), true);
			Data->SetStringField(TEXT("instance"), InstancePath);
			Data->SetStringField(TEXT("output_path"), OutputPath);
			Data->SetStringField(TEXT("base_name"), BaseName);
			Data->SetObjectField(TEXT("bake_options"), BakeOptionsJson);
			return FCortexCommandRouter::Success(Data);
		}

		ICustomizableObjectEditorModulePrivate* EditorModulePrivate = ICustomizableObjectEditorModulePrivate::Get();
		if (EditorModulePrivate == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, TEXT("CustomizableObjectEditor module is not available"));
		}

		UCustomizableObjectInstance* Clone = Instance->Clone();
		if (Clone == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Failed to clone CustomizableObjectInstance for bake"));
		}
		Clone->SetFlags(RF_Transient);

		TSharedPtr<FCortexCOJob> Job = Registry.CreateJob(ECortexCOJobKind::Bake, InstancePath);
		Job->RootObjectPath = Root->GetPathName();
		Job->InstancePath = InstancePath;
		Job->RootObject.Reset(Root);
		Job->InstanceObject.Reset(Instance);
		Job->CloneObject.Reset(Clone);
		Job->BakeConfig = MakeShared<FBakingConfiguration>(BakeConfig);
		Job->Options = BakeOptionsJson;
		Registry.RegisterJob(Job);
		Job->Status = TEXT("running");

		if (FindBaseObjectNode(Root) == nullptr)
		{
			TSharedPtr<FJsonObject> Diag = MakeShared<FJsonObject>();
			Diag->SetStringField(TEXT("severity"), TEXT("error"));
			Diag->SetStringField(TEXT("message"), TEXT("No base object node found"));
			Job->Diagnostics.Add(MakeShared<FJsonValueObject>(Diag));

			TSharedPtr<FJsonObject> Scalars = MakeShared<FJsonObject>();
			Scalars->SetBoolField(TEXT("bake_succeeded"), false);
			Scalars->SetStringField(TEXT("compile_result"), TEXT("errors"));
			Scalars->SetNumberField(TEXT("error_count"), 1);
			Scalars->SetNumberField(TEXT("warning_count"), 0);
			Scalars->SetNumberField(TEXT("saved_packages_total"), 0);
			Scalars->SetBoolField(TEXT("saved_packages_truncated"), false);
			Job->ResultScalars = Scalars;
			Registry.MarkTerminal(Job, false, TEXT("Bake compile failed"));

			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("job_id"), Job->IdString);
			Data->SetStringField(TEXT("kind"), TEXT("bake"));
			Data->SetStringField(TEXT("status"), Job->Status);
			Data->SetStringField(TEXT("instance"), InstancePath);
			Data->SetStringField(TEXT("output_path"), OutputPath);
			Data->SetStringField(TEXT("base_name"), BaseName);
			Data->SetObjectField(TEXT("bake_options"), BakeOptionsJson);
			TSharedPtr<FJsonObject> Summary = BuildJobSummary(*Job);
			const TSharedPtr<FJsonObject>* Result = nullptr;
			if (Summary.IsValid() && Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr)
			{
				Data->SetObjectField(TEXT("result"), *Result);
			}
			return FCortexCommandRouter::Success(Data);
		}

		TSharedRef<FCompilationRequest> Request = MakeShared<FCompilationRequest>(*Root);
		Request->Options = GetCompilationOptions(*Root);
		Request->Options.TextureCompression = ECustomizableObjectTextureCompression::HighQuality;
		Request->bAsync = true;
		Request->bSkipIfCompiled = false;
		Request->bSkipIfNotOutOfDate = false;
		Request->bSilentCompilation = true;
		TWeakPtr<FCortexCOJob> WeakJob = Job;
		TWeakPtr<FCortexCOJobRegistry> WeakRegistry = Job->Registry;
		Request->CallbackNative = FCompileNativeDelegate::CreateLambda(
			[WeakJob, WeakRegistry](const FCompileCallbackParams& Params)
			{
				TSharedPtr<FCortexCOJob> JobPtr = WeakJob.Pin();
				TSharedPtr<FCortexCOJobRegistry> RegistryPtr = WeakRegistry.Pin();
				if (JobPtr.IsValid())
				{
					FinalizeBakeCompile(JobPtr, RegistryPtr, Params);
				}
			});
		Job->CompileRequest = Request;
		EditorModulePrivate->EnqueueCompileRequest(Request, false);

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("job_id"), Job->IdString);
		Data->SetStringField(TEXT("kind"), TEXT("bake"));
		Data->SetStringField(TEXT("status"), Job->Status);
		Data->SetStringField(TEXT("instance"), InstancePath);
		Data->SetStringField(TEXT("output_path"), OutputPath);
		Data->SetStringField(TEXT("base_name"), BaseName);
		Data->SetObjectField(TEXT("bake_options"), BakeOptionsJson);
		if (Job->bTerminal)
		{
			TSharedPtr<FJsonObject> Summary = BuildJobSummary(*Job);
			const TSharedPtr<FJsonObject>* Result = nullptr;
			if (Summary.IsValid() && Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr)
			{
				Data->SetObjectField(TEXT("result"), *Result);
			}
			if (Job->SavedPackages.Num() > 0)
			{
				Data->SetArrayField(TEXT("saved_packages"), Job->SavedPackages);
			}
		}
		return FCortexCommandRouter::Success(Data);
	}
}
