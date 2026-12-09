#include "Misc/AutomationTest.h"

#include "CortexBPCommandHandler.h"
#include "CortexBPList119TestUtils.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

/**
 * Issue 341 item 4: finding a Blueprint by name used to need a filesystem search or a loaded scope. blueprint.list
 * accepts `name_filter`, a case-insensitive substring of the asset name, combined with the existing filters.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPIssue341ListNameFilterTest,
	"Cortex.Blueprint.Issue341.List.NameFilter",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexBPIssue341ListNameFilterTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPList119Test;

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	const FString Dir = FString::Printf(TEXT("/Game/Temp/Cortex341/List/%s"), *Suffix);
	const FString Alpha = FString::Printf(TEXT("BP_Issue341Alpha_%s"), *Suffix);
	const FString Beta = FString::Printf(TEXT("BP_Issue341Beta_%s"), *Suffix);
	const FString Gamma = FString::Printf(TEXT("BP_Issue341Gamma_%s"), *Suffix);

	FCortexBPCommandHandler Handler;
	int32 CreatedCount = 0;
	for (const FString& Name : { Alpha, Beta, Gamma })
	{
		if (CreateBlueprint(Handler, Dir, Name, TEXT("Actor"), FString()))
		{
			++CreatedCount;
		}
	}
	if (!TestEqual(TEXT("the three fixture Blueprints were created"), CreatedCount, 3))
	{
		// Delete by name: create can register an asset before failing to save it, so its result is not the proof that
		// nothing was left behind. A partial folder would contaminate the shared inventory for the tests that follow.
		for (const FString& Name : { Alpha, Beta, Gamma })
		{
			DeleteBlueprint(Handler, Dir, Name);
		}
		RemoveTestDirectory(Dir);
		return false;
	}

	auto RunFiltered = [&Handler, &Dir](const TCHAR* NameFilter) -> FCortexCommandResult
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("path"), Dir);
		Params->SetStringField(TEXT("name_filter"), NameFilter);
		return Handler.Execute(TEXT("list"), Params);
	};

	// A substring selects one asset, and every returned row really contains it.
	{
		const FCortexCommandResult Result = RunFiltered(TEXT("Beta"));
		if (TestTrue(FString::Printf(TEXT("a name_filter list succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
		{
			TestEqual(TEXT("the substring selects one Blueprint"), static_cast<int32>(Result.Data->GetNumberField(TEXT("count"))), 1);
			TestTrue(TEXT("the selected Blueprint is the named one"), RowNames(Result) == TArray<FString>{ Beta });
		}
	}

	// The match is case-insensitive and still filters, rather than being ignored.
	{
		const FCortexCommandResult Result = RunFiltered(TEXT("issue341beta"));
		if (TestTrue(FString::Printf(TEXT("a lowercase name_filter list succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
		{
			TestTrue(TEXT("the match is case-insensitive"), RowNames(Result) == TArray<FString>{ Beta });
		}
	}

	// A common substring keeps every matching asset, so the filter is not an exact-name lookup.
	{
		const FCortexCommandResult Result = RunFiltered(TEXT("ISSUE341"));
		if (TestTrue(FString::Printf(TEXT("the common substring list succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
		{
			TArray<FString> Expected;
			Expected.Add(Alpha);
			Expected.Add(Beta);
			Expected.Add(Gamma);
			Expected.Sort();
			TestTrue(TEXT("every matching Blueprint is returned"), RowNames(Result) == Expected);
		}
	}

	// A substring that matches nothing returns no rows, not the whole folder.
	{
		const FCortexCommandResult Result = RunFiltered(TEXT("NoSuchBlueprint"));
		if (TestTrue(FString::Printf(TEXT("the non-matching list succeeds: %s"), *Result.ErrorMessage), Result.bSuccess))
		{
			TestEqual(TEXT("a non-matching filter returns no rows"), static_cast<int32>(Result.Data->GetNumberField(TEXT("count"))), 0);
		}
	}

	// A non-string filter is refused instead of being ignored.
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("path"), Dir);
		Params->SetNumberField(TEXT("name_filter"), 3);
		const FCortexCommandResult Result = Handler.Execute(TEXT("list"), Params);
		TestFalse(TEXT("a non-string name_filter is refused"), Result.bSuccess);
		TestEqual(TEXT("the refusal is INVALID_FIELD"), Result.ErrorCode, CortexErrorCodes::InvalidField);
	}

	DeleteBlueprint(Handler, Dir, Alpha);
	DeleteBlueprint(Handler, Dir, Beta);
	DeleteBlueprint(Handler, Dir, Gamma);
	RemoveTestDirectory(Dir);
	return true;
}
