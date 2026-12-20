#include "Operations/CortexAutomationBackend.h"

#include "AutomationState.h"
#include "Operations/CortexDirtyPackageOps.h"
#include "Editor.h"
#include "Engine/World.h"
#include "IAutomationControllerManager.h"
#include "IAutomationControllerModule.h"
#include "IAutomationReport.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/FilterCollection.h"
#include "CoreGlobals.h"
#include "Modules/ModuleManager.h"

namespace CortexAutomation
{
	namespace
	{
		IAutomationControllerModule* GetControllerModule()
		{
			return FModuleManager::GetModulePtr<IAutomationControllerModule>(TEXT("AutomationController"));
		}

		FString OutcomeStateForReport(EAutomationState State)
		{
			switch (State)
			{
			case EAutomationState::Success: return TEXT("passed");
			case EAutomationState::Fail: return TEXT("failed");
			case EAutomationState::Skipped: return TEXT("skipped");
			case EAutomationState::InProcess: return TEXT("running");
			case EAutomationState::NotRun:
			default: return TEXT("not_run");
			}
		}
	}

	FCortexAutomationEngineBackend::FCortexAutomationEngineBackend(TFunction<double()> InClock)
		: Clock(MoveTemp(InClock))
	{
		if (!Clock)
		{
			Clock = []() { return FPlatformTime::Seconds(); };
		}
		ModulesChangedHandle = FModuleManager::Get().OnModulesChanged().AddLambda(
			[this](FName, EModuleChangeReason)
			{
				bHasCachedListings = false;
				CachedListings.Reset();
			});
	}

	FCortexAutomationEngineBackend::~FCortexAutomationEngineBackend()
	{
		if (ModulesChangedHandle.IsValid())
		{
			FModuleManager::Get().OnModulesChanged().Remove(ModulesChangedHandle);
			ModulesChangedHandle.Reset();
		}
		if (State != EBackendState::Idle)
		{
			RemoveDelegates();
		}
	}

	bool FCortexAutomationEngineBackend::IsAvailable(FString& OutReason) const
	{
#if !WITH_AUTOMATION_TESTS
		OutReason = TEXT("Automation tests are not compiled into this editor build");
		return false;
#else
		if (!GIsEditor || IsRunningCommandlet())
		{
			OutReason = TEXT("Automation tests require the interactive Unreal Editor (commandlet context is unavailable)");
			return false;
		}
		if (!FModuleManager::Get().IsModuleLoaded(TEXT("AutomationController")))
		{
			OutReason = TEXT("AutomationController module is not loaded");
			return false;
		}
		if (!FModuleManager::Get().IsModuleLoaded(TEXT("AutomationWorker")))
		{
			OutReason = TEXT("AutomationWorker module is not loaded");
			return false;
		}
		if (GetControllerModule() == nullptr)
		{
			OutReason = TEXT("AutomationController module is unavailable");
			return false;
		}
		return true;
#endif
	}

	bool FCortexAutomationEngineBackend::IsBusy(FString& OutReason) const
	{
		if (State != EBackendState::Idle)
		{
			switch (State)
			{
			case EBackendState::Draining:
				OutReason = TEXT("Previous automation discovery or stop is still draining");
				break;
			case EBackendState::Stopping:
				OutReason = TEXT("Automation run is stopping");
				break;
			default:
				OutReason = TEXT("An automation run is already active in this editor");
				break;
			}
			return true;
		}
		if (GIsAutomationTesting)
		{
			OutReason = TEXT("Automation tests are already running in this editor");
			return true;
		}
		if (IAutomationControllerModule* Module = GetControllerModule())
		{
			const IAutomationControllerManagerPtr Existing = Module->GetAutomationController();
			if (Existing.IsValid() && Existing->GetTestState() == EAutomationControllerModuleState::Running)
			{
				OutReason = TEXT("Automation tests are already running in this editor");
				return true;
			}
		}
		return false;
	}

