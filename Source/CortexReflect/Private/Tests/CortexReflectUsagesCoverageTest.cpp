// #298: find_usages partial-coverage reporting. A partial scan must not look exhaustive, the unscanned list must be
// bounded while its count stays truthful, and the scan budget must reach the candidates that can contain the symbol
// before unrelated loaded Blueprints consume it.

#include "Misc/AutomationTest.h"

#include "CortexReflectIssue122TestSupport.h"
#include "CortexReflectIssue122TestTypes.h"
#include "CortexTypes.h"
#include "GameFramework/Character.h"

namespace CortexIssue298UsagesTest
{
	using namespace CortexIssue122ReflectTest;

	TSharedPtr<FJsonObject> FindUsagesParams(
		const FString& Symbol,
		const FString& ClassName,
		const FString& Scope,
		const FString& PathFilter,
		const bool bDeepScan,
		const int32 MaxBlueprints = 0,
		const int32 NotScannedLimit = -1)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("symbol"), Symbol);
		Params->SetStringField(TEXT("class_name"), ClassName);
		Params->SetStringField(TEXT("scope"), Scope);
		Params->SetStringField(TEXT("path_filter"), PathFilter);
		Params->SetBoolField(TEXT("deep_scan"), bDeepScan);
		if (MaxBlueprints > 0)
		{
			Params->SetNumberField(TEXT("max_blueprints"), MaxBlueprints);
		}
		if (NotScannedLimit >= 0)
		{
			Params->SetNumberField(TEXT("not_scanned_limit"), NotScannedLimit);
		}
		return Params;
	}

	int32 IntField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		int32 Value = -1;
		if (Object.IsValid())
		{
			Object->TryGetNumberField(Field, Value);
		}
		return Value;
	}

	FString StringField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		FString Value;
		if (Object.IsValid())
		{
			Object->TryGetStringField(Field, Value);
		}
		return Value;
	}

	bool BoolField(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		bool Value = false;
		if (Object.IsValid())
		{
			Object->TryGetBoolField(Field, Value);
		}
		return Value;
	}

	TSharedPtr<FJsonObject> FindUsage(const TSharedPtr<FJsonObject>& Data, const FString& AssetPath)
	{
		for (const TSharedPtr<FJsonObject>& Usage : Objects(Data, TEXT("usages")))
		{
			if (Usage.IsValid() && Usage->GetStringField(TEXT("asset_path")) == AssetPath)
			{
				return Usage;
			}
		}
		return nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectFindUsagesCoveragePartialTest,
	"Cortex.Reflect.FindUsages.CoveragePartialNotScannedCap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectFindUsagesCoveragePartialTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue298UsagesTest;
	FFixture Fixture;

	const int32 CandidateCount = 21;
	TArray<UObject*> Candidates;
	for (int32 Index = 0; Index < CandidateCount; ++Index)
	{
		UBlueprint* Candidate = Fixture.MakeBlueprint(
			FString::Printf(TEXT("BP_Coverage_%02d"), Index), ACharacter::StaticClass());
		if (!TestNotNull(TEXT("Coverage candidate Blueprint"), Candidate)
			|| !TestTrue(TEXT("Coverage candidate saved"), Fixture.SaveAsset(Candidate)))
		{
			return false;
		}
		Candidates.Add(Candidate);
	}
	Fixture.RegisterSavedFiles();
	if (!TestTrue(TEXT("Coverage candidates unloaded"), FFixture::Unload(Candidates)))
	{
		return false;
	}

	const FCortexCommandResult Partial = Run(TEXT("find_usages"),
		FindUsagesParams(TEXT("JumpMaxHoldTime"), TEXT("ACharacter"), TEXT("derived"), Fixture.Dir, false));
	if (!TestTrue(TEXT("Partial find_usages succeeds"), Partial.bSuccess))
	{
		return false;
	}

	TestEqual(TEXT("Partial coverage is reported"),
		StringField(Partial.Data, TEXT("coverage")), FString(TEXT("partial")));
	const FString CoverageMessage = StringField(Partial.Data, TEXT("coverage_message"));
	TestTrue(TEXT("Partial coverage message names deep_scan"), CoverageMessage.Contains(TEXT("deep_scan")));
	TestEqual(TEXT("Partial scan inspects no unloaded candidate"),
		IntField(Partial.Data, TEXT("blueprints_scanned")), 0);
	TestEqual(TEXT("Partial scan counts every candidate"),
		IntField(Partial.Data, TEXT("total_candidates")), CandidateCount);

	const TSharedPtr<FJsonObject>* NotScanned = nullptr;
	if (!TestTrue(TEXT("Partial not_scanned present"),
		Partial.Data->TryGetObjectField(TEXT("not_scanned"), NotScanned)))
	{
		return false;
	}
	TestEqual(TEXT("not_scanned.count is the full count"),
		IntField(*NotScanned, TEXT("count")), CandidateCount);
	TArray<FString> ListedPaths = Strings(*NotScanned, TEXT("paths"));
	TestEqual(TEXT("not_scanned.paths is capped at 20"), ListedPaths.Num(), 20);
	if (TestTrue(TEXT("paths_truncated present"), (*NotScanned)->HasField(TEXT("paths_truncated"))))
	{
		TestTrue(TEXT("paths_truncated is set"), BoolField(*NotScanned, TEXT("paths_truncated")));
	}

	TArray<FString> SortedPaths = ListedPaths;
	SortedPaths.Sort();
	TestTrue(TEXT("not_scanned.paths is deterministic"), ListedPaths == SortedPaths);
	TestFalse(TEXT("the capped tail is omitted"),
		ListedPaths.Contains(Fixture.AssetPath(TEXT("BP_Coverage_20"))));

	const FCortexCommandResult Full = Run(TEXT("find_usages"),
		FindUsagesParams(TEXT("JumpMaxHoldTime"), TEXT("ACharacter"), TEXT("derived"), Fixture.Dir, false, 0, 100));
	if (!TestTrue(TEXT("Full not_scanned find_usages succeeds"), Full.bSuccess))
	{
		return false;
	}
	const TSharedPtr<FJsonObject>* FullNotScanned = nullptr;
	if (!TestTrue(TEXT("Full not_scanned present"),
		Full.Data->TryGetObjectField(TEXT("not_scanned"), FullNotScanned)))
	{
		return false;
	}
	const TArray<FString> FullPaths = Strings(*FullNotScanned, TEXT("paths"));
	TestEqual(TEXT("not_scanned_limit lists every path"), FullPaths.Num(), CandidateCount);
	TestTrue(TEXT("the capped tail is listed with a raised limit"),
		FullPaths.Contains(Fixture.AssetPath(TEXT("BP_Coverage_20"))));
	TestFalse(TEXT("a raised limit is not flagged as truncated"), BoolField(*FullNotScanned, TEXT("paths_truncated")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectFindUsagesCoverageCompleteTest,
	"Cortex.Reflect.FindUsages.CoverageComplete",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectFindUsagesCoverageCompleteTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue298UsagesTest;
	FFixture Fixture;

	const int32 CandidateCount = 3;
	TArray<UObject*> Candidates;
	for (int32 Index = 0; Index < CandidateCount; ++Index)
	{
		UBlueprint* Candidate = Fixture.MakeBlueprint(
			FString::Printf(TEXT("BP_Complete_%02d"), Index), ACharacter::StaticClass());
		if (!TestNotNull(TEXT("Complete candidate Blueprint"), Candidate)
			|| !TestTrue(TEXT("Complete candidate saved"), Fixture.SaveAsset(Candidate)))
		{
			return false;
		}
		Candidates.Add(Candidate);
	}
	Fixture.RegisterSavedFiles();
	if (!TestTrue(TEXT("Complete candidates unloaded"), FFixture::Unload(Candidates)))
	{
		return false;
	}

	const FCortexCommandResult Result = Run(TEXT("find_usages"),
		FindUsagesParams(TEXT("JumpMaxHoldTime"), TEXT("ACharacter"), TEXT("derived"), Fixture.Dir, true));
	if (!TestTrue(TEXT("Complete find_usages succeeds"), Result.bSuccess))
	{
		return false;
	}

	TestEqual(TEXT("Complete coverage is reported"),
		StringField(Result.Data, TEXT("coverage")), FString(TEXT("complete")));
	TestFalse(TEXT("Complete coverage has no message"), Result.Data->HasField(TEXT("coverage_message")));
	TestEqual(TEXT("Complete scan inspects every candidate"),
		IntField(Result.Data, TEXT("blueprints_scanned")), CandidateCount);
	TestEqual(TEXT("Complete scan counts every candidate"),
		IntField(Result.Data, TEXT("total_candidates")), CandidateCount);

	const TSharedPtr<FJsonObject>* NotScanned = nullptr;
	if (!TestTrue(TEXT("Complete not_scanned present"),
		Result.Data->TryGetObjectField(TEXT("not_scanned"), NotScanned)))
	{
		return false;
	}
	TestEqual(TEXT("Complete scan has no unscanned candidate"), IntField(*NotScanned, TEXT("count")), 0);
	TestEqual(TEXT("Complete scan lists no path"), Strings(*NotScanned, TEXT("paths")).Num(), 0);
	TestFalse(TEXT("Complete scan is not flagged as truncated"), BoolField(*NotScanned, TEXT("paths_truncated")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectFindUsagesDependencyPriorityTest,
	"Cortex.Reflect.FindUsages.DependencyPriority",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectFindUsagesDependencyPriorityTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue298UsagesTest;
	FFixture Fixture;

	UBlueprint* Owner = Fixture.MakeBlueprint(TEXT("BP_Owner"), AActor::StaticClass());
	if (!TestNotNull(TEXT("Owner Blueprint"), Owner)
		|| !TestNotNull(TEXT("Owner function graph"), FFixture::AddFunctionGraphTo(Owner, TEXT("GetValue"), true)))
	{
		return false;
	}
	FKismetEditorUtilities::CompileBlueprint(Owner);
	if (!TestNotNull(TEXT("Owner generated class"), Owner->GeneratedClass.Get())
		|| !TestTrue(TEXT("Owner saved"), Fixture.SaveAsset(Owner)))
	{
		return false;
	}

	UBlueprint* Referencer = Fixture.MakeBlueprint(TEXT("BP_Referencer"), AActor::StaticClass());
	if (!TestNotNull(TEXT("Referencer Blueprint"), Referencer)
		|| !TestNotNull(TEXT("Referencer event graph"), FFixture::EventGraph(Referencer))
		|| !TestNotNull(TEXT("Referencer call node"),
			FFixture::AddTypedCall(FFixture::EventGraph(Referencer), TEXT("GetValue"), Owner->GeneratedClass)))
	{
		return false;
	}
	FKismetEditorUtilities::CompileBlueprint(Referencer);
	if (!TestTrue(TEXT("Referencer saved"), Fixture.SaveAsset(Referencer)))
	{
		return false;
	}
	const FString ReferencerPath = Referencer->GetPathName();

	// A loaded derived Blueprint without a saved package dependency: the pre-fix scan order lets it consume the whole
	// budget before the registry-known referencer is reached.
	UBlueprint* Child = Fixture.MakeBlueprint(TEXT("BP_Child"), Owner->GeneratedClass);
	if (!TestNotNull(TEXT("Child Blueprint"), Child))
	{
		return false;
	}
	const FString ChildPath = Child->GetPathName();

	Fixture.RegisterSavedFiles();
	if (!TestTrue(TEXT("Referencer unloaded"), FFixture::Unload({Referencer}))
		|| !TestNull(TEXT("Referencer no longer loaded"), FindObject<UBlueprint>(nullptr, *ReferencerPath)))
	{
		return false;
	}

	const FCortexCommandResult Result = Run(TEXT("find_usages"),
		FindUsagesParams(TEXT("GetValue"), Owner->GetPathName(), TEXT("all"), Fixture.Dir, true, 1));
	if (!TestTrue(TEXT("Priority find_usages succeeds"), Result.bSuccess))
	{
		return false;
	}

	TestEqual(TEXT("The single-budget scan inspects one candidate"),
		IntField(Result.Data, TEXT("blueprints_scanned")), 1);
	TestEqual(TEXT("Coverage is partial"), StringField(Result.Data, TEXT("coverage")), FString(TEXT("partial")));
	TestNotNull(TEXT("The saved referencer is scanned before the loaded child"), FindUsage(Result.Data, ReferencerPath).Get());

	const TSharedPtr<FJsonObject>* NotScanned = nullptr;
	if (!TestTrue(TEXT("Priority not_scanned present"),
		Result.Data->TryGetObjectField(TEXT("not_scanned"), NotScanned)))
	{
		return false;
	}
	TestEqual(TEXT("One candidate is left unscanned"), IntField(*NotScanned, TEXT("count")), 1);
	TestTrue(TEXT("The unscanned candidate is the child"),
		Strings(*NotScanned, TEXT("paths")).Contains(ChildPath));
	TestEqual(TEXT("Both candidates are counted"), IntField(Result.Data, TEXT("total_candidates")), 2);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectFindUsagesCoverageAdviceTest,
	"Cortex.Reflect.FindUsages.CoverageAdviceMixedLoadedUnloaded",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectFindUsagesCoverageAdviceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexIssue298UsagesTest;
	FFixture Fixture;

	// One saved candidate stays loaded and is inspected first; the three unloaded candidates are behind it in the
	// ordered list. The reporter's shape: a scan budget spent on loaded candidates while unloaded ones remain.
	const int32 UnloadedCount = 3;
	TArray<UObject*> UnloadedCandidates;
	TArray<UObject*> AllCandidates;
	for (int32 Index = 0; Index < UnloadedCount; ++Index)
	{
		UBlueprint* Candidate = Fixture.MakeBlueprint(
			FString::Printf(TEXT("BP_Advice_Unloaded_%02d"), Index), ACharacter::StaticClass());
		if (!TestNotNull(TEXT("Unloaded advice candidate"), Candidate)
			|| !TestTrue(TEXT("Unloaded advice candidate saved"), Fixture.SaveAsset(Candidate)))
		{
			return false;
		}
		UnloadedCandidates.Add(Candidate);
		AllCandidates.Add(Candidate);
	}
	UBlueprint* LoadedCandidate = Fixture.MakeBlueprint(TEXT("BP_Advice_Loaded"), ACharacter::StaticClass());
	if (!TestNotNull(TEXT("Loaded advice candidate"), LoadedCandidate)
		|| !TestTrue(TEXT("Loaded advice candidate saved"), Fixture.SaveAsset(LoadedCandidate)))
	{
		return false;
	}
	AllCandidates.Add(LoadedCandidate);

	Fixture.RegisterSavedFiles();
	if (!TestTrue(TEXT("Unloaded advice candidates unloaded"), FFixture::Unload(UnloadedCandidates)))
	{
		return false;
	}

	const FCortexCommandResult Result = Run(TEXT("find_usages"),
		FindUsagesParams(TEXT("JumpMaxHoldTime"), TEXT("ACharacter"), TEXT("derived"), Fixture.Dir, false, 1));
	if (!TestTrue(TEXT("Advice find_usages succeeds"), Result.bSuccess))
	{
		return false;
	}

	TestEqual(TEXT("One loaded candidate is inspected"),
		IntField(Result.Data, TEXT("blueprints_scanned")), 1);
	const TSharedPtr<FJsonObject>* NotScanned = nullptr;
	if (!TestTrue(TEXT("Advice not_scanned present"),
		Result.Data->TryGetObjectField(TEXT("not_scanned"), NotScanned)))
	{
		return false;
	}
	TestEqual(TEXT("Every unloaded candidate is reported"),
		IntField(*NotScanned, TEXT("count")), UnloadedCount);

	// The budget cannot inspect an unloaded candidate; only deep_scan can. Advising max_blueprints would cost the
	// caller a wasted round trip, which is the report's complaint in message form.
	const FString CoverageMessage = StringField(Result.Data, TEXT("coverage_message"));
	TestTrue(TEXT("The message names deep_scan"), CoverageMessage.Contains(TEXT("deep_scan")));
	TestTrue(TEXT("The message names the unloaded count"), CoverageMessage.Contains(TEXT("3 unloaded Blueprints")));
	TestFalse(TEXT("The message does not blame the budget"), CoverageMessage.Contains(TEXT("max_blueprints")));

	return true;
}
