#include "Misc/AutomationTest.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexTypes.h"
#include "Tests/CortexCOTestUtils.h"

namespace
{
	FString CortexCOCollectDiagnostics(const TSharedPtr<FJsonObject>& Result)
	{
		if (!Result.IsValid())
		{
			return FString();
		}
		const TArray<TSharedPtr<FJsonValue>>* Diagnostics = nullptr;
		if (!Result->TryGetArrayField(TEXT("diagnostics"), Diagnostics) || Diagnostics == nullptr)
		{
			return FString();
		}
		FString Text;
		for (const TSharedPtr<FJsonValue>& Value : *Diagnostics)
		{
			const TSharedPtr<FJsonObject> Diag = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Message;
			if (Diag.IsValid() && Diag->TryGetStringField(TEXT("message"), Message))
			{
				Text += Message + TEXT("\n");
			}
		}
		return Text;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOCompileDiagnosticsTest,
	"Cortex.CustomizableObject.Compile.HandleThenDiagnostics",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOCompileDiagnosticsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	const FString AssetPath = Folder / TEXT("CO_BadGraph");
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_BadGraph"));
	if (!TestNotNull(TEXT("CO is created"), Object))
	{
		return false;
	}
	UEdGraph* Graph = CortexCO::GetSourceGraph(Object);
	UEdGraphNode* BaseNode = CortexCO::FindBaseObjectNode(Object);
	if (!TestNotNull(TEXT("base node exists"), BaseNode))
	{
		return false;
	}
	Graph->RemoveNode(BaseNode);
	Graph->NotifyGraphChanged();

	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	const TSharedPtr<FJsonObject> CompileData = CortexCOTest::StartCompile(*this, *Handler, AssetPath);
	if (!TestNotNull(TEXT("compile returns a handle"), CompileData.Get()))
	{
		return false;
	}
	FString JobId;
	CompileData->TryGetStringField(TEXT("job_id"), JobId);
	FString Status;
	CompileData->TryGetStringField(TEXT("status"), Status);
	TestTrue(TEXT("compile answers immediately with a non-terminal job"), Status == TEXT("queued") || Status == TEXT("running"));
	const TSharedPtr<FJsonObject> Immediate = CortexCOTest::GetJob(*this, *Handler, JobId);
	FString ImmediateStatus;
	if (Immediate.IsValid())
	{
		Immediate->TryGetStringField(TEXT("status"), ImmediateStatus);
		TestTrue(TEXT("get_job in the calling frame is not terminal"), ImmediateStatus == TEXT("queued") || ImmediateStatus == TEXT("running"));
	}

	CortexCOTest::AddJobWait(*this, Handler, JobId, 120.0,
		[this, Scope, Handler, JobId](const TSharedPtr<FJsonObject>& Summary)
		{
			FString TerminalStatus;
			Summary->TryGetStringField(TEXT("status"), TerminalStatus);
			TestEqual(TEXT("failed compile ends failed"), TerminalStatus, FString(TEXT("failed")));
			const TSharedPtr<FJsonObject>* Result = nullptr;
			if (TestTrue(TEXT("failed compile has result"),
				Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr))
			{
				TestEqual(TEXT("compile_result is errors"), (*Result)->GetStringField(TEXT("compile_result")), FString(TEXT("errors")));
				const FString Diagnostics = CortexCOCollectDiagnostics(*Result);
				TestTrue(TEXT("diagnostics include missing base node"),
					Diagnostics.Contains(TEXT("No base object node found")));
			}
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOCompileFixtureTest,
	"Cortex.CustomizableObject.Compile.FixtureSucceeds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOCompileFixtureTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	TSharedPtr<CortexCOTest::FScope> Scope = MakeShared<CortexCOTest::FScope>(Folder);
	const FString AssetPath = Folder / TEXT("CO_Character");
	if (!TestNotNull(TEXT("CO is created"), CortexCOTest::CreateCustomizableObject(*Scope, Folder, TEXT("CO_Character"))))
	{
		return false;
	}
	TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	if (!CortexCOTest::BuildCharacterFixture(*this, *Handler, AssetPath))
	{
		return false;
	}

	// Unknown job id.
	TSharedPtr<FJsonObject> UnknownParams = CortexCOTest::MakeJson();
	UnknownParams->SetStringField(TEXT("job_id"), TEXT("00000000-0000-0000-0000-000000000000"));
	const FCortexCommandResult Unknown = CortexCOTest::Run(*Handler, TEXT("get_job"), UnknownParams);
	TestFalse(TEXT("unknown job is refused"), Unknown.bSuccess);
	TestEqual(TEXT("unknown job reports JOB_NOT_FOUND"), Unknown.ErrorCode, CortexErrorCodes::JobNotFound);

	const TSharedPtr<FJsonObject> CompileData = CortexCOTest::StartCompile(*this, *Handler, AssetPath);
	if (!TestNotNull(TEXT("compile returns a handle"), CompileData.Get()))
	{
		return false;
	}
	FString JobId;
	CompileData->TryGetStringField(TEXT("job_id"), JobId);

	TSharedPtr<FJsonObject> DuplicateParams = CortexCOTest::MakeJson();
	DuplicateParams->SetStringField(TEXT("asset_path"), AssetPath);
	const FCortexCommandResult Duplicate = CortexCOTest::Run(*Handler, TEXT("compile"), DuplicateParams);
	TestTrue(TEXT("second compile while active is accepted"), Duplicate.bSuccess);
	if (Duplicate.bSuccess)
	{
		TestEqual(TEXT("second compile reuses the active job"), Duplicate.Data->GetStringField(TEXT("job_id")), JobId);
		TestTrue(TEXT("second compile reports reused"), Duplicate.Data->GetBoolField(TEXT("reused")));
	}

	CortexCOTest::AddJobWait(*this, Handler, JobId, 240.0,
		[this, Scope, Handler, JobId](const TSharedPtr<FJsonObject>& Summary)
		{
			FString TerminalStatus;
			Summary->TryGetStringField(TEXT("status"), TerminalStatus);
			if (TerminalStatus != TEXT("succeeded"))
			{
				const TSharedPtr<FJsonObject>* Result = nullptr;
				FString Detail = CortexCOTest::Serialize(Summary);
				if (Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr)
				{
					Detail += TEXT(" diagnostics=") + CortexCOCollectDiagnostics(*Result);
				}
				TestEqual(*FString::Printf(TEXT("fixture compiles: %s"), *Detail), TerminalStatus, FString(TEXT("succeeded")));
				return;
			}
			const TSharedPtr<FJsonObject>* Result = nullptr;
			if (TestTrue(TEXT("successful compile has result"),
				Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr))
			{
				TestTrue(TEXT("compiled flag is true"), (*Result)->GetBoolField(TEXT("compiled")));
				TestTrue(TEXT("compile_result is success or warnings"),
					(*Result)->GetStringField(TEXT("compile_result")) == TEXT("success")
					|| (*Result)->GetStringField(TEXT("compile_result")) == TEXT("warnings"));
			}
		});
	return true;
}