	bool FCortexAutomationEngineBackend::IsPieActive(FString& OutReason) const
	{
		if (GEditor != nullptr && GEditor->PlayWorld != nullptr)
		{
			OutReason = TEXT("PIE is active; stop PIE before running automation tests");
			return true;
		}
		return false;
	}

	bool FCortexAutomationEngineBackend::IsDraining() const
	{
		return State == EBackendState::Draining
			&& (bAwaitingRefreshDrain || bAwaitingStopDrain || bDrainCleanupPending);
	}

	TArray<FTestListing> FCortexAutomationEngineBackend::ListTests() const
	{
		TArray<FTestListing> Result;
#if WITH_AUTOMATION_TESTS
		// The outer commandline automation runner already had the worker enumerate tests. Calling
		// GetValidTestNames again makes engine test modules re-register their tags (MetaSound logs
		// thousands of warnings on a second enumeration). Under an active automation session read
		// the controller's populated report tree instead.
		if (GIsAutomationTesting)
		{
			IAutomationControllerModule* Module = GetControllerModule();
			if (Module != nullptr)
			{
				const IAutomationControllerManagerPtr Existing = Module->GetAutomationController();
				if (Existing.IsValid())
				{
					TArray<TSharedPtr<IAutomationReport>> Pending = Existing->GetFilteredReports();
					while (Pending.Num() > 0)
					{
						const TSharedPtr<IAutomationReport> Report = Pending.Pop(EAllowShrinking::No);
						if (!Report.IsValid())
						{
							continue;
						}
						if (Report->IsParent())
						{
							Pending.Append(Report->GetFilteredChildren());
							continue;
						}
						FTestListing Listing;
						Listing.FullName = Report->GetFullTestPath();
						Listing.DisplayName = Listing.FullName;
						Listing.TestName = Report->GetCommand();
						Listing.Flags = Report->GetTestFlags();
						Listing.SourceFile = Report->GetSourceFile();
						Listing.SourceLine = Report->GetSourceFileLine();
						Listing.Tags = Report->GetTagsArray();
						Result.Add(MoveTemp(Listing));
					}
				}
			}
			if (Result.Num() > 0)
			{
				return Result;
			}
		}

		// First enumeration populates the framework registry once (first enumeration of complex
		// test tags is warning-free); later listings reuse this backend's snapshot until a module
		// load/unload invalidates it.
		if (!bHasCachedListings)
		{
			FAutomationTestFramework& Framework = FAutomationTestFramework::Get();
			Framework.SetRequestedTestFilter(EAutomationTestFlags_FilterMask);
			Framework.LoadTestTagMappings();
			Framework.LoadTestModules();
			TArray<FAutomationTestInfo> Infos;
			Framework.GetValidTestNames(Infos);
			CachedListings.Reset();
			CachedListings.Reserve(Infos.Num());
			for (const FAutomationTestInfo& Info : Infos)
			{
				FTestListing Listing;
				Listing.FullName = Info.GetFullTestPath();
				Listing.DisplayName = Listing.FullName;
				Listing.TestName = Info.GetTestName();
				Listing.Flags = Info.GetTestFlags();
				Listing.SourceFile = Info.GetSourceFile();
				Listing.SourceLine = Info.GetSourceFileLine();
				Listing.Tags = Framework.GetTagsForAutomationTestAsArray(Listing.FullName);
				CachedListings.Add(MoveTemp(Listing));
			}
			bHasCachedListings = true;
		}
		Result = CachedListings;
#endif
		return Result;
	}

	TArray<FDirtyPackage> FCortexAutomationEngineBackend::CollectDirtyPackages() const
	{
		TArray<FDirtyPackage> Result;
		const TArray<FCortexDirtyPackageEntry> Entries = FCortexDirtyPackageOps::CollectDirtyPackages();
		Result.Reserve(Entries.Num());
		for (const FCortexDirtyPackageEntry& Entry : Entries)
		{
			FDirtyPackage Package;
			Package.PackageName = Entry.PackageName;
			Package.File = Entry.File;
			Result.Add(MoveTemp(Package));
		}
		return Result;
	}

