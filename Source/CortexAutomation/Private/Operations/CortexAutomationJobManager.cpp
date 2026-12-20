#include "Operations/CortexAutomationJobManager.h"

#include "CortexCommandRouter.h"
#include "CortexAutomationErrorCodes.h"
#include "Misc/Guid.h"
#include "Operations/CortexAutomationFilter.h"

namespace CortexAutomation
{
	namespace
	{
		constexpr int32 DefaultLimit = 50;
		constexpr int32 MaxLimit = 200;
		constexpr int32 MaxJobIdChars = 128;
		constexpr double DefaultTimeoutSeconds = 300.0;
		constexpr double MaxTimeoutSeconds = 3600.0;
		constexpr double DiscoveryTimeoutSeconds = 30.0;
		constexpr double StopGraceSeconds = 10.0;
		constexpr int32 MaxDiagnosticsPerKind = 10;
		constexpr int32 MaxDiagnosticChars = 512;
		constexpr int32 MaxTerminalJobs = 32;

		int32 CompareTestNames(const FString& A, const FString& B)
		{
			const int32 IgnoreCase = A.Compare(B, ESearchCase::IgnoreCase);
			return IgnoreCase != 0 ? IgnoreCase : A.Compare(B, ESearchCase::CaseSensitive);
		}

		bool IsValidJobId(const FString& JobId)
		{
			if (JobId.IsEmpty() || JobId.Len() > MaxJobIdChars)
			{
				return false;
			}
			for (const TCHAR Ch : JobId)
			{
				const bool bAllowed = FChar::IsAlnum(Ch) || Ch == TCHAR('.') || Ch == TCHAR('_') || Ch == TCHAR('-');
				if (!bAllowed)
				{
					return false;
				}
			}
			return true;
		}

		bool TryReadLimit(const TSharedPtr<FJsonObject>& Params, int32& OutLimit, FString& OutError)
		{
			OutLimit = DefaultLimit;
			if (!Params.IsValid() || !Params->HasField(TEXT("limit")))
			{
				return true;
			}
			double Number = 0.0;
			if (!Params->TryGetNumberField(TEXT("limit"), Number)
				|| !FMath::IsFinite(Number)
				|| FMath::FloorToDouble(Number) != Number
				|| Number < 1.0
				|| Number > static_cast<double>(MaxLimit))
			{
				OutError = FString::Printf(TEXT("limit must be an integer between 1 and %d"), MaxLimit);
				return false;
			}
			OutLimit = static_cast<int32>(Number);
			return true;
		}

		bool ParseNumericOffset(const FString& Text, int64& OutOffset)
		{
			if (Text.IsEmpty() || Text.Len() > 10)
			{
				return false;
			}
			for (const TCHAR Ch : Text)
			{
				if (!FChar::IsDigit(Ch))
				{
					return false;
				}
			}
			OutOffset = FCString::Atoi64(*Text);
			return OutOffset >= 0;
		}

		bool ParseFieldCursor(const FString& Cursor, const FString& ExpectedField, int32 MaxTotal, int32& OutOffset, FString& OutError)
		{
			FString Field;
			FString OffsetText;
			int64 ParsedOffset = 0;
			if (!Cursor.Split(TEXT(":"), &Field, &OffsetText)
				|| Field != ExpectedField
				|| !ParseNumericOffset(OffsetText, ParsedOffset)
				|| ParsedOffset > MaxTotal)
			{
				OutError = FString::Printf(TEXT("cursor is not a valid continuation for %s"), *ExpectedField);
				return false;
			}
			OutOffset = static_cast<int32>(ParsedOffset);
			return true;
		}

		FString TruncateDiagnostic(const FString& Message, bool& bTruncated)
		{
			if (Message.Len() <= MaxDiagnosticChars)
			{
				bTruncated = false;
				return Message;
			}
			bTruncated = true;
			return Message.Left(MaxDiagnosticChars - 3) + TEXT("...");
		}

		FString NormalizeState(const FString& State)
		{
			if (State == TEXT("passed") || State == TEXT("failed") || State == TEXT("skipped")
				|| State == TEXT("running") || State == TEXT("not_run"))
			{
				return State;
			}
			return TEXT("not_run");
		}

		void SetOptionalCursor(FJsonObject& Object, const TCHAR* Field, bool bHasMore, const FString& NextToken)
		{
			if (bHasMore)
			{
				Object.SetStringField(Field, NextToken);
			}
			else
			{
				Object.SetField(Field, MakeShared<FJsonValueNull>());
			}
		}

