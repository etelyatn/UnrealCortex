#include "Operations/CortexCOCompileOps.h"

#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Async/Async.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "MuCO/CustomizableObject.h"
#include "MuCO/ICustomizableObjectEditorModule.h"
#include "MuCOE/CompilationOptions.h"
#include "MuCOE/CompileRequest.h"
#include "MuCOE/ICustomizableObjectEditorModulePrivate.h"
#include "Operations/CortexCOAsset.h"
#include "Operations/CortexCOJobs.h"

namespace CortexCO
{
	namespace
	{
		void FinalizeCompileJob(
			const TSharedPtr<FCortexCOJob>& Job,
			const TSharedPtr<FCortexCOJobRegistry>& Registry,
			const FCompileCallbackParams& Params)
		{
			if (!Job.IsValid() || Job->bTerminal)
			{
				return;
			}

			Job->bCompileRequestFailed = Params.bRequestFailed;
			Job->bCompileSkipped = Params.bSkipped;
			Job->bCompileCompiled = Params.bCompiled;
			Job->bCompileErrors = Params.bErrors;
			Job->bCompileWarnings = Params.bWarnings;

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

			const bool bCompiled = Params.bCompiled || (Job->RootObject.IsValid() && Job->RootObject->IsCompiled());
			const bool bSucceeded = CompileResult == TEXT("success") || CompileResult == TEXT("warnings");

			TSharedPtr<FJsonObject> Scalars = MakeShared<FJsonObject>();
			Scalars->SetStringField(TEXT("compile_result"), CompileResult);
			Scalars->SetBoolField(TEXT("compiled"), bCompiled);
			Scalars->SetBoolField(TEXT("skipped"), Params.bSkipped);
			Scalars->SetBoolField(TEXT("request_failed"), Params.bRequestFailed);
			Scalars->SetNumberField(TEXT("error_count"), ErrorCount);
			Scalars->SetNumberField(TEXT("warning_count"), WarningCount);
			Job->ResultScalars = Scalars;

			if (Registry.IsValid())
			{
				Registry->MarkTerminal(Job, bSucceeded, bSucceeded ? FString() : TEXT("Compile finished with errors"));
			}
		}

