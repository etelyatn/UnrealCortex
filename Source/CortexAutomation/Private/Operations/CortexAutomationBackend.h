#pragma once

#include "CoreMinimal.h"
#include "CortexAutomationTypes.h"
#include "IAutomationControllerManager.h"

namespace CortexAutomation
{
	/** Engine boundary for automation test discovery and runs. Tests inject a deterministic fake. */
	class ICortexAutomationBackend
	{
	public:
		virtual ~ICortexAutomationBackend() = default;

		virtual bool IsAvailable(FString& OutReason) const = 0;
		virtual bool IsBusy(FString& OutReason) const = 0;
		virtual bool IsPieActive(FString& OutReason) const = 0;
		virtual bool IsDraining() const = 0;

		virtual TArray<FTestListing> ListTests() const = 0;
		virtual TArray<FDirtyPackage> CollectDirtyPackages() const = 0;

		virtual void StartRun(const TArray<FString>& SelectedPaths, double TimeoutAtSeconds) = 0;
		virtual EBackendState PollState() = 0;
		virtual FString GetFailureReason() const = 0;
		virtual bool IsStopConfirmed() const = 0;
		virtual TArray<FTestOutcome> CollectOutcomes(const TArray<FString>& SelectedPaths) = 0;
		virtual void RequestStop() = 0;
		virtual void TickDrain(double NowSeconds) = 0;
		virtual void Reset() = 0;
	};

	class FCortexAutomationEngineBackend : public ICortexAutomationBackend
	{
	public:
		explicit FCortexAutomationEngineBackend(TFunction<double()> InClock = nullptr);
		virtual ~FCortexAutomationEngineBackend() override;

		virtual bool IsAvailable(FString& OutReason) const override;
		virtual bool IsBusy(FString& OutReason) const override;
		virtual bool IsPieActive(FString& OutReason) const override;
		virtual bool IsDraining() const override;
		virtual TArray<FTestListing> ListTests() const override;
		virtual TArray<FDirtyPackage> CollectDirtyPackages() const override;
		virtual void StartRun(const TArray<FString>& SelectedPaths, double TimeoutAtSeconds) override;
		virtual EBackendState PollState() override;
		virtual FString GetFailureReason() const override;
		virtual bool IsStopConfirmed() const override;
		virtual TArray<FTestOutcome> CollectOutcomes(const TArray<FString>& SelectedPaths) override;
		virtual void RequestStop() override;
		virtual void TickDrain(double NowSeconds) override;
		virtual void Reset() override;

	private:
		void HandleTestsRefreshed();
		void HandleTestsComplete();
		bool Fail(const FString& Reason);
		bool VerifyLocalWorker();
		void RestoreFilterSelection();
		void RemoveDelegates();
		void CleanupFull();

		TFunction<double()> Clock;
		IAutomationControllerManagerPtr Controller;
		FDelegateHandle TestsRefreshedHandle;
		FDelegateHandle TestsCompleteHandle;
		FDelegateHandle ModulesChangedHandle;

		EBackendState State = EBackendState::Idle;
		FString FailureReason;
		TArray<FString> SelectedPaths;
		TArray<FString> PreviousEnabledNames;
		double TimeoutAt = 0.0;
		double DrainDeadline = 0.0;
		mutable TArray<FTestListing> CachedListings;
		mutable bool bHasCachedListings = false;

		bool bStopRequested = false;
		uint64 StopRequestedFrame = 0;
		bool bDiscoveryRefreshPending = false;
		bool bAwaitingRefreshDrain = false;
		bool bAwaitingStopDrain = false;
		bool bDrainCleanupPending = false;
	};
}
