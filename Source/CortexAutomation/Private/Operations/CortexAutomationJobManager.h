#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Operations/CortexAutomationBackend.h"

namespace CortexAutomation
{
	struct FJobTestOutcome
	{
		FString FullName;
		FString State = TEXT("not_run");
		double DurationSeconds = 0.0;
		TArray<FString> Errors;
		TArray<FString> Warnings;
		int32 ErrorsTotal = 0;
		int32 WarningsTotal = 0;
		bool bErrorsTruncated = false;
		bool bWarningsTruncated = false;
	};

	struct FDirtySnapshotEntry
	{
		FString PackageName;
		FString File;
		bool bPreexisting = false;
	};

	struct FJobCounts
	{
		int32 Total = 0;
		int32 Passed = 0;
		int32 Failed = 0;
		int32 Skipped = 0;
		int32 Running = 0;
		int32 NotRun = 0;
	};

	class FCortexAutomationJobManager
	{
	public:
		FCortexAutomationJobManager(TSharedPtr<ICortexAutomationBackend> InBackend, TFunction<double()> InClock = nullptr);
		~FCortexAutomationJobManager();

		void Shutdown();

		FCortexCommandResult ListTests(const TSharedPtr<FJsonObject>& Params) const;
		FCortexCommandResult RunTests(const TSharedPtr<FJsonObject>& Params);
		FCortexCommandResult GetRun(const TSharedPtr<FJsonObject>& Params);
		FCortexCommandResult CancelRun(const TSharedPtr<FJsonObject>& Params, FDeferredResponseCallback DeferredCallback);
		FCortexCommandResult ListReports(const TSharedPtr<FJsonObject>& Params);

	private:
		enum class EJobPhase : uint8
		{
			Discovering,
			Running,
			Stopping,
			Terminal,
		};

		struct FJob
		{
			FString JobId;
			EJobPhase Phase = EJobPhase::Discovering;
			FString Status = TEXT("running");
			FString StartedAtText;
			double StartMonotonic = 0.0;
			double ElapsedSeconds = 0.0;
			double TimeoutSeconds = 300.0;
			TArray<FString> SelectedPaths;
			TSet<FString> BaselineDirty;
			TArray<FJobTestOutcome> Outcomes;
			bool bOutcomesFrozen = false;
			TArray<FDirtySnapshotEntry> TerminalDirty;
			bool bHasDirtySnapshot = false;
			FString Message;
			FString StopTargetStatus;
			FString StopMessage;
			double StopRequestedAt = 0.0;
			bool bCancelCallbackPending = false;
			FDeferredResponseCallback CancelCallback;
		};

		bool Tick(float DeltaTime);
		void EnsureTicker();
		void StopTickerIfIdle();
		void Refresh(double NowSeconds);
		void RefreshLiveOutcomes(FJob& Job);
		void FreezeOutcomes(FJob& Job);
		void CompleteTerminal(TSharedPtr<FJob> Job, const FString& Status, const FString& Message, double NowSeconds);
		TArray<FDirtySnapshotEntry> SnapshotDirty(const FJob& Job) const;
		FJobCounts ComputeCounts(const FJob& Job) const;
		TSharedPtr<FJsonObject> BuildSummary(const FJob& Job, double NowSeconds) const;
		TSharedPtr<FJsonObject> BuildCountsJson(const FJobCounts& Counts) const;
		FCortexCommandResult BuildSummaryResult(const FJob& Job, double NowSeconds) const;
		TSharedPtr<FJob> FindJob(const FString& JobId) const;

		TSharedPtr<ICortexAutomationBackend> Backend;
		TFunction<double()> Clock;
		TMap<FString, TSharedPtr<FJob>> Jobs;
		TArray<FString> JobOrder;
		TArray<FString> TerminalOrder;
		TSharedPtr<FJob> ActiveJob;
		FTSTicker::FDelegateHandle TickerHandle;
		bool bInTicker = false;
	};
}
