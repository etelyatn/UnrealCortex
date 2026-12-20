#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "AutomationControllerSettings.h"
#include "CortexAutomationCommandHandler.h"
#include "CortexAutomationErrorCodes.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Operations/CortexAutomationBackend.h"
#include "UObject/UObjectGlobals.h"

namespace CortexAutomationJobTests
{
	using namespace CortexAutomation;

	class FFakeAutomationBackend : public ICortexAutomationBackend
	{
	public:
		bool bAvailable = true;
		FString UnavailableReason = TEXT("automation disabled for test");
		bool bBusy = false;
		FString BusyReason = TEXT("busy for test");
		bool bPieActive = false;
		FString PieReason = TEXT("PIE active for test");
		bool bDraining = false;
		bool bReleaseDrainOnNextTick = false;
		bool bSimulateDrainOnReset = false;

		TArray<FTestListing> Listings;
		TArray<FDirtyPackage> Dirty;
		TArray<FTestOutcome> Outcomes;
		TFunction<void()> OnListTests;
		EBackendState State = EBackendState::Idle;
		FString FailureReason;
		bool bStopConfirmed = false;
		TArray<FString> LastSelected;
		int32 StartCalls = 0;
		int32 StopCalls = 0;
		int32 ResetCalls = 0;
		double LastTimeoutAt = 0.0;

		virtual bool IsAvailable(FString& OutReason) const override
		{
			OutReason = bAvailable ? FString() : UnavailableReason;
			return bAvailable;
		}
		virtual bool IsBusy(FString& OutReason) const override
		{
			if (bDraining)
			{
				OutReason = TEXT("draining test backend");
				return true;
			}
			OutReason = bBusy ? BusyReason : FString();
			return bBusy;
		}
		virtual bool IsPieActive(FString& OutReason) const override
		{
			OutReason = bPieActive ? PieReason : FString();
			return bPieActive;
		}
		virtual bool IsDraining() const override { return bDraining; }
		virtual TArray<FTestListing> ListTests() const override
		{
			if (OnListTests)
			{
				OnListTests();
			}
			return Listings;
		}
		virtual TArray<FDirtyPackage> CollectDirtyPackages() const override { return Dirty; }
		virtual void StartRun(const TArray<FString>& SelectedPaths, double TimeoutAtSeconds) override
		{
			StartCalls++;
			LastSelected = SelectedPaths;
			LastTimeoutAt = TimeoutAtSeconds;
			FailureReason.Reset();
			bStopConfirmed = false;
			State = EBackendState::Discovering;
		}
		virtual EBackendState PollState() override { return State; }
		virtual FString GetFailureReason() const override { return FailureReason; }
		virtual bool IsStopConfirmed() const override { return bStopConfirmed; }
		virtual TArray<FTestOutcome> CollectOutcomes(const TArray<FString>& InSelectedPaths) override
		{
			(void)InSelectedPaths;
			return Outcomes;
		}
		virtual void RequestStop() override
		{
			StopCalls++;
			bStopConfirmed = false;
			if (State == EBackendState::Discovering || State == EBackendState::Running)
			{
				State = EBackendState::Stopping;
			}
			// Mirror FAutomationReport::StopRunningTest: in-process rows reset to NotRun.
			for (FTestOutcome& Outcome : Outcomes)
			{
				if (Outcome.State == TEXT("running"))
				{
					Outcome.State = TEXT("not_run");
				}
			}
		}
		virtual void TickDrain(double NowSeconds) override
		{
			(void)NowSeconds;
			if (bDraining && bReleaseDrainOnNextTick)
			{
				bDraining = false;
				bReleaseDrainOnNextTick = false;
				State = EBackendState::Idle;
			}
		}
		virtual void Reset() override
		{
			ResetCalls++;
			if (bSimulateDrainOnReset)
			{
				bDraining = true;
				State = EBackendState::Draining;
				bStopConfirmed = false;
			}
			else
			{
				State = EBackendState::Idle;
				bStopConfirmed = false;
			}
		}

		void BeginRunning()
		{
			State = EBackendState::Running;
		}
		void Complete(TArray<FTestOutcome> InOutcomes)
		{
			Outcomes = MoveTemp(InOutcomes);
			State = EBackendState::Completed;
		}
		void Fail(const FString& Reason)
		{
			FailureReason = Reason;
			State = EBackendState::Failed;
		}
		void ConfirmStop()
		{
			bStopConfirmed = true;
		}
	};

	FTestListing MakeListing(const FString& FullName, const FString& TagString = FString())
	{
		FTestListing Listing;
		Listing.FullName = FullName;
		Listing.DisplayName = FullName;
		Listing.TestName = FullName;
		Listing.Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
		Listing.SourceFile = TEXT("Test.cpp");
		Listing.SourceLine = 10;
		if (!TagString.IsEmpty())
		{
			Listing.Tags.Add(TagString);
		}
		return Listing;
	}

	FTestOutcome MakeOutcome(
		const FString& FullName,
		const FString& State,
		double Duration = 0.1,
		std::initializer_list<const TCHAR*> Errors = {},
		std::initializer_list<const TCHAR*> Warnings = {})
	{
		FTestOutcome Outcome;
		Outcome.FullName = FullName;
		Outcome.State = State;
		Outcome.DurationSeconds = Duration;
		for (const TCHAR* Error : Errors)
		{
			Outcome.Errors.Add(Error);
		}
		for (const TCHAR* Warning : Warnings)
		{
			Outcome.Warnings.Add(Warning);
		}
		return Outcome;
	}

	TArray<TSharedPtr<FJsonValue>> MakeStringArray(std::initializer_list<const TCHAR*> Items)
	{
		TArray<TSharedPtr<FJsonValue>> Array;
		for (const TCHAR* Item : Items)
		{
			Array.Add(MakeShared<FJsonValueString>(Item));
		}
		return Array;
	}