		TSharedPtr<FJsonObject> MakeCompileResponse(
			UCustomizableObject* OriginalObject,
			UCustomizableObject* Root,
			const TSharedPtr<FCortexCOJob>& Job,
			bool bReused)
		{
			TSharedPtr<FJsonObject> Summary = BuildJobSummary(*Job);
			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("job_id"), Job->IdString);
			Data->SetStringField(TEXT("kind"), TEXT("compile"));
			Data->SetStringField(TEXT("status"), Job->Status);
			Data->SetStringField(TEXT("object"), OriginalObject != nullptr ? OriginalObject->GetPathName() : FString());
			Data->SetStringField(TEXT("root_object"), Root != nullptr ? Root->GetPathName() : FString());
			Data->SetBoolField(TEXT("reused"), bReused);
			if (Job->Options.IsValid())
			{
				Data->SetObjectField(TEXT("compile_options"), Job->Options);
			}
			if (Job->bTerminal)
			{
				const TSharedPtr<FJsonObject>* Result = nullptr;
				if (Summary.IsValid() && Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr)
				{
					Data->SetObjectField(TEXT("result"), *Result);
				}
			}
			return Data;
		}
	}

	bool EnqueueCompileForJob(
		UCustomizableObject* Root,
		const TSharedPtr<FCortexCOJob>& Job,
		const FCompileOverrides& Overrides,
		FString& OutErrorCode,
		FString& OutError)
	{
		if (Root == nullptr || !Job.IsValid())
		{
			OutErrorCode = CortexErrorCodes::InvalidOperation;
			OutError = TEXT("Root object or job is null");
			return false;
		}

		ICustomizableObjectEditorModulePrivate* EditorModule = ICustomizableObjectEditorModulePrivate::Get();
		if (EditorModule == nullptr)
		{
			OutErrorCode = CortexErrorCodes::NotAvailable;
			OutError = TEXT("CustomizableObjectEditor module is not available");
			return false;
		}

		TSharedRef<FCompilationRequest> Request = MakeShared<FCompilationRequest>(*Root);
		Request->Options = GetCompilationOptions(*Root);
		ApplyCompileOverrides(Request->Options, Overrides);
		Job->Options = CompileOptionsToJson(Request->Options);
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
					FinalizeCompileJob(JobPtr, RegistryPtr, Params);
				}
			});

		Job->CompileRequest = Request;
		Job->Status = TEXT("running");
		EditorModule->EnqueueCompileRequest(Request, false);
		return true;
	}

	FCortexCommandResult Compile(const TSharedPtr<FJsonObject>& Params, FCortexCOJobRegistry& Registry)
	{
		FString AssetPath;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("asset_path is required"));
		}

		FCompileOverrides Overrides;
		FCortexCommandResult OptionsError;
		if (!ParseCompileOptions(Params, Overrides, OptionsError))
		{
			return OptionsError;
		}

		UCustomizableObject* Object = nullptr;
		FString ErrorCode;
		FString Error;
		if (!LoadCustomizableObject(AssetPath, Object, ErrorCode, Error))
		{
			return FCortexCommandRouter::Error(ErrorCode, Error);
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

		FCompilationOptions EffectiveOptions = GetCompilationOptions(*Root);
		ApplyCompileOverrides(EffectiveOptions, Overrides);
		const TSharedPtr<FJsonObject> EffectiveOptionsJson = CompileOptionsToJson(EffectiveOptions);

		if (TSharedPtr<FCortexCOJob> ExistingCompile = Registry.FindActiveCompileForRoot(Root))
		{
			// Explicit options must match the running compile; without options any running compile is reused.
			if (!Overrides.IsEmpty() && !CompileOptionsJsonEqual(ExistingCompile->Options, EffectiveOptionsJson))
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("job_id"), ExistingCompile->IdString);
				Details->SetStringField(TEXT("job_kind"), ExistingCompile->KindToString());
				if (ExistingCompile->Options.IsValid())
				{
					Details->SetObjectField(TEXT("compile_options"), ExistingCompile->Options);
				}
				return FCortexCommandRouter::Error(
					CortexCustomizableObjectErrorCodes::JobInProgress,
					TEXT("A compile with different options is already active for this CustomizableObject root"),
					Details);
			}
			TSharedPtr<FJsonObject> Data = MakeCompileResponse(Object, Root, ExistingCompile, true);
			return FCortexCommandRouter::Success(Data);
		}

		if (TSharedPtr<FCortexCOJob> ActiveOther = Registry.FindActiveForRootAny(Root))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("job_id"), ActiveOther->IdString);
			Details->SetStringField(TEXT("job_kind"), ActiveOther->KindToString());
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::JobInProgress,
				TEXT("Another Cortex job is active for this CustomizableObject root"),
				Details);
		}

		ICustomizableObjectEditorModule* EditorModule = ICustomizableObjectEditorModule::Get();
		if (EditorModule != nullptr && EditorModule->IsCompiling(*Root))
		{
			return FCortexCommandRouter::Error(
				CortexCustomizableObjectErrorCodes::CompileInProgress,
				TEXT("The CustomizableObject is already compiling"));
		}

		TSharedPtr<FCortexCOJob> Job = Registry.CreateJob(ECortexCOJobKind::Compile, Object->GetPathName());
		Job->RootObjectPath = Root->GetPathName();
		Job->RootObject.Reset(Root);
		Job->Options = EffectiveOptionsJson;
		Registry.RegisterJob(Job);
		Job->Status = TEXT("running");

		// Mutable preloads participating objects before its compiler checks for a base Object
		// node, and dereferences a missing root node. Refuse that graph in Cortex and surface the
		// compiler's normal diagnostic from the next game-thread pump.
		if (FindBaseObjectNode(Root) == nullptr)
		{
			TSharedPtr<FJsonObject> Diag = MakeShared<FJsonObject>();
			Diag->SetStringField(TEXT("severity"), TEXT("error"));
			Diag->SetStringField(TEXT("message"), TEXT("No base object node found"));
			Job->Diagnostics.Add(MakeShared<FJsonValueObject>(Diag));

			TSharedPtr<FJsonObject> Scalars = MakeShared<FJsonObject>();
			Scalars->SetStringField(TEXT("compile_result"), TEXT("errors"));
			Scalars->SetBoolField(TEXT("compiled"), false);
			Scalars->SetBoolField(TEXT("skipped"), false);
			Scalars->SetBoolField(TEXT("request_failed"), false);
			Scalars->SetNumberField(TEXT("error_count"), 1);
			Scalars->SetNumberField(TEXT("warning_count"), 0);
			Job->ResultScalars = Scalars;

			TWeakPtr<FCortexCOJob> WeakJob = Job;
			TWeakPtr<FCortexCOJobRegistry> WeakRegistry = Job->Registry;
			AsyncTask(ENamedThreads::GameThread, [WeakJob, WeakRegistry]()
			{
				TSharedPtr<FCortexCOJob> JobPtr = WeakJob.Pin();
				TSharedPtr<FCortexCOJobRegistry> RegistryPtr = WeakRegistry.Pin();
				if (JobPtr.IsValid() && !JobPtr->bTerminal && RegistryPtr.IsValid())
				{
					RegistryPtr->MarkTerminal(JobPtr, false, TEXT("Compile finished with errors"));
				}
			});
			return FCortexCommandRouter::Success(MakeCompileResponse(Object, Root, Job, false));
		}

		if (!EnqueueCompileForJob(Root, Job, Overrides, ErrorCode, Error))
		{
			Registry.MarkTerminal(Job, false, Error);
			return FCortexCommandRouter::Error(ErrorCode, Error);
		}

		TSharedPtr<FJsonObject> Data = MakeCompileResponse(Object, Root, Job, false);
		return FCortexCommandRouter::Success(Data);
	}
}