	void FCortexAutomationEngineBackend::StartRun(const TArray<FString>& InSelectedPaths, double InTimeoutAtSeconds)
	{
		SelectedPaths = InSelectedPaths;
		TimeoutAt = InTimeoutAtSeconds;
		FailureReason.Reset();
		State = EBackendState::Discovering;
		bStopRequested = false;
		StopRequestedFrame = 0;
		bAwaitingRefreshDrain = false;
		bAwaitingStopDrain = false;
		bDrainCleanupPending = false;

		IAutomationControllerModule* Module = GetControllerModule();
		Controller = Module != nullptr ? IAutomationControllerManagerPtr(Module->GetAutomationController()) : nullptr;
		PreviousEnabledNames.Reset();
		if (!Controller.IsValid())
		{
			State = EBackendState::Failed;
			FailureReason = TEXT("AutomationController is unavailable");
			return;
		}

		Controller->GetEnabledTestNames(PreviousEnabledNames);

		TestsRefreshedHandle = Controller->OnTestsRefreshed().AddRaw(this, &FCortexAutomationEngineBackend::HandleTestsRefreshed);
		TestsCompleteHandle = Controller->OnTestsComplete().AddRaw(this, &FCortexAutomationEngineBackend::HandleTestsComplete);
		bDiscoveryRefreshPending = true;

		Controller->RequestAvailableWorkers(FApp::GetSessionId());
		Controller->SetRequestedTestFlags(EAutomationTestFlags_FilterMask);
	}

	void FCortexAutomationEngineBackend::HandleTestsRefreshed()
	{
		if (!Controller.IsValid())
		{
			return;
		}
		bDiscoveryRefreshPending = false;

		if (State == EBackendState::Draining && bAwaitingRefreshDrain)
		{
			bAwaitingRefreshDrain = false;
			bDrainCleanupPending = true;
			return;
		}
		if (State != EBackendState::Discovering)
		{
			return;
		}
		if (Clock() >= TimeoutAt)
		{
			Fail(TEXT("Automation test discovery completed after the job deadline"));
			return;
		}
		if (!VerifyLocalWorker())
		{
			return;
		}

		TSharedPtr<AutomationFilterCollection> EmptyFilter = MakeShared<AutomationFilterCollection>();
		Controller->SetFilter(EmptyFilter);
		Controller->SetVisibleTestsEnabled(true);
		Controller->SetEnabledTests(SelectedPaths);

		TArray<FString> EnabledNames;
		Controller->GetEnabledTestNames(EnabledNames);
		TSet<FString> EnabledSet(EnabledNames);
		TSet<FString> SelectedSet(SelectedPaths);
		if (EnabledSet.Num() == 0 || EnabledSet.Num() != SelectedSet.Num() || !EnabledSet.Includes(SelectedSet))
		{
			Fail(FString::Printf(
				TEXT("Selected automation tests are no longer available (selected %d, enabled %d)"),
				SelectedSet.Num(), EnabledSet.Num()));
			return;
		}

		Controller->SetNumPasses(1);
		Controller->RunTests(true);
		if (Controller->GetTestState() != EAutomationControllerModuleState::Running)
		{
			Fail(TEXT("Automation controller did not enter Running state"));
			return;
		}
		State = EBackendState::Running;
	}

	void FCortexAutomationEngineBackend::HandleTestsComplete()
	{
		if (State == EBackendState::Running)
		{
			State = EBackendState::Completed;
		}
	}