	TSharedPtr<FJsonObject> MakeRunParams(std::initializer_list<const TCHAR*> Filters)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetArrayField(TEXT("filters"), MakeStringArray(Filters));
		return Params;
	}

	TSharedPtr<FJsonObject> MakeJobParams(const FString& JobId)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("job_id"), JobId);
		return Params;
	}

	struct FHarness
	{
		double Now = 100.0;
		TSharedPtr<FFakeAutomationBackend> Backend = MakeShared<FFakeAutomationBackend>();
		TSharedPtr<FCortexAutomationCommandHandler> Handler;
		FCortexCommandRouter Router;

		FHarness()
		{
			Backend->Listings.Add(MakeListing(TEXT("Cortex.Automation.Fixture.AlphaFast"), TEXT("[fast]")));
			Backend->Listings.Add(MakeListing(TEXT("Cortex.Automation.Fixture.BravoDelay"), TEXT("[slow]")));
			Backend->Listings.Add(MakeListing(TEXT("Cortex.Automation.Fixture.CharlieSkip"), TEXT("[other]")));
			Handler = MakeShared<FCortexAutomationCommandHandler>(
				Backend,
				[this]() { return Now; });
			Router.RegisterDomain(TEXT("automation"), TEXT("Cortex Automation"), TEXT("1.0.0"), Handler);
		}

		FCortexCommandResult Run(const TCHAR* Command, const TSharedPtr<FJsonObject>& Params = nullptr)
		{
			return Router.Execute(FString::Printf(TEXT("automation.%s"), Command), Params);
		}

		FCortexCommandResult RunWithCallback(
			const TCHAR* Command,
			const TSharedPtr<FJsonObject>& Params,
			FDeferredResponseCallback Callback)
		{
			return Router.Execute(FString::Printf(TEXT("automation.%s"), Command), Params, MoveTemp(Callback));
		}

	};

	const TArray<TSharedPtr<FJsonValue>>* ReadArray(const FCortexCommandResult& Result, const TCHAR* Field)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Result.bSuccess || !Result.Data.IsValid()
			|| !Result.Data->TryGetArrayField(Field, Values) || Values == nullptr)
		{
			return nullptr;
		}
		return Values;
	}

	TSharedPtr<FJsonObject> ReadObject(const FJsonValue& Value)
	{
		const TSharedPtr<FJsonObject>* Object = nullptr;
		if (Value.TryGetObject(Object) && Object != nullptr)
		{
			return *Object;
		}
		return nullptr;
	}

	int32 CountField(const FCortexCommandResult& Result, const TCHAR* Field)
	{
		if (!Result.bSuccess || !Result.Data.IsValid())
		{
			return -1;
		}
		return static_cast<int32>(Result.Data->GetNumberField(Field));
	}

	FString ReadString(const FCortexCommandResult& Result, const TCHAR* Field)
	{
		FString Value;
		if (Result.bSuccess && Result.Data.IsValid())
		{
			Result.Data->TryGetStringField(Field, Value);
		}
		return Value;
	}

	FString OutcomeState(const FCortexCommandResult& Result, int32 Index)
	{
		const TArray<TSharedPtr<FJsonValue>>* Tests = ReadArray(Result, TEXT("tests"));
		if (Tests == nullptr || !Tests->IsValidIndex(Index))
		{
			return FString();
		}
		const TSharedPtr<FJsonObject> Row = ReadObject(*(*Tests)[Index]);
		FString State;
		if (Row.IsValid())
		{
			Row->TryGetStringField(TEXT("state"), State);
		}
		return State;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAutomationJobValidationTest,
	"Cortex.Automation.Job.ValidationAndSafety",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAutomationJobValidationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAutomationJobTests;

	FHarness Harness;
	// Missing/empty filters refused.
	const FCortexCommandResult MissingFilters = Harness.Run(TEXT("run_tests"), MakeShared<FJsonObject>());
	TestFalse(TEXT("missing filters fails"), MissingFilters.bSuccess);
	TestEqual(TEXT("missing filters code"), MissingFilters.ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> EmptyFilters = MakeShared<FJsonObject>();
	EmptyFilters->SetArrayField(TEXT("filters"), TArray<TSharedPtr<FJsonValue>>());
	TestEqual(TEXT("empty filters code"), Harness.Run(TEXT("run_tests"), EmptyFilters).ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> BlankFilter = MakeShared<FJsonObject>();
	BlankFilter->SetArrayField(TEXT("filters"), MakeStringArray({TEXT("  ")}));
	TestEqual(TEXT("blank filter code"), Harness.Run(TEXT("run_tests"), BlankFilter).ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> TooManyFilters = MakeShared<FJsonObject>();
	TArray<TSharedPtr<FJsonValue>> ManyValues;
	for (int32 Index = 0; Index < 33; ++Index)
	{
		ManyValues.Add(MakeShared<FJsonValueString>(TEXT("Alpha")));
	}
	TooManyFilters->SetArrayField(TEXT("filters"), ManyValues);
	TestEqual(TEXT("33 filters refused"), Harness.Run(TEXT("run_tests"), TooManyFilters).ErrorCode, CortexErrorCodes::InvalidField);

	const FString LongFilter = FString::ChrN(257, TCHAR('A'));
	TSharedPtr<FJsonObject> TooLongFilter = MakeShared<FJsonObject>();
	TooLongFilter->SetArrayField(TEXT("filters"), MakeStringArray({*LongFilter}));
	TestEqual(TEXT("257-char filter refused"), Harness.Run(TEXT("run_tests"), TooLongFilter).ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> BadTimeout = MakeRunParams({TEXT("AlphaFast")});
	BadTimeout->SetNumberField(TEXT("timeout_seconds"), 0);
	TestEqual(TEXT("timeout 0 code"), Harness.Run(TEXT("run_tests"), BadTimeout).ErrorCode, CortexErrorCodes::InvalidField);
	BadTimeout->SetNumberField(TEXT("timeout_seconds"), 3601);
	TestEqual(TEXT("timeout 3601 code"), Harness.Run(TEXT("run_tests"), BadTimeout).ErrorCode, CortexErrorCodes::InvalidField);

	TSharedPtr<FJsonObject> BadJobId = MakeRunParams({TEXT("AlphaFast")});
	BadJobId->SetStringField(TEXT("job_id"), TEXT("bad id"));
	TestEqual(TEXT("bad job id code"), Harness.Run(TEXT("run_tests"), BadJobId).ErrorCode, CortexErrorCodes::InvalidField);

	// Unavailable backend.
	Harness.Backend->bAvailable = false;
	const FCortexCommandResult Unavailable = Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("AlphaFast")}));
	TestEqual(TEXT("unavailable code"), Unavailable.ErrorCode, CortexErrorCodes::NotAvailable);
	TestTrue(TEXT("unavailable reason is forwarded"), Unavailable.ErrorMessage.Contains(TEXT("disabled for test")));
	const FCortexCommandResult ListUnavailable = Harness.Run(TEXT("list_tests"), MakeShared<FJsonObject>());
	TestEqual(TEXT("list_tests unavailable code"), ListUnavailable.ErrorCode, CortexErrorCodes::NotAvailable);
	Harness.Backend->bAvailable = true;

	Harness.Backend->bBusy = true;
	const FCortexCommandResult Busy = Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("AlphaFast")}));
	TestEqual(TEXT("busy code"), Busy.ErrorCode, CortexAutomationErrorCodes::AutomationBusy);
	TSharedPtr<FJsonObject> BusyEmptyFilters = MakeShared<FJsonObject>();
	BusyEmptyFilters->SetArrayField(TEXT("filters"), TArray<TSharedPtr<FJsonValue>>());
	TestEqual(TEXT("malformed filters checked before busy"), Harness.Run(TEXT("run_tests"), BusyEmptyFilters).ErrorCode, CortexErrorCodes::InvalidField);
	Harness.Backend->bBusy = false;

	Harness.Backend->bPieActive = true;
	const FCortexCommandResult Pie = Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("AlphaFast")}));
	TestEqual(TEXT("PIE code"), Pie.ErrorCode, CortexAutomationErrorCodes::AutomationBusy);
	Harness.Backend->bPieActive = false;

	const FCortexCommandResult NoMatch = Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("DoesNotExist")}));
	TestEqual(TEXT("no match code"), NoMatch.ErrorCode, CortexErrorCodes::NoMatches);

	TSharedPtr<FJsonObject> ExcludeAll = MakeRunParams({TEXT("Alpha")});
	ExcludeAll->SetArrayField(TEXT("exclude"), MakeStringArray({TEXT("Alpha")}));
	TestEqual(TEXT("exclude-all code"), Harness.Run(TEXT("run_tests"), ExcludeAll).ErrorCode, CortexErrorCodes::NoMatches);

	// Empty anchors and unknown groups never widen.
	TSharedPtr<FJsonObject> EmptyAnchor = MakeRunParams({TEXT("^")});
	TestEqual(TEXT("empty anchor refused"), Harness.Run(TEXT("run_tests"), EmptyAnchor).ErrorCode, CortexErrorCodes::InvalidField);
	EmptyAnchor->SetArrayField(TEXT("filters"), MakeStringArray({TEXT("StartsWith:")}));
	TestEqual(TEXT("empty starts-with refused"), Harness.Run(TEXT("run_tests"), EmptyAnchor).ErrorCode, CortexErrorCodes::InvalidField);
	EmptyAnchor->SetArrayField(TEXT("filters"), MakeStringArray({TEXT("Group:DoesNotExist")}));
	TestEqual(TEXT("missing group refused"), Harness.Run(TEXT("run_tests"), EmptyAnchor).ErrorCode, CortexErrorCodes::InvalidField);
	EmptyAnchor->SetArrayField(TEXT("filters"), MakeStringArray({TEXT("Alpha+")}));
	TestEqual(TEXT("empty + alternative refused"), Harness.Run(TEXT("run_tests"), EmptyAnchor).ErrorCode, CortexErrorCodes::InvalidField);

	// One-shot batch refusal.
	TSharedPtr<FJsonObject> Step = MakeShared<FJsonObject>();
	Step->SetStringField(TEXT("command"), TEXT("automation.run_tests"));
	Step->SetObjectField(TEXT("params"), MakeRunParams({TEXT("AlphaFast")}));
	TArray<TSharedPtr<FJsonValue>> Steps;
	Steps.Add(MakeShared<FJsonValueObject>(Step));
	TSharedPtr<FJsonObject> Batch = MakeShared<FJsonObject>();
	Batch->SetArrayField(TEXT("commands"), Steps);
	const FCortexCommandResult BatchResult = Harness.Router.Execute(TEXT("batch"), Batch);
	TestTrue(TEXT("batch itself completes"), BatchResult.bSuccess);
	if (BatchResult.bSuccess && BatchResult.Data.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Results = ReadArray(BatchResult, TEXT("results"));
		const TSharedPtr<FJsonObject> First = (Results != nullptr && Results->Num() == 1) ? ReadObject(*(*Results)[0]) : nullptr;
		FString ErrorCode;
		TestTrue(TEXT("batched run_tests reports an error"), First.IsValid() && First->TryGetStringField(TEXT("error_code"), ErrorCode));
		TestEqual(TEXT("batched run_tests is INVALID_OPERATION"), ErrorCode, FString(CortexErrorCodes::InvalidOperation));
	}
	TestEqual(TEXT("batched run_tests starts no job"), Harness.Backend->StartCalls, 0);

	// Unknown jobs.
	const FCortexCommandResult UnknownRun = Harness.Run(TEXT("get_run"), MakeJobParams(TEXT("missing-job")));
	TestEqual(TEXT("get_run unknown job code"), UnknownRun.ErrorCode, CortexErrorCodes::JobNotFound);
	const FCortexCommandResult UnknownCancel = Harness.Run(TEXT("cancel_run"), MakeJobParams(TEXT("missing-job")));
	TestEqual(TEXT("cancel_run unknown job code"), UnknownCancel.ErrorCode, CortexErrorCodes::JobNotFound);

	// The overall timeout clock starts before synchronous selection.
	Harness.Now = 90.0;
	Harness.Backend->OnListTests = [&Harness]() { Harness.Now += 5.0; };
	TSharedPtr<FJsonObject> SlowSelection = MakeRunParams({TEXT("AlphaFast")});
	SlowSelection->SetNumberField(TEXT("timeout_seconds"), 10.0);
	SlowSelection->SetStringField(TEXT("job_id"), TEXT("slow-selection"));
	const FCortexCommandResult SlowStarted = Harness.Run(TEXT("run_tests"), SlowSelection);
	TestTrue(TEXT("slow selection start succeeds"), SlowStarted.bSuccess);
	TestTrue(TEXT("timeout deadline includes selection"), FMath::IsNearlyEqual(Harness.Backend->LastTimeoutAt, 100.0, 0.001));
	Harness.Backend->OnListTests = nullptr;
	Harness.Run(TEXT("cancel_run"), MakeJobParams(TEXT("slow-selection")));

	// Valid start and duplicate id before busy.
	TSharedPtr<FJsonObject> StartParams = MakeRunParams({TEXT("Bravo")});
	StartParams->SetStringField(TEXT("job_id"), TEXT("job-duplicate"));
	const FCortexCommandResult Started = Harness.Run(TEXT("run_tests"), StartParams);
	TestTrue(TEXT("job starts"), Started.bSuccess);
	TestEqual(TEXT("start returns requested job id"), ReadString(Started, TEXT("job_id")), FString(TEXT("job-duplicate")));
	Harness.Backend->bBusy = true;
	const FCortexCommandResult Duplicate = Harness.Run(TEXT("run_tests"), StartParams);
	TestEqual(TEXT("duplicate id checked before busy"), Duplicate.ErrorCode, CortexAutomationErrorCodes::JobAlreadyExists);
	Harness.Backend->bBusy = false;

	// Cancel that job synchronously during discovery so the harness finishes cleanly.
	const FCortexCommandResult CancelDiscovering = Harness.Run(TEXT("cancel_run"), MakeJobParams(TEXT("job-duplicate")));
	TestTrue(TEXT("discovery cancel succeeds"), CancelDiscovering.bSuccess);
	TestEqual(TEXT("discovery cancel status"), ReadString(CancelDiscovering, TEXT("status")), FString(TEXT("cancelled")));
	TestTrue(TEXT("discovery cancel counts not_run"), CancelDiscovering.Data.IsValid()
		&& static_cast<int32>(CancelDiscovering.Data->GetObjectField(TEXT("counts"))->GetNumberField(TEXT("not_run"))) == 1);
	TestFalse(TEXT("discovery cancel is compact"), CancelDiscovering.Data.IsValid() && CancelDiscovering.Data->HasField(TEXT("tests")));
	const FCortexCommandResult DiscoveryCancelRead = Harness.Run(TEXT("get_run"), MakeJobParams(TEXT("job-duplicate")));
	TestEqual(TEXT("discovery cancel get_run status"), ReadString(DiscoveryCancelRead, TEXT("status")), FString(TEXT("cancelled")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAutomationJobLifecycleTest,
	"Cortex.Automation.Job.LifecycleAndResults",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAutomationJobLifecycleTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAutomationJobTests;

	FHarness Harness;
	const FCortexCommandResult Started = Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("StartsWith:Cortex.Automation.Fixture")}));
	TestTrue(TEXT("fixture prefix job starts"), Started.bSuccess);
	if (!Started.bSuccess || !Started.Data.IsValid())
	{
		return false;
	}
	const FString JobId = ReadString(Started, TEXT("job_id"));
	TestEqual(TEXT("started returns running"), ReadString(Started, TEXT("status")), FString(TEXT("running")));
	TestEqual(TEXT("three fixtures selected"), CountField(Started, TEXT("test_count")), 3);
	TestEqual(TEXT("backend received three selected paths"), Harness.Backend->LastSelected.Num(), 3);

	const FCortexCommandResult Discovering = Harness.Run(TEXT("get_run"), MakeJobParams(JobId));
	TestEqual(TEXT("discovering job reports running"), ReadString(Discovering, TEXT("status")), FString(TEXT("running")));
	TestEqual(TEXT("discovering outcomes are not_run"), OutcomeState(Discovering, 0), FString(TEXT("not_run")));
	TestTrue(TEXT("counts include not_run"), Discovering.Data.IsValid()
		&& static_cast<int32>(Discovering.Data->GetObjectField(TEXT("counts"))->GetNumberField(TEXT("not_run"))) == 3);

	// Running -> succeeded with duration and paging.
	Harness.Backend->BeginRunning();
	Harness.Backend->Outcomes = {
		MakeOutcome(TEXT("Cortex.Automation.Fixture.AlphaFast"), TEXT("passed"), 0.25),
		MakeOutcome(TEXT("Cortex.Automation.Fixture.BravoDelay"), TEXT("passed"), 0.5),
		MakeOutcome(TEXT("Cortex.Automation.Fixture.CharlieSkip"), TEXT("skipped"), 0.0),
	};
	Harness.Now = 101.5;
	const FCortexCommandResult Live = Harness.Run(TEXT("get_run"), MakeJobParams(JobId));
	TestEqual(TEXT("running job reports running"), ReadString(Live, TEXT("status")), FString(TEXT("running")));
	if (Live.bSuccess && Live.Data.IsValid())
	{
		const double Elapsed = Live.Data->GetNumberField(TEXT("elapsed_seconds"));
		TestTrue(TEXT("live elapsed uses clock"), FMath::IsNearlyEqual(Elapsed, 1.5, 0.001));
	}
	TestEqual(TEXT("live outcome state passed"), OutcomeState(Live, 0), FString(TEXT("passed")));

	Harness.Backend->Complete({
		MakeOutcome(TEXT("Cortex.Automation.Fixture.AlphaFast"), TEXT("passed"), 0.25),
		MakeOutcome(TEXT("Cortex.Automation.Fixture.BravoDelay"), TEXT("passed"), 0.5),
		MakeOutcome(TEXT("Cortex.Automation.Fixture.CharlieSkip"), TEXT("skipped"), 0.0),
	});
	Harness.Now = 102.0;
	const FCortexCommandResult Succeeded = Harness.Run(TEXT("get_run"), MakeJobParams(JobId));
	TestEqual(TEXT("completed job succeeds"), ReadString(Succeeded, TEXT("status")), FString(TEXT("succeeded")));
	TestTrue(TEXT("backend reset invoked after terminal"), Harness.Backend->ResetCalls > 0);
	if (Succeeded.bSuccess && Succeeded.Data.IsValid())
	{
		const TSharedPtr<FJsonObject> Counts = Succeeded.Data->GetObjectField(TEXT("counts"));
		TestEqual(TEXT("passed count"), static_cast<int32>(Counts->GetNumberField(TEXT("passed"))), 2);
		TestEqual(TEXT("skipped count"), static_cast<int32>(Counts->GetNumberField(TEXT("skipped"))), 1);
		TestEqual(TEXT("failed count"), static_cast<int32>(Counts->GetNumberField(TEXT("failed"))), 0);
		TestTrue(TEXT("no errors in succeeded reply"), !Succeeded.Data->HasField(TEXT("message")));
	}
	const TArray<TSharedPtr<FJsonValue>>* Tests = ReadArray(Succeeded, TEXT("tests"));
	if (TestNotNull(TEXT("tests array"), Tests) && TestTrue(TEXT("three rows"), Tests->Num() == 3))
	{
		const TSharedPtr<FJsonObject> First = ReadObject(*(*Tests)[0]);
		TestTrue(TEXT("first row has duration"), First.IsValid() && FMath::IsNearlyEqual(First->GetNumberField(TEXT("duration_seconds")), 0.25, 0.0001));
		TestTrue(TEXT("first row errors empty"), First.IsValid() && First->GetArrayField(TEXT("errors")).Num() == 0);
	}

	// Failing test with injected-style error.
	const FCortexCommandResult StartedFail = Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("AlphaFast")}));
	const FString FailJobId = ReadString(StartedFail, TEXT("job_id"));
	Harness.Backend->BeginRunning();
	Harness.Backend->Complete({
		MakeOutcome(TEXT("Cortex.Automation.Fixture.AlphaFast"), TEXT("failed"), 0.02, {TEXT("boom error")}, {TEXT("careful")}),
	});
	const FCortexCommandResult Failed = Harness.Run(TEXT("get_run"), MakeJobParams(FailJobId));
	TestEqual(TEXT("failed test marks job failed"), ReadString(Failed, TEXT("status")), FString(TEXT("failed")));
	const TArray<TSharedPtr<FJsonValue>>* FailedTests = ReadArray(Failed, TEXT("tests"));
	TestNotNull(TEXT("failed tests array"), FailedTests);
	if (FailedTests != nullptr && FailedTests->Num() == 1)
	{
		const TSharedPtr<FJsonObject> Row = ReadObject(*(*FailedTests)[0]);
		TestEqual(TEXT("failed row state"), Row.IsValid() ? Row->GetStringField(TEXT("state")) : FString(), FString(TEXT("failed")));
		const TArray<TSharedPtr<FJsonValue>>* Errors = nullptr;
		if (Row.IsValid())
		{
			Row->TryGetArrayField(TEXT("errors"), Errors);
		}
		TestTrue(TEXT("failed row has injected error"), Errors != nullptr && Errors->Num() == 1
			&& (*Errors)[0]->AsString() == TEXT("boom error"));
		TestEqual(TEXT("errors_total"), Row.IsValid() ? static_cast<int32>(Row->GetNumberField(TEXT("errors_total"))) : 0, 1);
		TestEqual(TEXT("warnings count"), Row.IsValid() ? static_cast<int32>(Row->GetNumberField(TEXT("warnings_total"))) : 0, 1);
	}

	// Completed with a missing outcome -> failed (did not run).
	const FCortexCommandResult StartedMissing = Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("Bravo")}));
	const FString MissingJobId = ReadString(StartedMissing, TEXT("job_id"));
	Harness.Backend->BeginRunning();
	Harness.Backend->Complete({});
	const FCortexCommandResult Missing = Harness.Run(TEXT("get_run"), MakeJobParams(MissingJobId));
	TestEqual(TEXT("missing outcome fails"), ReadString(Missing, TEXT("status")), FString(TEXT("failed")));
	TestTrue(TEXT("missing outcome message"), ReadString(Missing, TEXT("message")).Contains(TEXT("did not run")));
	TestEqual(TEXT("missing outcome state not_run"), OutcomeState(Missing, 0), FString(TEXT("not_run")));

	// Backend failure during run.
	const FCortexCommandResult StartedBroken = Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("Bravo")}));
	const FString BrokenJobId = ReadString(StartedBroken, TEXT("job_id"));
	Harness.Backend->BeginRunning();
	Harness.Backend->Fail(TEXT("worker vanished"));
	const FCortexCommandResult Broken = Harness.Run(TEXT("get_run"), MakeJobParams(BrokenJobId));
	TestEqual(TEXT("backend failure status"), ReadString(Broken, TEXT("status")), FString(TEXT("failed")));
	TestEqual(TEXT("backend failure message"), ReadString(Broken, TEXT("message")), FString(TEXT("worker vanished")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAutomationJobTimeoutCancelTest,
	"Cortex.Automation.Job.TimeoutAndCancel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAutomationJobTimeoutCancelTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAutomationJobTests;

	FHarness Harness;

	// Discovery timeout.
	TSharedPtr<FJsonObject> DiscoveryParams = MakeRunParams({TEXT("Bravo")});
	DiscoveryParams->SetNumberField(TEXT("timeout_seconds"), 2.0);
	const FString DiscoveryJobId = ReadString(Harness.Run(TEXT("run_tests"), DiscoveryParams), TEXT("job_id"));
	Harness.Now = 102.5;
	const FCortexCommandResult DiscoveryTimeout = Harness.Run(TEXT("get_run"), MakeJobParams(DiscoveryJobId));
	TestEqual(TEXT("discovery timeout status"), ReadString(DiscoveryTimeout, TEXT("status")), FString(TEXT("timed_out")));
	TestEqual(TEXT("discovery timeout not_run"), OutcomeState(DiscoveryTimeout, 0), FString(TEXT("not_run")));
	TestTrue(TEXT("discovery timeout message"), ReadString(DiscoveryTimeout, TEXT("message")).Contains(TEXT("before tests started")));

	// Discovery is bounded at 30 seconds even when timeout_seconds is longer.
	Harness.Now = 110.0;
	TSharedPtr<FJsonObject> LongDiscoveryParams = MakeRunParams({TEXT("Bravo")});
	LongDiscoveryParams->SetNumberField(TEXT("timeout_seconds"), 60.0);
	const FString LongDiscoveryJobId = ReadString(Harness.Run(TEXT("run_tests"), LongDiscoveryParams), TEXT("job_id"));
	Harness.Now = 139.5;
	TestEqual(TEXT("discovery still running before 30s"), ReadString(Harness.Run(TEXT("get_run"), MakeJobParams(LongDiscoveryJobId)), TEXT("status")), FString(TEXT("running")));
	Harness.Now = 140.5;
	const FCortexCommandResult LongDiscoveryTimeout = Harness.Run(TEXT("get_run"), MakeJobParams(LongDiscoveryJobId));
	TestEqual(TEXT("discovery capped at 30s"), ReadString(LongDiscoveryTimeout, TEXT("status")), FString(TEXT("timed_out")));
	TestTrue(TEXT("discovery cap message names 30s"), ReadString(LongDiscoveryTimeout, TEXT("message")).Contains(TEXT("30.000 seconds")));

	// Running timeout -> stopping -> timed_out after stop confirmation.
	Harness.Now = 200.0;
	TSharedPtr<FJsonObject> TimeoutParams = MakeRunParams({TEXT("StartsWith:Cortex.Automation.Fixture")});
	TimeoutParams->SetNumberField(TEXT("timeout_seconds"), 1.0);
	const FString TimeoutJobId = ReadString(Harness.Run(TEXT("run_tests"), TimeoutParams), TEXT("job_id"));
	Harness.Backend->BeginRunning();
	Harness.Backend->Outcomes = {
		MakeOutcome(TEXT("Cortex.Automation.Fixture.AlphaFast"), TEXT("passed"), 0.1),
		MakeOutcome(TEXT("Cortex.Automation.Fixture.BravoDelay"), TEXT("running"), 0.0),
		MakeOutcome(TEXT("Cortex.Automation.Fixture.CharlieSkip"), TEXT("not_run"), 0.0),
	};
	Harness.Now = 201.5;
	const FCortexCommandResult Stopping = Harness.Run(TEXT("get_run"), MakeJobParams(TimeoutJobId));
	TestEqual(TEXT("timeout enters stopping as running"), ReadString(Stopping, TEXT("status")), FString(TEXT("running")));
	TestTrue(TEXT("timeout requests stop"), Harness.Backend->StopCalls == 1);
	TestFalse(TEXT("timeout does not set cancel_requested"), Stopping.Data.IsValid() && Stopping.Data->HasField(TEXT("cancel_requested")));
	Harness.Backend->ConfirmStop();
	const FCortexCommandResult TimedOut = Harness.Run(TEXT("get_run"), MakeJobParams(TimeoutJobId));
	TestEqual(TEXT("confirmed stop reports timed_out"), ReadString(TimedOut, TEXT("status")), FString(TEXT("timed_out")));
	TestEqual(TEXT("partial passed survives"), OutcomeState(TimedOut, 0), FString(TEXT("passed")));
	TestEqual(TEXT("in-flight test is not_run"), OutcomeState(TimedOut, 1), FString(TEXT("not_run")));

	// Unconfirmed stop grace fallback.
	Harness.Now = 300.0;
	const FString GraceJobId = ReadString(Harness.Run(TEXT("run_tests"), TimeoutParams), TEXT("job_id"));
	Harness.Backend->BeginRunning();
	Harness.Now = 301.5;
	TestEqual(TEXT("grace job enters stopping"), ReadString(Harness.Run(TEXT("get_run"), MakeJobParams(GraceJobId)), TEXT("status")), FString(TEXT("running")));
	Harness.Now = 312.0;
	const FCortexCommandResult Grace = Harness.Run(TEXT("get_run"), MakeJobParams(GraceJobId));
	TestEqual(TEXT("grace fallback timed_out"), ReadString(Grace, TEXT("status")), FString(TEXT("timed_out")));
	TestTrue(TEXT("grace message names unconfirmed teardown"), ReadString(Grace, TEXT("message")).Contains(TEXT("not confirmed")));

	// Cancel running with deferred callback.
	Harness.Now = 400.0;
	const FString CancelJobId = ReadString(Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("StartsWith:Cortex.Automation.Fixture")})), TEXT("job_id"));
	Harness.Backend->BeginRunning();
	Harness.Backend->Outcomes = {
		MakeOutcome(TEXT("Cortex.Automation.Fixture.AlphaFast"), TEXT("passed"), 0.1),
		MakeOutcome(TEXT("Cortex.Automation.Fixture.BravoDelay"), TEXT("running"), 0.0),
		MakeOutcome(TEXT("Cortex.Automation.Fixture.CharlieSkip"), TEXT("not_run"), 0.0),
	};
	FCortexCommandResult CancelCallbackResult;
	bool bCancelCallbackCalled = false;
	const FCortexCommandResult CancelStart = Harness.RunWithCallback(
		TEXT("cancel_run"), MakeJobParams(CancelJobId),
		[&](FCortexCommandResult Result)
		{
			bCancelCallbackCalled = true;
			CancelCallbackResult = MoveTemp(Result);
		});
	TestTrue(TEXT("cancel returns deferred"), CancelStart.bIsDeferred);
	TestFalse(TEXT("cancel callback not invoked before teardown"), bCancelCallbackCalled);
	const FCortexCommandResult DuplicateCancel = Harness.RunWithCallback(
		TEXT("cancel_run"), MakeJobParams(CancelJobId),
		[](FCortexCommandResult) {});
	TestEqual(TEXT("duplicate cancel refused"), DuplicateCancel.ErrorCode, CortexErrorCodes::InvalidOperation);
	const FCortexCommandResult CancelPending = Harness.Run(TEXT("get_run"), MakeJobParams(CancelJobId));
	TestEqual(TEXT("cancel pending status stays running"), ReadString(CancelPending, TEXT("status")), FString(TEXT("running")));
	TestTrue(TEXT("cancel pending flag"), CancelPending.Data.IsValid() && CancelPending.Data->GetBoolField(TEXT("cancel_requested")));

	Harness.Backend->ConfirmStop();
	Harness.Now = 400.5;
	const FCortexCommandResult CancelObserved = Harness.Run(TEXT("get_run"), MakeJobParams(CancelJobId));
	TestEqual(TEXT("get_run after cancel reports cancelled"), ReadString(CancelObserved, TEXT("status")), FString(TEXT("cancelled")));
	TestTrue(TEXT("deferred cancel callback invoked"), bCancelCallbackCalled);
	TestTrue(TEXT("cancel callback succeeded"), CancelCallbackResult.bSuccess);
	TestEqual(TEXT("cancel callback status"), ReadString(CancelCallbackResult, TEXT("status")), FString(TEXT("cancelled")));
	TestTrue(TEXT("cancel callback carries partial counts"), CancelCallbackResult.Data.IsValid()
		&& static_cast<int32>(CancelCallbackResult.Data->GetObjectField(TEXT("counts"))->GetNumberField(TEXT("passed"))) == 1);
	TestTrue(TEXT("cancel callback is compact (no tests array)"), CancelCallbackResult.Data.IsValid()
		&& !CancelCallbackResult.Data->HasField(TEXT("tests")));

	// Terminal cancel is idempotent.
	const FCortexCommandResult CancelAgain = Harness.Run(TEXT("cancel_run"), MakeJobParams(CancelJobId));
	TestTrue(TEXT("terminal cancel succeeds"), CancelAgain.bSuccess);
	TestEqual(TEXT("terminal cancel status"), ReadString(CancelAgain, TEXT("status")), FString(TEXT("cancelled")));

	// Cancel during discovery is synchronous.
	const FString DiscoveryCancelId = ReadString(Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("AlphaFast")})), TEXT("job_id"));
	const FCortexCommandResult DiscoveryCancel = Harness.Run(TEXT("cancel_run"), MakeJobParams(DiscoveryCancelId));
	TestTrue(TEXT("discovery cancel synchronous"), DiscoveryCancel.bSuccess);
	TestEqual(TEXT("discovery cancel status"), ReadString(DiscoveryCancel, TEXT("status")), FString(TEXT("cancelled")));
	TestTrue(TEXT("discovery cancel counts not_run"), DiscoveryCancel.Data.IsValid()
		&& static_cast<int32>(DiscoveryCancel.Data->GetObjectField(TEXT("counts"))->GetNumberField(TEXT("not_run"))) == 1);

	// Running cancel without a deferred callback is refused without stopping.
	Harness.Now = 500.0;
	const FString NoCallbackId = ReadString(Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("AlphaFast")})), TEXT("job_id"));
	Harness.Backend->BeginRunning();
	const int32 StopsBefore = Harness.Backend->StopCalls;
	const FCortexCommandResult NoCallback = Harness.Run(TEXT("cancel_run"), MakeJobParams(NoCallbackId));
	TestEqual(TEXT("cancel without deferred callback refused"), NoCallback.ErrorCode, CortexErrorCodes::InvalidOperation);
	TestEqual(TEXT("no stop requested without callback"), Harness.Backend->StopCalls, StopsBefore);
	// Finish the job via timeout so the harness leaves no active job.
	Harness.Now = 501.0;
	Harness.Backend->ConfirmStop();
	Harness.Run(TEXT("cancel_run"), MakeJobParams(NoCallbackId)); // may return synchronous error? no, no callback
	// Cancel with callback to finish.
	bool bFinishCalled = false;
	Harness.RunWithCallback(TEXT("cancel_run"), MakeJobParams(NoCallbackId), [&](FCortexCommandResult) { bFinishCalled = true; });
	Harness.Backend->ConfirmStop();
	Harness.Run(TEXT("get_run"), MakeJobParams(NoCallbackId));
	TestTrue(TEXT("final cancel callback invoked"), bFinishCalled);

	// Discovery drain keeps admission locked until released.
	Harness.Backend->bSimulateDrainOnReset = true;
	const FString DrainJobId = ReadString(Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("AlphaFast")})), TEXT("job_id"));
	Harness.Run(TEXT("cancel_run"), MakeJobParams(DrainJobId));
	TestTrue(TEXT("backend draining after discovery cancel"), Harness.Backend->IsDraining());
	const FCortexCommandResult DrainedBusy = Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("AlphaFast")}));
	TestEqual(TEXT("draining blocks new run"), DrainedBusy.ErrorCode, CortexAutomationErrorCodes::AutomationBusy);
	Harness.Backend->bReleaseDrainOnNextTick = true;
	TestTrue(TEXT("reports command ticks drain"), Harness.Run(TEXT("list_reports"), MakeShared<FJsonObject>()).bSuccess);
	TestFalse(TEXT("draining cleared"), Harness.Backend->IsDraining());
	const FCortexCommandResult AfterDrain = Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("AlphaFast")}));
	TestTrue(TEXT("run admitted after drain"), AfterDrain.bSuccess);
	Harness.Run(TEXT("cancel_run"), MakeJobParams(ReadString(AfterDrain, TEXT("job_id"))));
	Harness.Backend->bSimulateDrainOnReset = false;

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAutomationJobPagingDirtyTest,
	"Cortex.Automation.Job.PagingDiagnosticsDirty",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAutomationJobPagingDirtyTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAutomationJobTests;

	FHarness Harness;
	Harness.Backend->Dirty = {
		FDirtyPackage{TEXT("/Game/Preexisting"), TEXT("Pre.uasset")},
	};
	TSharedPtr<FJsonObject> RunParams = MakeRunParams({TEXT("StartsWith:Cortex.Automation.Fixture")});
	const FString JobId = ReadString(Harness.Run(TEXT("run_tests"), RunParams), TEXT("job_id"));
	Harness.Backend->BeginRunning();
	Harness.Backend->Dirty = {
		FDirtyPackage{TEXT("/Game/ZetaNew"), TEXT("Zeta.uasset")},
		FDirtyPackage{TEXT("/Game/Preexisting"), TEXT("Pre.uasset")},
		FDirtyPackage{TEXT("/Game/AlphaNew"), TEXT("")},
	};
	Harness.Backend->Complete({
		MakeOutcome(TEXT("Cortex.Automation.Fixture.AlphaFast"), TEXT("failed"), 0.1,
			{TEXT("e1"), TEXT("e2"), TEXT("e3"), TEXT("e4"), TEXT("e5"), TEXT("e6"), TEXT("e7"), TEXT("e8"),
			 TEXT("e9"), TEXT("e10"), TEXT("e11"), TEXT("e12")},
			{TEXT("w1")}),
		MakeOutcome(TEXT("Cortex.Automation.Fixture.BravoDelay"), TEXT("passed"), 0.2),
		MakeOutcome(TEXT("Cortex.Automation.Fixture.CharlieSkip"), TEXT("skipped"), 0.0),
	});

	// Tests paging.
	TSharedPtr<FJsonObject> Page1Params = MakeJobParams(JobId);
	Page1Params->SetNumberField(TEXT("limit"), 1);
	const FCortexCommandResult Page1 = Harness.Run(TEXT("get_run"), Page1Params);
	Harness.Backend->Dirty.Add(FDirtyPackage{TEXT("/Game/AfterTerminal"), TEXT("")});
	TestTrue(TEXT("tests page 1 succeeds"), Page1.bSuccess);
	TestEqual(TEXT("page 1 returned"), CountField(Page1, TEXT("returned_count")), 1);
	TestTrue(TEXT("page 1 has more"), Page1.Data.IsValid() && Page1.Data->GetBoolField(TEXT("has_more")));
	FString Cursor;
	Page1.Data->TryGetStringField(TEXT("next_cursor"), Cursor);
	TestEqual(TEXT("page 1 cursor"), Cursor, FString(TEXT("tests:1")));

	// Diagnostics cap.
	const TArray<TSharedPtr<FJsonValue>>* Page1Tests = ReadArray(Page1, TEXT("tests"));
	if (TestNotNull(TEXT("page 1 tests"), Page1Tests) && Page1Tests->Num() == 1)
	{
		const TSharedPtr<FJsonObject> Row = ReadObject(*(*Page1Tests)[0]);
		TestEqual(TEXT("capped errors count"), Row.IsValid() ? Row->GetArrayField(TEXT("errors")).Num() : 0, 10);
		TestEqual(TEXT("errors_total keeps full count"), Row.IsValid() ? static_cast<int32>(Row->GetNumberField(TEXT("errors_total"))) : 0, 12);
		TestTrue(TEXT("errors_truncated true"), Row.IsValid() && Row->GetBoolField(TEXT("errors_truncated")));
		TestEqual(TEXT("warnings kept"), Row.IsValid() ? Row->GetArrayField(TEXT("warnings")).Num() : 0, 1);
	}

	TSharedPtr<FJsonObject> Page2Params = MakeJobParams(JobId);
	Page2Params->SetNumberField(TEXT("limit"), 2);
	Page2Params->SetStringField(TEXT("cursor"), Cursor);
	const FCortexCommandResult Page2 = Harness.Run(TEXT("get_run"), Page2Params);
	TestTrue(TEXT("tests page 2 succeeds"), Page2.bSuccess);
	TestEqual(TEXT("page 2 returned"), CountField(Page2, TEXT("returned_count")), 2);
	TestFalse(TEXT("page 2 has no more"), Page2.Data.IsValid() && Page2.Data->GetBoolField(TEXT("has_more")));
	FString NullCursor;
	TestTrue(TEXT("page 2 next_cursor is null"), Page2.Data.IsValid() && !Page2.Data->TryGetStringField(TEXT("next_cursor"), NullCursor));
	TestEqual(TEXT("page 2 first row Bravo"), OutcomeState(Page2, 0), FString(TEXT("passed")));

	TSharedPtr<FJsonObject> BadFieldCursor = MakeJobParams(JobId);
	BadFieldCursor->SetStringField(TEXT("field"), TEXT("dirty_packages"));
	BadFieldCursor->SetStringField(TEXT("cursor"), Cursor);
	const FCortexCommandResult Mismatch = Harness.Run(TEXT("get_run"), BadFieldCursor);
	TestEqual(TEXT("field mismatch cursor refused"), Mismatch.ErrorCode, CortexAutomationErrorCodes::InvalidCursor);

	// Dirty packages paging, sorted, preexisting flags, frozen after terminal.
	TestEqual(TEXT("dirty package count in summary"), CountField(Page1, TEXT("dirty_package_count")), 3);
	TSharedPtr<FJsonObject> DirtyPage1Params = MakeJobParams(JobId);
	DirtyPage1Params->SetStringField(TEXT("field"), TEXT("dirty_packages"));
	DirtyPage1Params->SetNumberField(TEXT("limit"), 1);
	const FCortexCommandResult DirtyPage1 = Harness.Run(TEXT("get_run"), DirtyPage1Params);
	TestTrue(TEXT("dirty page 1 succeeds"), DirtyPage1.bSuccess);
	const TArray<TSharedPtr<FJsonValue>>* DirtyRows = ReadArray(DirtyPage1, TEXT("dirty_packages"));
	TestNotNull(TEXT("dirty_packages array"), DirtyRows);
	if (DirtyRows != nullptr && DirtyRows->Num() == 1)
	{
		const TSharedPtr<FJsonObject> Row = ReadObject(*(*DirtyRows)[0]);
		TestEqual(TEXT("first dirty sorted AlphaNew"), Row.IsValid() ? Row->GetStringField(TEXT("package")) : FString(), FString(TEXT("/Game/AlphaNew")));
		TestFalse(TEXT("AlphaNew is not preexisting"), Row.IsValid() && Row->GetBoolField(TEXT("preexisting")));
	}
	FString DirtyCursor;
	DirtyPage1.Data->TryGetStringField(TEXT("next_cursor"), DirtyCursor);
	TestEqual(TEXT("dirty cursor"), DirtyCursor, FString(TEXT("dirty_packages:1")));
	TSharedPtr<FJsonObject> DirtyPage2Params = MakeJobParams(JobId);
	DirtyPage2Params->SetStringField(TEXT("field"), TEXT("dirty_packages"));
	DirtyPage2Params->SetNumberField(TEXT("limit"), 2);
	DirtyPage2Params->SetStringField(TEXT("cursor"), DirtyCursor);
	const FCortexCommandResult DirtyPage2 = Harness.Run(TEXT("get_run"), DirtyPage2Params);
	const TArray<TSharedPtr<FJsonValue>>* DirtyRows2 = ReadArray(DirtyPage2, TEXT("dirty_packages"));
	if (TestNotNull(TEXT("dirty page 2 array"), DirtyRows2) && TestTrue(TEXT("dirty page 2 two rows"), DirtyRows2->Num() == 2))
	{
		const TSharedPtr<FJsonObject> PreexistingRow = ReadObject(*(*DirtyRows2)[0]);
		TestEqual(TEXT("second dirty sorted Preexisting"), PreexistingRow.IsValid() ? PreexistingRow->GetStringField(TEXT("package")) : FString(), FString(TEXT("/Game/Preexisting")));
		TestTrue(TEXT("Preexisting flagged"), PreexistingRow.IsValid() && PreexistingRow->GetBoolField(TEXT("preexisting")));
			const TSharedPtr<FJsonObject> ThirdRow = ReadObject(*(*DirtyRows2)[1]);
		TestEqual(TEXT("third dirty sorted ZetaNew"), ThirdRow.IsValid() ? ThirdRow->GetStringField(TEXT("package")) : FString(), FString(TEXT("/Game/ZetaNew")));
	}

	// list_reports compact shape and newest-first ordering.
	const FCortexCommandResult Reports = Harness.Run(TEXT("list_reports"), MakeShared<FJsonObject>());
	TestTrue(TEXT("list_reports succeeds"), Reports.bSuccess);
	const TArray<TSharedPtr<FJsonValue>>* ReportRows = ReadArray(Reports, TEXT("reports"));
	if (TestNotNull(TEXT("reports array"), ReportRows) && TestTrue(TEXT("one report"), ReportRows->Num() == 1))
	{
		const TSharedPtr<FJsonObject> Row = ReadObject(*(*ReportRows)[0]);
		TestEqual(TEXT("report job id"), Row.IsValid() ? Row->GetStringField(TEXT("job_id")) : FString(), JobId);
		TestFalse(TEXT("report omits filters echo"), Row.IsValid() && Row->HasField(TEXT("filters")));
		TestFalse(TEXT("report omits tests"), Row.IsValid() && Row->HasField(TEXT("tests")));
		TestEqual(TEXT("report dirty count"), Row.IsValid() ? static_cast<int32>(Row->GetNumberField(TEXT("dirty_package_count"))) : 0, 3);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAutomationJobFiltersGroupsTest,
	"Cortex.Automation.Job.FiltersAndGroups",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAutomationJobFiltersGroupsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAutomationJobTests;

	FHarness Harness;
	Harness.Backend->Listings.Add(MakeListing(TEXT("Cortex.Automation.AlphaSlow"), TEXT("[slow]")));
	Harness.Backend->Listings.Add(MakeListing(TEXT("Cortex.AutomationX"), TEXT("[x]")));

	auto StartAndSelected = [&Harness](const TSharedPtr<FJsonObject>& Params, TArray<FString>& OutSelected) -> FString
	{
		OutSelected.Reset();
		const FCortexCommandResult Result = Harness.Run(TEXT("run_tests"), Params);
		if (!Result.bSuccess)
		{
			return Result.ErrorCode.IsEmpty() ? TEXT("ERROR") : Result.ErrorCode;
		}
		OutSelected = Harness.Backend->LastSelected;
		const FString JobId = ReadString(Result, TEXT("job_id"));
		Harness.Run(TEXT("cancel_run"), MakeJobParams(JobId));
		return FString();
	};

	// StartsWith appends a dot; ^ is a raw prefix; $ suffix; bare substring; + OR.
	TArray<FString> Selected;
	const FString StartsWithResult = StartAndSelected(MakeRunParams({TEXT("StartsWith:Cortex.Automation.Fixture")}), Selected);
	TestTrue(TEXT("StartsWith run succeeds"), StartsWithResult.IsEmpty());
	TestEqual(TEXT("StartsWith selects three fixture tests"), Selected.Num(), 3);
	for (const FString& Name : Selected)
	{
		TestTrue(TEXT("StartsWith excludes sibling namespace"), Name.StartsWith(TEXT("Cortex.Automation.Fixture.")));
	}

	TestTrue(TEXT("^ anchor run succeeds"), StartAndSelected(MakeRunParams({TEXT("^Cortex.Automation.Fixture.AlphaFast")}), Selected).IsEmpty());
	TestEqual(TEXT("^ anchor selects AlphaFast"), Selected.Num(), 1);
	TestEqual(TEXT("alpha selected"), Selected[0], FString(TEXT("Cortex.Automation.Fixture.AlphaFast")));

	TestTrue(TEXT("$ anchor run succeeds"), StartAndSelected(MakeRunParams({TEXT("AlphaSlow$")}), Selected).IsEmpty());
	TestEqual(TEXT("suffix selects AlphaSlow"), Selected.Num(), 1);

	TestTrue(TEXT("bare substring run succeeds"), StartAndSelected(MakeRunParams({TEXT("Bravo")}), Selected).IsEmpty());
	TestEqual(TEXT("substring selects Bravo"), Selected.Num(), 1);

	TestTrue(TEXT("+ group run succeeds"), StartAndSelected(MakeRunParams({TEXT("AlphaFast+BravoDelay")}), Selected).IsEmpty());
	TestEqual(TEXT("+ selects two"), Selected.Num(), 2);

	TSharedPtr<FJsonObject> Exclude = MakeRunParams({TEXT("StartsWith:Cortex.Automation.Fixture")});
	Exclude->SetArrayField(TEXT("exclude"), MakeStringArray({TEXT("Bravo")}));
	TestTrue(TEXT("exclude run succeeds"), StartAndSelected(Exclude, Selected).IsEmpty());
	TestEqual(TEXT("exclude leaves two"), Selected.Num(), 2);
	TestFalse(TEXT("Bravo excluded"), Selected.Contains(TEXT("Cortex.Automation.Fixture.BravoDelay")));

	// Group predicates from UAutomationControllerSettings: Exclude is preserved; Tags are refused safely.
	UAutomationControllerSettings* Settings = GetMutableDefault<UAutomationControllerSettings>();
	const TArray<FAutomatedTestGroup> OriginalGroups = Settings->Groups;
	struct FSettingsRestore
	{
		UAutomationControllerSettings* Settings;
		TArray<FAutomatedTestGroup> Original;
		~FSettingsRestore() { Settings->Groups = Original; }
	} Restore{Settings, OriginalGroups};
	Settings->Groups.Reset();

	FAutomatedTestGroup Group;
	Group.Name = TEXT("CortexGroup");
	FAutomatedTestFilter GroupFilter;
	GroupFilter.Contains = TEXT("Alpha");
	FAutomatedTestFilterBase GroupExclude;
	GroupExclude.Contains = TEXT("Fast");
	GroupFilter.Exclude.Add(GroupExclude);
	Group.Filters.Add(GroupFilter);
	Settings->Groups.Add(Group);

	TestTrue(TEXT("group run succeeds"), StartAndSelected(MakeRunParams({TEXT("Group:CortexGroup")}), Selected).IsEmpty());
	TestEqual(TEXT("group exclude predicate removes AlphaFast"), Selected.Num(), 1);
	TestEqual(TEXT("group selects AlphaSlow"), Selected[0], FString(TEXT("Cortex.Automation.AlphaSlow")));

	FAutomatedTestGroup TagGroup;
	TagGroup.Name = TEXT("TagGroup");
	FAutomatedTestFilter TagFilter;
	TagFilter.Contains = TEXT("Alpha");
	TagFilter.Tags.Add(FAutomatedTestTagFilter(TEXT("fast")));
	TagGroup.Filters.Add(TagFilter);
	Settings->Groups.Add(TagGroup);
	const FCortexCommandResult TagGroupResult = Harness.Run(TEXT("run_tests"), MakeRunParams({TEXT("Group:TagGroup")}));
	TestFalse(TEXT("group with tag filters is refused safely"), TagGroupResult.bSuccess);
	TestEqual(TEXT("tag group error code"), TagGroupResult.ErrorCode, CortexErrorCodes::InvalidField);
	TestTrue(TEXT("tag group error explains refusal"), TagGroupResult.ErrorMessage.Contains(TEXT("tag filters")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexAutomationJobRetentionTest,
	"Cortex.Automation.Job.ReportsRetention",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexAutomationJobRetentionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAutomationJobTests;

	FHarness Harness;
	FString FirstJobId;
	for (int32 Index = 0; Index < 33; ++Index)
	{
		TSharedPtr<FJsonObject> StartParams = MakeRunParams({TEXT("AlphaFast")});
		const FString RequestedId = FString::Printf(TEXT("retention-%d"), Index);
		StartParams->SetStringField(TEXT("job_id"), RequestedId);
		const FCortexCommandResult Started = Harness.Run(TEXT("run_tests"), StartParams);
		if (!TestTrue(FString::Printf(TEXT("job %d starts"), Index), Started.bSuccess))
		{
			return false;
		}
		if (Index == 0)
		{
			FirstJobId = RequestedId;
		}
		Harness.Backend->BeginRunning();
		Harness.Backend->Complete({MakeOutcome(TEXT("Cortex.Automation.Fixture.AlphaFast"), TEXT("passed"), 0.01)});
		const FCortexCommandResult Done = Harness.Run(TEXT("get_run"), MakeJobParams(RequestedId));
		TestEqual(FString::Printf(TEXT("job %d succeeds"), Index), ReadString(Done, TEXT("status")), FString(TEXT("succeeded")));
	}

	const FCortexCommandResult Evicted = Harness.Run(TEXT("get_run"), MakeJobParams(FirstJobId));
	TestEqual(TEXT("oldest terminal job evicted"), Evicted.ErrorCode, CortexErrorCodes::JobNotFound);
	const FCortexCommandResult Last = Harness.Run(TEXT("get_run"), MakeJobParams(TEXT("retention-32")));
	TestTrue(TEXT("newest retained"), Last.bSuccess);
	const FCortexCommandResult Reports = Harness.Run(TEXT("list_reports"), MakeShared<FJsonObject>());
	TestEqual(TEXT("retained report count"), CountField(Reports, TEXT("count")), 32);
	const TArray<TSharedPtr<FJsonValue>>* Rows = ReadArray(Reports, TEXT("reports"));
	if (Rows != nullptr && Rows->Num() > 0)
	{
		const TSharedPtr<FJsonObject> FirstRow = ReadObject(*(*Rows)[0]);
		TestEqual(TEXT("reports newest first"), FirstRow.IsValid() ? FirstRow->GetStringField(TEXT("job_id")) : FString(), FString(TEXT("retention-32")));
	}

	return true;
}

#endif
