#include "Misc/AutomationTest.h"

#include "CortexMetaSoundTestUtils.h"

namespace
{
	TSharedPtr<FJsonObject> FindDiagnostic(
		const TSharedPtr<FJsonObject>& Report,
		const TCHAR* Code,
		const TCHAR* Pin)
	{
		const TArray<TSharedPtr<FJsonValue>>* Diagnostics = CortexMetaSoundTest::ArrayField(Report, TEXT("diagnostics"));
		if (Diagnostics == nullptr)
		{
			return nullptr;
		}

		for (const TSharedPtr<FJsonValue>& Value : *Diagnostics)
		{
			const TSharedPtr<FJsonObject> Diagnostic = Value.IsValid() ? Value->AsObject() : nullptr;
			FString CandidateCode;
			FString CandidatePin;
			if (Diagnostic.IsValid()
				&& Diagnostic->TryGetStringField(TEXT("code"), CandidateCode)
				&& CandidateCode == Code
				&& Diagnostic->TryGetStringField(TEXT("pin"), CandidatePin)
				&& (Pin == nullptr || CandidatePin == Pin))
			{
				return Diagnostic;
			}
		}
		return nullptr;
	}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundCompileStructureTest,
	"Cortex.MetaSound.Compile.Structure",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundCompileStructureTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexMetaSoundCommandHandler Handler;
	const FString AssetPath = CortexMetaSoundTest::MakeAssetPath(TEXT("MS_Compile"));

	if (!TestNotNull(TEXT("create_source returns data"),
		CortexMetaSoundTest::CreateSource(*this, Handler, AssetPath, TEXT("mono"), false, false).Get()))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> Fresh = CortexMetaSoundTest::Compile(*this, Handler, AssetPath);
	if (TestNotNull(TEXT("compile returns a report for a fresh source"), Fresh.Get()))
	{
		TestFalse(TEXT("an unconnected source does not compile"), Fresh->GetBoolField(TEXT("compiled")));
		TestTrue(TEXT("at least one error is reported"), Fresh->GetIntegerField(TEXT("error_count")) > 0);

		const TSharedPtr<FJsonObject> Missing = FindDiagnostic(Fresh, TEXT("MISSING_REQUIRED_INPUT"), nullptr);
		if (TestNotNull(TEXT("the missing audio output is reported with its pin"), Missing.Get()))
		{
			TestTrue(TEXT("the diagnostic names the audio pin"),
				Missing->GetStringField(TEXT("pin")).Contains(TEXT("Audio:0")));
			TestFalse(TEXT("the diagnostic names a node"), Missing->GetStringField(TEXT("node_name")).IsEmpty());
			TestFalse(TEXT("the diagnostic names a node id"), Missing->GetStringField(TEXT("node_id")).IsEmpty());
			TestEqual(TEXT("the diagnostic is an error"), Missing->GetStringField(TEXT("severity")), TEXT("error"));
		}
	}

	if (!CortexMetaSoundTest::BuildSineSource(*this, Handler, AssetPath))
	{
		CortexMetaSoundTest::DeleteAsset(AssetPath);
		return false;
	}

	const TSharedPtr<FJsonObject> Connected = CortexMetaSoundTest::Compile(*this, Handler, AssetPath);
	if (TestNotNull(TEXT("compile returns a report after connecting"), Connected.Get()))
	{
		TestTrue(TEXT("the connected source compiles"), Connected->GetBoolField(TEXT("compiled")));
		TestEqual(TEXT("no diagnostic remains"), Connected->GetIntegerField(TEXT("total_count")), 0);
	}

	CortexMetaSoundTest::DeleteAsset(AssetPath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundCompileLimitTest,
	"Cortex.MetaSound.Compile.DiagnosticLimit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundCompileLimitTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexMetaSoundCommandHandler Handler;
	const FString AssetPath = CortexMetaSoundTest::MakeAssetPath(TEXT("MS_CompileLimit"));

	if (!TestNotNull(TEXT("create stereo source returns data"),
		CortexMetaSoundTest::CreateSource(*this, Handler, AssetPath, TEXT("stereo"), false, false).Get()))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> Report = CortexMetaSoundTest::Compile(*this, Handler, AssetPath, /*DiagnosticLimit=*/1);
	if (TestNotNull(TEXT("compile returns a report"), Report.Get()))
	{
		TestTrue(TEXT("more than one diagnostic exists"), Report->GetIntegerField(TEXT("total_count")) >= 2);
		TestTrue(TEXT("the report is truncated to the limit"), Report->GetBoolField(TEXT("truncated")));
		TestEqual(TEXT("only one diagnostic is returned"),
			CortexMetaSoundTest::ArrayField(Report, TEXT("diagnostics"))->Num(), 1);
	}

	CortexMetaSoundTest::DeleteAsset(AssetPath);
	return true;
}