	bool FCortexAutomationEngineBackend::VerifyLocalWorker()
	{
		if (!Controller.IsValid())
		{
			return Fail(TEXT("AutomationController is unavailable"));
		}
		const bool bSingleLocalWorker =
			Controller->GetNumDeviceClusters() == 1
			&& Controller->GetNumDevicesInCluster(0) == 1
			&& Controller->GetGameInstanceId(0, 0) == FApp::GetInstanceId();
		if (!bSingleLocalWorker)
		{
			return Fail(TEXT("Automation worker identity does not match this editor instance"));
		}
		return true;
	}

	bool FCortexAutomationEngineBackend::Fail(const FString& Reason)
	{
		State = EBackendState::Failed;
		FailureReason = Reason;
		return false;
	}

	EBackendState FCortexAutomationEngineBackend::PollState()
	{
		if (State == EBackendState::Idle || State == EBackendState::Draining || State == EBackendState::Stopping)
		{
			return State;
		}
		if (!Controller.IsValid())
		{
			if (State == EBackendState::Running || State == EBackendState::Discovering)
			{
				Fail(TEXT("AutomationController became unavailable"));
			}
			return State;
		}
		if (State == EBackendState::Running)
		{
			const EAutomationControllerModuleState::Type ControllerState = Controller->GetTestState();
			if (ControllerState == EAutomationControllerModuleState::Disabled)
			{
				Fail(TEXT("Automation worker is unavailable"));
			}
			else if (ControllerState == EAutomationControllerModuleState::Ready)
			{
				// Normal completion sets Completed from OnTestsComplete synchronously; Ready here
				// means the run ended without completing the owned run (for example an external stop).
				Fail(TEXT("Automation run ended before completion"));
			}
		}
		return State;
	}

	FString FCortexAutomationEngineBackend::GetFailureReason() const
	{
		return FailureReason;
	}

	bool FCortexAutomationEngineBackend::IsStopConfirmed() const
	{
		if (!bStopRequested)
		{
			return false;
		}
		if (GFrameCounter <= StopRequestedFrame)
		{
			return false;
		}
		if (GIsAutomationTesting)
		{
			return false;
		}
		if (Controller.IsValid() && Controller->GetTestState() == EAutomationControllerModuleState::Running)
		{
			return false;
		}
		return true;
	}

	TArray<FTestOutcome> FCortexAutomationEngineBackend::CollectOutcomes(const TArray<FString>& InSelectedPaths)
	{
		TArray<FTestOutcome> Result;
		Result.Reserve(InSelectedPaths.Num());

		TMap<FString, TSharedPtr<IAutomationReport>> ReportByPath;
#if WITH_AUTOMATION_TESTS
		if (Controller.IsValid() && Controller->GetNumDeviceClusters() > 0 && State != EBackendState::Discovering)
		{
			const TArray<TSharedPtr<IAutomationReport>> Reports = Controller->GetEnabledReports();
			for (const TSharedPtr<IAutomationReport>& Report : Reports)
			{
				if (Report.IsValid())
				{
					ReportByPath.Add(Report->GetFullTestPath(), Report);
				}
			}
		}
#endif

		for (const FString& FullName : InSelectedPaths)
		{
			FTestOutcome Outcome;
			Outcome.FullName = FullName;
			const TSharedPtr<IAutomationReport>* Found = ReportByPath.Find(FullName);
			if (Found != nullptr && Found->IsValid())
			{
				const TSharedPtr<IAutomationReport>& Report = *Found;
				Outcome.State = OutcomeStateForReport(Report->GetState(0, 0));
				const FAutomationTestResults& Results = Report->GetResults(0, 0);
				Outcome.DurationSeconds = static_cast<double>(Results.Duration);
				for (const FAutomationExecutionEntry& Entry : Results.GetEntries())
				{
					switch (Entry.Event.Type)
					{
					case EAutomationEventType::Error:
						Outcome.Errors.Add(Entry.Event.Message);
						break;
					case EAutomationEventType::Warning:
						Outcome.Warnings.Add(Entry.Event.Message);
						break;
					default:
						break;
					}
				}
			}
			Result.Add(MoveTemp(Outcome));
		}
		return Result;
	}

