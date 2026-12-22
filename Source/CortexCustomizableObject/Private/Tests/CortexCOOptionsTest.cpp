#include "Misc/AutomationTest.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "CortexTypes.h"
#include "EdGraph/EdGraph.h"
#include "MuCO/CustomizableObject.h"
#include "Operations/CortexCOAsset.h"
#include "Tests/CortexCOTestUtils.h"

namespace
{
	TSharedPtr<FJsonObject> CortexCOCompileParamsWithOptions(const FString& AssetPath, const TSharedPtr<FJsonObject>& Options)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		if (Options.IsValid())
		{
			Params->SetObjectField(TEXT("options"), Options);
		}
		return Params;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOCompileOptionsValidationTest,
	"Cortex.CustomizableObject.Options.CompileValidationReuseAndFailureReporting",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOCompileOptionsValidationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_Options"));
	UCustomizableObject* NoBase = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_OptionsNoBase"));
	if (!TestNotNull(TEXT("object is created"), Object) || !TestNotNull(TEXT("no-base object is created"), NoBase))
	{
		return false;
	}
	const FString AssetPath = Folder / TEXT("CO_Options");

	// Validation is reported before any job exists.
	struct FBadCase
	{
		const TCHAR* Field;
		TSharedPtr<FJsonValue> Value;
		const TCHAR* ExpectedCode;
	};
	const TArray<FBadCase> BadCases = {
		{ TEXT("optimization_level"), MakeShared<FJsonValueNumber>(3), TEXT("INVALID_VALUE") },
		{ TEXT("optimization_level"), MakeShared<FJsonValueNumber>(-1), TEXT("INVALID_VALUE") },
		{ TEXT("optimization_level"), MakeShared<FJsonValueNumber>(1.5), TEXT("INVALID_VALUE") },
		{ TEXT("optimization_level"), MakeShared<FJsonValueString>(TEXT("max")), TEXT("INVALID_VALUE") },
		{ TEXT("texture_compression"), MakeShared<FJsonValueString>(TEXT("ultra")), TEXT("INVALID_VALUE") },
		{ TEXT("min_disk_mips"), MakeShared<FJsonValueNumber>(-2), TEXT("INVALID_VALUE") },
		{ TEXT("embedded_data_bytes_limit"), MakeShared<FJsonValueNumber>(-1), TEXT("INVALID_VALUE") },
		{ TEXT("gather_references"), MakeShared<FJsonValueString>(TEXT("yes")), TEXT("INVALID_VALUE") },
		{ TEXT("num_high_res_image_mips"), MakeShared<FJsonValueNumber>(2), TEXT("INVALID_FIELD") },
	};
	for (const FBadCase& Case : BadCases)
	{
		TSharedPtr<FJsonObject> Options = CortexCOTest::MakeJson();
		Options->SetField(Case.Field, Case.Value);
		const FCortexCommandResult Result = CortexCOTest::Run(*Handler, TEXT("compile"), CortexCOCompileParamsWithOptions(AssetPath, Options));
		TestFalse(*FString::Printf(TEXT("compile option %s is refused"), Case.Field), Result.bSuccess);
		TestEqual(*FString::Printf(TEXT("compile option %s error code"), Case.Field), Result.ErrorCode, FString(Case.ExpectedCode));
	}
	TSharedPtr<FJsonObject> NotObject = CortexCOTest::MakeJson();
	NotObject->SetStringField(TEXT("asset_path"), AssetPath);
	NotObject->SetStringField(TEXT("options"), TEXT("fast"));
	TestEqual(TEXT("options must be an object"), CortexCOTest::Run(*Handler, TEXT("compile"), NotObject).ErrorCode, CortexErrorCodes::InvalidField);