		TArray<TSharedPtr<FJsonValue>> StringsToJsonArray(const TArray<FString>& Strings)
		{
			TArray<TSharedPtr<FJsonValue>> Array;
			Array.Reserve(Strings.Num());
			for (const FString& String : Strings)
			{
				Array.Add(MakeShared<FJsonValueString>(String));
			}
			return Array;
		}

		bool ReadStringArrayField(
			const TSharedPtr<FJsonObject>& Params,
			const TCHAR* Field,
			bool bRequired,
			TArray<FString>& OutStrings,
			FString& OutError)
		{
			OutStrings.Reset();
			if (!Params.IsValid() || !Params->HasField(Field))
			{
				if (bRequired)
				{
					OutError = FString::Printf(TEXT("%s is required"), Field);
					return false;
				}
				return true;
			}
			const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
			if (!Params->TryGetArrayField(Field, Values) || Values == nullptr)
			{
				OutError = FString::Printf(TEXT("%s must be an array of strings"), Field);
				return false;
			}
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				FString Text;
				if (!Value.IsValid() || !Value->TryGetString(Text))
				{
					OutError = FString::Printf(TEXT("%s must contain only strings"), Field);
					return false;
				}
				OutStrings.Add(MoveTemp(Text));
			}
			return true;
		}
	}

	FCortexAutomationJobManager::FCortexAutomationJobManager(
		TSharedPtr<ICortexAutomationBackend> InBackend,
		TFunction<double()> InClock)
		: Backend(MoveTemp(InBackend))
		, Clock(MoveTemp(InClock))
	{
		if (!Clock)
		{
			Clock = []() { return FPlatformTime::Seconds(); };
		}
	}

	FCortexAutomationJobManager::~FCortexAutomationJobManager()
	{
		Shutdown();
	}

	void FCortexAutomationJobManager::Shutdown()
	{
		if (TickerHandle.IsValid())
		{
			FTSTicker::RemoveTicker(TickerHandle);
			TickerHandle.Reset();
		}
		if (ActiveJob.IsValid() && ActiveJob->bCancelCallbackPending && ActiveJob->CancelCallback)
		{
			auto Callback = MoveTemp(ActiveJob->CancelCallback);
			ActiveJob->bCancelCallbackPending = false;
			Callback(FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				TEXT("CortexAutomation module shut down while cancellation was in progress")));
		}
		if (Backend.IsValid())
		{
			Backend->Reset();
			Backend.Reset();
		}
		ActiveJob.Reset();
		Jobs.Reset();
		JobOrder.Reset();
		TerminalOrder.Reset();
	}

	void FCortexAutomationJobManager::EnsureTicker()
	{
		if (!TickerHandle.IsValid())
		{
			TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
				FTickerDelegate::CreateRaw(this, &FCortexAutomationJobManager::Tick), 0.0f);
		}
	}

	void FCortexAutomationJobManager::StopTickerIfIdle()
	{
		if (bInTicker)
		{
			return;
		}
		const bool bActive = ActiveJob.IsValid() && ActiveJob->Phase != EJobPhase::Terminal;
		const bool bDraining = Backend.IsValid() && Backend->IsDraining();
		if (!bActive && !bDraining && TickerHandle.IsValid())
		{
			FTSTicker::RemoveTicker(TickerHandle);
			TickerHandle.Reset();
		}
	}

	bool FCortexAutomationJobManager::Tick(float DeltaTime)
	{
		(void)DeltaTime;
		bInTicker = true;
		Refresh(Clock());
		const bool bActive = ActiveJob.IsValid() && ActiveJob->Phase != EJobPhase::Terminal;
		const bool bDraining = Backend.IsValid() && Backend->IsDraining();
		const bool bKeep = bActive || bDraining;
		bInTicker = false;
		if (!bKeep)
		{
			TickerHandle.Reset();
		}
		return bKeep;
	}

	TSharedPtr<FCortexAutomationJobManager::FJob> FCortexAutomationJobManager::FindJob(const FString& JobId) const
	{
		const TSharedPtr<FJob>* Found = Jobs.Find(JobId);
		return Found != nullptr ? *Found : nullptr;
	}

	FJobCounts FCortexAutomationJobManager::ComputeCounts(const FJob& Job) const
	{
		FJobCounts Counts;
		Counts.Total = Job.Outcomes.Num();
		for (const FJobTestOutcome& Outcome : Job.Outcomes)
		{
			if (Outcome.State == TEXT("passed"))
			{
				Counts.Passed++;
			}
			else if (Outcome.State == TEXT("failed"))
			{
				Counts.Failed++;
			}
			else if (Outcome.State == TEXT("skipped"))
			{
				Counts.Skipped++;
			}
			else if (Outcome.State == TEXT("running"))
			{
				Counts.Running++;
			}
			else
			{
				Counts.NotRun++;
			}
		}
		return Counts;
	}

	TSharedPtr<FJsonObject> FCortexAutomationJobManager::BuildCountsJson(const FJobCounts& Counts) const
	{
		TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetNumberField(TEXT("total"), Counts.Total);
		Object->SetNumberField(TEXT("passed"), Counts.Passed);
		Object->SetNumberField(TEXT("failed"), Counts.Failed);
		Object->SetNumberField(TEXT("skipped"), Counts.Skipped);
		Object->SetNumberField(TEXT("running"), Counts.Running);
		Object->SetNumberField(TEXT("not_run"), Counts.NotRun);
		return Object;
	}

	TSharedPtr<FJsonObject> FCortexAutomationJobManager::BuildSummary(const FJob& Job, double NowSeconds) const
	{
		TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetStringField(TEXT("job_id"), Job.JobId);
		Object->SetStringField(TEXT("status"), Job.Status);
		if (Job.Phase == EJobPhase::Stopping && Job.StopTargetStatus == TEXT("cancelled"))
		{
			Object->SetBoolField(TEXT("cancel_requested"), true);
		}
		Object->SetStringField(TEXT("started_at"), Job.StartedAtText);
		const double Elapsed = Job.Phase == EJobPhase::Terminal
			? Job.ElapsedSeconds
			: FMath::Max(0.0, NowSeconds - Job.StartMonotonic);
		Object->SetNumberField(TEXT("elapsed_seconds"), Elapsed);
		Object->SetNumberField(TEXT("test_count"), Job.SelectedPaths.Num());
		Object->SetObjectField(TEXT("counts"), BuildCountsJson(ComputeCounts(Job)));
		Object->SetNumberField(TEXT("dirty_package_count"), Job.bHasDirtySnapshot ? Job.TerminalDirty.Num() : 0);
		if (!Job.Message.IsEmpty())
		{
			Object->SetStringField(TEXT("message"), Job.Message);
		}
		return Object;
	}

	FCortexCommandResult FCortexAutomationJobManager::BuildSummaryResult(const FJob& Job, double NowSeconds) const
	{
		return FCortexCommandRouter::Success(BuildSummary(Job, NowSeconds));
	}

	void FCortexAutomationJobManager::RefreshLiveOutcomes(FJob& Job)
	{
		if (Job.Phase == EJobPhase::Terminal || Job.bOutcomesFrozen)
		{
			return;
		}
		TArray<FTestOutcome> Raw;
		if (Job.Phase != EJobPhase::Discovering && Backend.IsValid())
		{
			Raw = Backend->CollectOutcomes(Job.SelectedPaths);
		}
		Job.Outcomes.Reset();
		Job.Outcomes.Reserve(Job.SelectedPaths.Num());
		TMap<FString, const FTestOutcome*> ByName;
		for (const FTestOutcome& Outcome : Raw)
		{
			ByName.Add(Outcome.FullName, &Outcome);
		}
		for (const FString& FullName : Job.SelectedPaths)
		{
			FJobTestOutcome Capped;
			Capped.FullName = FullName;
			const FTestOutcome* const* Found = ByName.Find(FullName);
			if (Found != nullptr && *Found != nullptr)
			{
				const FTestOutcome& Source = **Found;
				Capped.State = NormalizeState(Source.State);
				Capped.DurationSeconds = FMath::Max(0.0, Source.DurationSeconds);
				Capped.ErrorsTotal = Source.Errors.Num();
				Capped.WarningsTotal = Source.Warnings.Num();
				const int32 ErrorCount = FMath::Min(Source.Errors.Num(), MaxDiagnosticsPerKind);
				for (int32 Index = 0; Index < ErrorCount; ++Index)
				{
					bool bTruncated = false;
					Capped.Errors.Add(TruncateDiagnostic(Source.Errors[Index], bTruncated));
					Capped.bErrorsTruncated |= bTruncated;
				}
				Capped.bErrorsTruncated |= Source.Errors.Num() > ErrorCount;
				const int32 WarningCount = FMath::Min(Source.Warnings.Num(), MaxDiagnosticsPerKind);
				for (int32 Index = 0; Index < WarningCount; ++Index)
				{
					bool bTruncated = false;
					Capped.Warnings.Add(TruncateDiagnostic(Source.Warnings[Index], bTruncated));
					Capped.bWarningsTruncated |= bTruncated;
				}
				Capped.bWarningsTruncated |= Source.Warnings.Num() > WarningCount;
			}
			Job.Outcomes.Add(MoveTemp(Capped));
		}
	}

	void FCortexAutomationJobManager::FreezeOutcomes(FJob& Job)
	{
		if (Job.bOutcomesFrozen)
		{
			return;
		}
		RefreshLiveOutcomes(Job);
		Job.bOutcomesFrozen = true;
	}

	TArray<FDirtySnapshotEntry> FCortexAutomationJobManager::SnapshotDirty(const FJob& Job) const
	{
		TArray<FDirtySnapshotEntry> Result;
		if (!Backend.IsValid())
		{
			return Result;
		}
		TArray<FDirtyPackage> Current = Backend->CollectDirtyPackages();
		Current.Sort([](const FDirtyPackage& A, const FDirtyPackage& B)
		{
			return A.PackageName < B.PackageName;
		});
		Result.Reserve(Current.Num());
		for (const FDirtyPackage& Package : Current)
		{
			FDirtySnapshotEntry Entry;
			Entry.PackageName = Package.PackageName;
			Entry.File = Package.File;
			Entry.bPreexisting = Job.BaselineDirty.Contains(Package.PackageName);
			Result.Add(MoveTemp(Entry));
		}
		return Result;
	}

	void FCortexAutomationJobManager::CompleteTerminal(
		TSharedPtr<FJob> Job,
		const FString& Status,
		const FString& Message,
		double NowSeconds)
	{
		if (!Job.IsValid() || Job->Phase == EJobPhase::Terminal)
		{
			return;
		}
		FreezeOutcomes(*Job);
		Job->Phase = EJobPhase::Terminal;
		Job->Status = Status;
		Job->Message = Message;
		Job->ElapsedSeconds = FMath::Max(0.0, NowSeconds - Job->StartMonotonic);
		Job->TerminalDirty = SnapshotDirty(*Job);
		Job->bHasDirtySnapshot = true;
		const bool bInvokeCancelCallback = Job->bCancelCallbackPending && Job->CancelCallback;
		FDeferredResponseCallback CancelCallback = MoveTemp(Job->CancelCallback);
		Job->CancelCallback = nullptr;
		Job->bCancelCallbackPending = false;

		if (Backend.IsValid())
		{
			Backend->Reset();
		}
		if (ActiveJob.Get() == Job.Get())
		{
			ActiveJob.Reset();
		}
		TerminalOrder.Add(Job->JobId);
		while (TerminalOrder.Num() > MaxTerminalJobs)
		{
			const FString Evicted = TerminalOrder[0];
			TerminalOrder.RemoveAt(0);
			Jobs.Remove(Evicted);
			JobOrder.Remove(Evicted);
		}
		StopTickerIfIdle();
		if (bInvokeCancelCallback && CancelCallback)
		{
			CancelCallback(FCortexCommandRouter::Success(BuildSummary(*Job, NowSeconds)));
		}
	}

	void FCortexAutomationJobManager::Refresh(double NowSeconds)
	{
		if (Backend.IsValid())
		{
			Backend->TickDrain(NowSeconds);
		}
		if (!ActiveJob.IsValid() || ActiveJob->Phase == EJobPhase::Terminal || !Backend.IsValid())
		{
			return;
		}
		TSharedPtr<FJob> Job = ActiveJob;
		EBackendState BackendState = Backend->PollState();
		if (Job->Phase == EJobPhase::Discovering
			&& (BackendState == EBackendState::Running || BackendState == EBackendState::Completed))
		{
			Job->Phase = EJobPhase::Running;
		}
		const double Elapsed = NowSeconds - Job->StartMonotonic;

		if (Job->Phase == EJobPhase::Discovering)
		{
			const double EffectiveTimeout = FMath::Min(Job->TimeoutSeconds, DiscoveryTimeoutSeconds);
			if (Elapsed >= EffectiveTimeout)
			{
				CompleteTerminal(Job, TEXT("timed_out"),
					FString::Printf(TEXT("Timed out after %.3f seconds before tests started"), EffectiveTimeout),
					NowSeconds);
				return;
			}
			if (BackendState == EBackendState::Failed)
			{
				CompleteTerminal(Job, TEXT("failed"), Backend->GetFailureReason(), NowSeconds);
			}
			return;
		}

		if (Job->Phase == EJobPhase::Running && Elapsed >= Job->TimeoutSeconds)
		{
			const FString TimeoutMessage = FString::Printf(
				TEXT("Timed out after %.3f seconds"), Job->TimeoutSeconds);
			Job->Phase = EJobPhase::Stopping;
			Job->StopTargetStatus = TEXT("timed_out");
			Job->StopMessage = TimeoutMessage;
			Job->StopRequestedAt = NowSeconds;
			Backend->RequestStop();
			BackendState = Backend->PollState();
		}

		if (Job->Phase == EJobPhase::Running)
		{
			if (BackendState == EBackendState::Completed)
			{
				FreezeOutcomes(*Job);
				const FJobCounts Counts = ComputeCounts(*Job);
				if (Counts.Failed > 0)
				{
					CompleteTerminal(Job, TEXT("failed"), FString(), NowSeconds);
				}
				else if (Counts.Running > 0 || Counts.NotRun > 0)
				{
					CompleteTerminal(Job, TEXT("failed"),
						FString::Printf(TEXT("%d selected test(s) did not run"), Counts.Running + Counts.NotRun),
						NowSeconds);
				}
				else
				{
					CompleteTerminal(Job, TEXT("succeeded"), FString(), NowSeconds);
				}
				return;
			}
			if (BackendState == EBackendState::Failed)
			{
				CompleteTerminal(Job, TEXT("failed"), Backend->GetFailureReason(), NowSeconds);
				return;
			}
			return;
		}

		if (Job->Phase == EJobPhase::Stopping)
		{
			if (Backend->IsStopConfirmed())
			{
				CompleteTerminal(Job, Job->StopTargetStatus, Job->StopMessage, NowSeconds);
				return;
			}
			if (NowSeconds - Job->StopRequestedAt > StopGraceSeconds)
			{
				CompleteTerminal(Job, Job->StopTargetStatus,
					Job->StopMessage + TEXT(" (worker teardown was not confirmed within 10 seconds)"),
					NowSeconds);
			}
		}
	}

	FCortexCommandResult FCortexAutomationJobManager::ListTests(const TSharedPtr<FJsonObject>& Params) const
	{
		if (!Backend.IsValid())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Automation backend is unavailable"));
		}
		FString Reason;
		if (!Backend->IsAvailable(Reason))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, Reason);
		}

		FString Prefix;
		FString Contains;
		if (Params.IsValid() && Params->HasField(TEXT("prefix")))
		{
			if (!Params->TryGetStringField(TEXT("prefix"), Prefix))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("prefix must be a string"));
			}
		}
		if (Params.IsValid() && Params->HasField(TEXT("contains")))
		{
			if (!Params->TryGetStringField(TEXT("contains"), Contains))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("contains must be a string"));
			}
		}
		int32 Limit = DefaultLimit;
		FString ValidationError;
		if (!TryReadLimit(Params, Limit, ValidationError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
		}
		FString Cursor;
		bool bHasCursor = false;
		int32 Offset = 0;
		if (Params.IsValid() && Params->HasField(TEXT("cursor")))
		{
			if (!Params->TryGetStringField(TEXT("cursor"), Cursor))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("cursor must be a string"));
			}
			bHasCursor = true;
		}

		TArray<FTestListing> AllTests = Backend->ListTests();
		TArray<FTestListing> Matched;
		Matched.Reserve(AllTests.Num());
		for (FTestListing& Listing : AllTests)
		{
			if (!Prefix.IsEmpty() && !Listing.FullName.StartsWith(Prefix))
			{
				continue;
			}
			if (!Contains.IsEmpty() && !Listing.FullName.Contains(Contains))
			{
				continue;
			}
			Matched.Add(MoveTemp(Listing));
		}
		Matched.Sort([](const FTestListing& A, const FTestListing& B)
		{
			return CompareTestNames(A.FullName, B.FullName) < 0;
		});

		const int32 Total = Matched.Num();
		if (bHasCursor)
		{
			int64 ParsedOffset = 0;
			if (!ParseNumericOffset(Cursor, ParsedOffset) || ParsedOffset > Total)
			{
				return FCortexCommandRouter::Error(
					CortexAutomationErrorCodes::InvalidCursor,
					TEXT("cursor is not a valid continuation for list_tests"));
			}
			Offset = static_cast<int32>(ParsedOffset);
		}

		const int32 End = FMath::Min(Offset + Limit, Total);
		TArray<TSharedPtr<FJsonValue>> TestsJson;
		TestsJson.Reserve(FMath::Max(0, End - Offset));
		for (int32 Index = Offset; Index < End; ++Index)
		{
			const FTestListing& Listing = Matched[Index];
			TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("full_name"), Listing.FullName);
			Entry->SetStringField(TEXT("display_name"), Listing.DisplayName);
			Entry->SetStringField(TEXT("test_name"), Listing.TestName);
			Entry->SetArrayField(TEXT("flags"), StringsToJsonArray(FlagsToStrings(Listing.Flags)));
			Entry->SetBoolField(TEXT("enabled"), true);
			Entry->SetArrayField(TEXT("tags"), StringsToJsonArray(Listing.Tags));
			Entry->SetStringField(TEXT("source_file"), Listing.SourceFile);
			Entry->SetNumberField(TEXT("source_line"), Listing.SourceLine);
			TestsJson.Add(MakeShared<FJsonValueObject>(Entry));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetNumberField(TEXT("total"), Total);
		Data->SetNumberField(TEXT("returned_count"), TestsJson.Num());
		const bool bHasMore = End < Total;
		Data->SetBoolField(TEXT("has_more"), bHasMore);
		SetOptionalCursor(*Data, TEXT("next_cursor"), bHasMore, FString::Printf(TEXT("%d"), End));
		Data->SetArrayField(TEXT("tests"), TestsJson);
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult FCortexAutomationJobManager::RunTests(const TSharedPtr<FJsonObject>& Params)
	{
		if (!Backend.IsValid())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Automation backend is unavailable"));
		}
		if (FCortexCommandRouter::IsInBatch())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				TEXT("automation.run_tests must be dispatched directly, not inside a batch"));
		}

		TArray<FString> Filters;
		TArray<FString> Exclude;
		FString ValidationError;
		if (!ReadStringArrayField(Params, TEXT("filters"), true, Filters, ValidationError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
		}
		if (!ReadStringArrayField(Params, TEXT("exclude"), false, Exclude, ValidationError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
		}

		FFilterSpec Spec;
		if (!ParseFilterArray(Filters, Spec, ValidationError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
		}
		if (!Exclude.IsEmpty() && !ParseFilterList(Exclude, Spec.Exclude, ValidationError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
		}

		double TimeoutSeconds = DefaultTimeoutSeconds;
		if (Params.IsValid() && Params->HasField(TEXT("timeout_seconds")))
		{
			double Number = 0.0;
			if (!Params->TryGetNumberField(TEXT("timeout_seconds"), Number)
				|| !FMath::IsFinite(Number)
				|| Number <= 0.0
				|| Number > MaxTimeoutSeconds)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("timeout_seconds must be a finite number greater than 0 and at most %.0f"), MaxTimeoutSeconds));
			}
			TimeoutSeconds = Number;
		}

		FString RequestedJobId;
		if (Params.IsValid() && Params->HasField(TEXT("job_id")))
		{
			if (!Params->TryGetStringField(TEXT("job_id"), RequestedJobId) || !IsValidJobId(RequestedJobId))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					TEXT("job_id must be 1-128 characters of [A-Za-z0-9._-]"));
			}
		}

		if (!RequestedJobId.IsEmpty() && FindJob(RequestedJobId).IsValid())
		{
			return FCortexCommandRouter::Error(
				CortexAutomationErrorCodes::JobAlreadyExists,
				FString::Printf(TEXT("Automation job already exists: %s"), *RequestedJobId));
		}

		FString Reason;
		if (!Backend->IsAvailable(Reason))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, Reason);
		}
		if (ActiveJob.IsValid() || Backend->IsBusy(Reason))
		{
			return FCortexCommandRouter::Error(
				CortexAutomationErrorCodes::AutomationBusy,
				Reason.IsEmpty() ? TEXT("An automation run is already active in this editor") : Reason);
		}
		if (Backend->IsPieActive(Reason))
		{
			return FCortexCommandRouter::Error(CortexAutomationErrorCodes::AutomationBusy, Reason);
		}

		const double Now = Clock();
		const TArray<FTestListing> AllTests = Backend->ListTests();
		TSet<FString> Seen;
		TArray<FString> SelectedPaths;
		for (const FTestListing& Listing : AllTests)
		{
			if (FilterSpecMatches(Spec, Listing.FullName) && !Seen.Contains(Listing.FullName))
			{
				Seen.Add(Listing.FullName);
				SelectedPaths.Add(Listing.FullName);
			}
		}
		if (SelectedPaths.Num() == 0)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::NoMatches,
				TEXT("No automation tests matched the requested filters"));
		}
		SelectedPaths.Sort([](const FString& A, const FString& B)
		{
			return CompareTestNames(A, B) < 0;
		});

		TSharedPtr<FJob> Job = MakeShared<FJob>();
		Job->JobId = RequestedJobId.IsEmpty()
			? FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphens)
			: RequestedJobId;
		Job->Phase = EJobPhase::Discovering;
		Job->Status = TEXT("running");
		Job->StartedAtText = FDateTime::UtcNow().ToIso8601();
		Job->StartMonotonic = Now;
		Job->TimeoutSeconds = TimeoutSeconds;
		Job->SelectedPaths = SelectedPaths;
		for (const FDirtyPackage& Package : Backend->CollectDirtyPackages())
		{
			Job->BaselineDirty.Add(Package.PackageName);
		}

		Jobs.Add(Job->JobId, Job);
		JobOrder.Add(Job->JobId);
		ActiveJob = Job;
		EnsureTicker();
		Backend->StartRun(SelectedPaths, Now + TimeoutSeconds);

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("job_id"), Job->JobId);
		Data->SetStringField(TEXT("status"), TEXT("running"));
		Data->SetNumberField(TEXT("test_count"), SelectedPaths.Num());
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult FCortexAutomationJobManager::GetRun(const TSharedPtr<FJsonObject>& Params)
	{
		FString JobId;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("job_id"), JobId) || JobId.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("job_id is required"));
		}
		FString Field = TEXT("tests");
		if (Params->HasField(TEXT("field")))
		{
			if (!Params->TryGetStringField(TEXT("field"), Field) || (Field != TEXT("tests") && Field != TEXT("dirty_packages")))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					TEXT("field must be 'tests' or 'dirty_packages'"));
			}
		}
		int32 Limit = DefaultLimit;
		FString ValidationError;
		if (!TryReadLimit(Params, Limit, ValidationError))
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
		}
		FString Cursor;
		bool bHasCursor = false;
		if (Params->HasField(TEXT("cursor")))
		{
			if (!Params->TryGetStringField(TEXT("cursor"), Cursor))
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("cursor must be a string"));
			}
			bHasCursor = true;
		}

		const double Now = Clock();
		Refresh(Now);
		TSharedPtr<FJob> Job = FindJob(JobId);
		if (!Job.IsValid())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::JobNotFound,
				FString::Printf(TEXT("Automation job was not found: %s"), *JobId));
		}
		if (Job->Phase != EJobPhase::Terminal)
		{
			RefreshLiveOutcomes(*Job);
		}

		const int32 Total = Field == TEXT("tests")
			? Job->Outcomes.Num()
			: (Job->bHasDirtySnapshot ? Job->TerminalDirty.Num() : 0);
		int32 Offset = 0;
		if (bHasCursor)
		{
			if (!ParseFieldCursor(Cursor, Field, Total, Offset, ValidationError))
			{
				return FCortexCommandRouter::Error(CortexAutomationErrorCodes::InvalidCursor, ValidationError);
			}
		}

		TSharedPtr<FJsonObject> Data = BuildSummary(*Job, Now);
		Data->SetStringField(TEXT("field"), Field);
		const int32 End = FMath::Min(Offset + Limit, Total);
		const bool bHasMore = End < Total;
		Data->SetNumberField(TEXT("returned_count"), FMath::Max(0, End - Offset));
		Data->SetBoolField(TEXT("has_more"), bHasMore);
		SetOptionalCursor(*Data, TEXT("next_cursor"), bHasMore, FString::Printf(TEXT("%s:%d"), *Field, End));

		if (Field == TEXT("tests"))
		{
			TArray<TSharedPtr<FJsonValue>> TestsJson;
			TestsJson.Reserve(FMath::Max(0, End - Offset));
			for (int32 Index = Offset; Index < End; ++Index)
			{
				const FJobTestOutcome& Outcome = Job->Outcomes[Index];
				TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
				Entry->SetStringField(TEXT("full_name"), Outcome.FullName);
				Entry->SetStringField(TEXT("state"), Outcome.State);
				Entry->SetNumberField(TEXT("duration_seconds"), Outcome.DurationSeconds);
				Entry->SetArrayField(TEXT("errors"), StringsToJsonArray(Outcome.Errors));
				Entry->SetArrayField(TEXT("warnings"), StringsToJsonArray(Outcome.Warnings));
				Entry->SetNumberField(TEXT("errors_total"), Outcome.ErrorsTotal);
				Entry->SetNumberField(TEXT("warnings_total"), Outcome.WarningsTotal);
				Entry->SetBoolField(TEXT("errors_truncated"), Outcome.bErrorsTruncated);
				Entry->SetBoolField(TEXT("warnings_truncated"), Outcome.bWarningsTruncated);
				TestsJson.Add(MakeShared<FJsonValueObject>(Entry));
			}
			Data->SetArrayField(TEXT("tests"), TestsJson);
		}
		else
		{
			TArray<TSharedPtr<FJsonValue>> DirtyJson;
			DirtyJson.Reserve(FMath::Max(0, End - Offset));
			for (int32 Index = Offset; Index < End; ++Index)
			{
				const FDirtySnapshotEntry& Dirty = Job->TerminalDirty[Index];
				TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
				Entry->SetStringField(TEXT("package"), Dirty.PackageName);
				Entry->SetStringField(TEXT("file"), Dirty.File);
				Entry->SetBoolField(TEXT("preexisting"), Dirty.bPreexisting);
				DirtyJson.Add(MakeShared<FJsonValueObject>(Entry));
			}
			Data->SetArrayField(TEXT("dirty_packages"), DirtyJson);
		}
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult FCortexAutomationJobManager::CancelRun(
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback)
	{
		FString JobId;
		if (!Params.IsValid() || !Params->TryGetStringField(TEXT("job_id"), JobId) || JobId.IsEmpty())
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("job_id is required"));
		}
		const double Now = Clock();
		Refresh(Now);
		TSharedPtr<FJob> Job = FindJob(JobId);
		if (!Job.IsValid())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::JobNotFound,
				FString::Printf(TEXT("Automation job was not found: %s"), *JobId));
		}
		if (Job->Phase == EJobPhase::Terminal)
		{
			return BuildSummaryResult(*Job, Now);
		}
		if (Job->Phase == EJobPhase::Stopping)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				TEXT("Cancellation is already in progress for this job"));
		}
		if (Job->Phase == EJobPhase::Discovering)
		{
			CompleteTerminal(Job, TEXT("cancelled"), TEXT("Cancelled"), Now);
			return BuildSummaryResult(*Job, Now);
		}
		if (!DeferredCallback)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				TEXT("automation.cancel_run requires the deferred response of the TCP command route"));
		}

		Job->Phase = EJobPhase::Stopping;
		Job->StopTargetStatus = TEXT("cancelled");
		Job->StopMessage = TEXT("Cancelled");
		Job->StopRequestedAt = Now;
		Job->bCancelCallbackPending = true;
		Job->CancelCallback = MoveTemp(DeferredCallback);
		Backend->RequestStop();
		EnsureTicker();

		FCortexCommandResult Deferred;
		Deferred.bIsDeferred = true;
		Deferred.DeferredTimeoutSeconds = 15.0;
		return Deferred;
	}

	FCortexCommandResult FCortexAutomationJobManager::ListReports(const TSharedPtr<FJsonObject>& Params)
	{
		(void)Params;
		const double Now = Clock();
		Refresh(Now);
		if (ActiveJob.IsValid() && ActiveJob->Phase != EJobPhase::Terminal)
		{
			RefreshLiveOutcomes(*ActiveJob);
		}

		TArray<TSharedPtr<FJsonValue>> ReportsJson;
		ReportsJson.Reserve(JobOrder.Num());
		for (int32 Index = JobOrder.Num() - 1; Index >= 0; --Index)
		{
			const TSharedPtr<FJob>* Found = Jobs.Find(JobOrder[Index]);
			if (Found == nullptr || !Found->IsValid())
			{
				continue;
			}
			const FJob& Job = **Found;
			TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("job_id"), Job.JobId);
			Entry->SetStringField(TEXT("status"), Job.Status);
			Entry->SetStringField(TEXT("started_at"), Job.StartedAtText);
			const double Elapsed = Job.Phase == EJobPhase::Terminal
				? Job.ElapsedSeconds
				: FMath::Max(0.0, Now - Job.StartMonotonic);
			Entry->SetNumberField(TEXT("elapsed_seconds"), Elapsed);
			Entry->SetNumberField(TEXT("test_count"), Job.SelectedPaths.Num());
			Entry->SetObjectField(TEXT("counts"), BuildCountsJson(ComputeCounts(Job)));
			Entry->SetNumberField(TEXT("timeout_seconds"), Job.TimeoutSeconds);
			Entry->SetNumberField(TEXT("dirty_package_count"), Job.bHasDirtySnapshot ? Job.TerminalDirty.Num() : 0);
			ReportsJson.Add(MakeShared<FJsonValueObject>(Entry));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetNumberField(TEXT("count"), ReportsJson.Num());
		Data->SetArrayField(TEXT("reports"), ReportsJson);
		return FCortexCommandRouter::Success(Data);
	}
}