	void FCortexAutomationEngineBackend::RequestStop()
	{
		bStopRequested = true;
		StopRequestedFrame = GFrameCounter;
		if (Controller.IsValid() && Controller->GetTestState() == EAutomationControllerModuleState::Running)
		{
			Controller->StopTests();
		}
		if (State == EBackendState::Discovering || State == EBackendState::Running)
		{
			State = EBackendState::Stopping;
		}
	}

	void FCortexAutomationEngineBackend::RestoreFilterSelection()
	{
		if (!Controller.IsValid())
		{
			return;
		}
		TSharedPtr<AutomationFilterCollection> EmptyFilter = MakeShared<AutomationFilterCollection>();
		Controller->SetFilter(EmptyFilter);
		Controller->SetVisibleTestsEnabled(false);
		Controller->SetEnabledTests(PreviousEnabledNames);
	}

	void FCortexAutomationEngineBackend::RemoveDelegates()
	{
		if (Controller.IsValid())
		{
			if (TestsRefreshedHandle.IsValid())
			{
				Controller->OnTestsRefreshed().Remove(TestsRefreshedHandle);
			}
			if (TestsCompleteHandle.IsValid())
			{
				Controller->OnTestsComplete().Remove(TestsCompleteHandle);
			}
		}
		TestsRefreshedHandle.Reset();
		TestsCompleteHandle.Reset();
	}

	void FCortexAutomationEngineBackend::CleanupFull()
	{
		RemoveDelegates();
		if (Controller.IsValid() && State != EBackendState::Running)
		{
			RestoreFilterSelection();
		}
		Controller.Reset();
		SelectedPaths.Reset();
		PreviousEnabledNames.Reset();
		bStopRequested = false;
		StopRequestedFrame = 0;
		bDiscoveryRefreshPending = false;
		bAwaitingRefreshDrain = false;
		bAwaitingStopDrain = false;
		bDrainCleanupPending = false;
		FailureReason.Reset();
		State = EBackendState::Idle;
	}

	void FCortexAutomationEngineBackend::Reset()
	{
		if (State == EBackendState::Draining)
		{
			return;
		}
		if (State == EBackendState::Idle)
		{
			return;
		}

		if (State == EBackendState::Running)
		{
			RequestStop();
		}

		const bool bAwaitRefresh = bDiscoveryRefreshPending;
		const bool bAwaitStop = bStopRequested && !IsStopConfirmed();
		if (bAwaitRefresh || bAwaitStop)
		{
			if (TestsCompleteHandle.IsValid() && Controller.IsValid())
			{
				Controller->OnTestsComplete().Remove(TestsCompleteHandle);
				TestsCompleteHandle.Reset();
			}
			if (!bAwaitRefresh && TestsRefreshedHandle.IsValid() && Controller.IsValid())
			{
				Controller->OnTestsRefreshed().Remove(TestsRefreshedHandle);
				TestsRefreshedHandle.Reset();
			}
			bAwaitingRefreshDrain = bAwaitRefresh;
			bAwaitingStopDrain = bAwaitStop;
			bDrainCleanupPending = false;
			DrainDeadline = Clock() + 30.0;
			State = EBackendState::Draining;
			return;
		}

		CleanupFull();
	}

	void FCortexAutomationEngineBackend::TickDrain(double NowSeconds)
	{
		if (State != EBackendState::Draining)
		{
			return;
		}
		if (bDrainCleanupPending)
		{
			bDrainCleanupPending = false;
			CleanupFull();
			return;
		}
		if (bAwaitingStopDrain && IsStopConfirmed())
		{
			bAwaitingStopDrain = false;
			CleanupFull();
			return;
		}
		if (NowSeconds >= DrainDeadline)
		{
			bAwaitingRefreshDrain = false;
			bAwaitingStopDrain = false;
			bDrainCleanupPending = false;
			CleanupFull();
		}
	}
}