	// A valid compile starts; an identical duplicate reuses it, a differently-configured duplicate is refused.
	TSharedPtr<FJsonObject> Options = CortexCOTest::MakeJson();
	Options->SetNumberField(TEXT("optimization_level"), 1);
	const FCortexCommandResult First = CortexCOTest::Run(*Handler, TEXT("compile"), CortexCOCompileParamsWithOptions(AssetPath, Options));
	if (!TestTrue(*FString::Printf(TEXT("compile with options starts: %s"), *First.ErrorMessage), First.bSuccess))
	{
		return false;
	}
	const FString JobId = First.Data->GetStringField(TEXT("job_id"));
	const FCortexCommandResult Same = CortexCOTest::Run(*Handler, TEXT("compile"), CortexCOCompileParamsWithOptions(AssetPath, Options));
	if (TestTrue(TEXT("identical duplicate succeeds"), Same.bSuccess))
	{
		TestEqual(TEXT("identical duplicate reuses the job"), Same.Data->GetStringField(TEXT("job_id")), JobId);
		TestTrue(TEXT("identical duplicate reports reused"), Same.Data->GetBoolField(TEXT("reused")));
	}
	TSharedPtr<FJsonObject> OtherOptions = CortexCOTest::MakeJson();
	OtherOptions->SetNumberField(TEXT("optimization_level"), 2);
	const FCortexCommandResult Different = CortexCOTest::Run(*Handler, TEXT("compile"), CortexCOCompileParamsWithOptions(AssetPath, OtherOptions));
	TestFalse(TEXT("a duplicate with different options is refused"), Different.bSuccess);
	TestEqual(TEXT("different options are JOB_IN_PROGRESS"), Different.ErrorCode, CortexCustomizableObjectErrorCodes::JobInProgress);
	const FCortexCommandResult NoOptionsDuplicate = CortexCOTest::Run(*Handler, TEXT("compile"), CortexCOCompileParamsWithOptions(AssetPath, nullptr));
	TestTrue(TEXT("a duplicate without options reuses whatever is running (legacy behavior)"),
		NoOptionsDuplicate.bSuccess && NoOptionsDuplicate.Data->GetBoolField(TEXT("reused")));

	// Failure path: the graph has no base node; options are still reported on the failed job.
	UEdGraph* Graph = CortexCO::GetSourceGraph(NoBase);
	UEdGraphNode* BaseNode = CortexCO::FindBaseObjectNode(NoBase);
	if (!TestTrue(TEXT("no-base fixture graph exists"), Graph != nullptr && BaseNode != nullptr))
	{
		return false;
	}
	Graph->RemoveNode(BaseNode);
	TSharedPtr<FJsonObject> FailOptions = CortexCOTest::MakeJson();
	FailOptions->SetNumberField(TEXT("min_disk_mips"), 5);
	FailOptions->SetStringField(TEXT("texture_compression"), TEXT("high_quality"));
	const FCortexCommandResult Failing = CortexCOTest::Run(*Handler, TEXT("compile"),
		CortexCOCompileParamsWithOptions(Folder / TEXT("CO_OptionsNoBase"), FailOptions));
	if (!TestTrue(TEXT("no-base compile answers with a job"), Failing.bSuccess))
	{
		return false;
	}
	const FString FailingJobId = Failing.Data->GetStringField(TEXT("job_id"));

	CortexCOTest::AddJobWait(*this, Handler, FailingJobId, 120.0,
		[this, Handler, JobId](const TSharedPtr<FJsonObject>& FailedSummary)
		{
			TestEqual(TEXT("no-base compile fails"), FailedSummary->GetStringField(TEXT("status")), FString(TEXT("failed")));
			const TSharedPtr<FJsonObject>* Result = nullptr;
			if (TestTrue(TEXT("failed job carries a result"), FailedSummary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr))
			{
				const TSharedPtr<FJsonObject>* Reported = nullptr;
				if (TestTrue(TEXT("failed job still reports compile_options"),
					(*Result)->TryGetObjectField(TEXT("compile_options"), Reported) && Reported != nullptr))
				{
					TestEqual(TEXT("min_disk_mips reported on failure"), static_cast<int32>((*Reported)->GetNumberField(TEXT("min_disk_mips"))), 5);
					TestEqual(TEXT("texture_compression reported on failure"),
						(*Reported)->GetStringField(TEXT("texture_compression")), FString(TEXT("high_quality")));
				}
			}
			CortexCOTest::AddJobWait(*this, Handler, JobId, 240.0,
				[this](const TSharedPtr<FJsonObject>& Summary)
				{
					const TSharedPtr<FJsonObject>* Result = nullptr;
					if (TestTrue(TEXT("first compile reaches a terminal result"),
						Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr))
					{
						const TSharedPtr<FJsonObject>* Reported = nullptr;
						if (TestTrue(TEXT("first compile reports compile_options"),
							(*Result)->TryGetObjectField(TEXT("compile_options"), Reported) && Reported != nullptr))
						{
							TestEqual(TEXT("optimization_level reported"), static_cast<int32>((*Reported)->GetNumberField(TEXT("optimization_level"))), 1);
						}
					}
				});
		});
	return true;
}
