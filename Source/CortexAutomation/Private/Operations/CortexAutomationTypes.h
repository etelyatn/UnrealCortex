#pragma once

#include "CoreMinimal.h"
#include "Misc/AutomationTest.h"

namespace CortexAutomation
{
	struct FTestListing
	{
		FString FullName;
		FString DisplayName;
		FString TestName;
		EAutomationTestFlags Flags = EAutomationTestFlags::None;
		FString SourceFile;
		int32 SourceLine = 0;
		TArray<FString> Tags;
	};

	struct FDirtyPackage
	{
		FString PackageName;
		FString File;
	};

	struct FTestOutcome
	{
		FString FullName;
		FString State = TEXT("not_run");
		double DurationSeconds = 0.0;
		TArray<FString> Errors;
		TArray<FString> Warnings;
	};

	enum class EBackendState : uint8
	{
		Idle,
		Discovering,
		Running,
		Stopping,
		Completed,
		Failed,
		Draining,
	};

	inline const TCHAR* BackendStateToString(EBackendState State)
	{
		switch (State)
		{
		case EBackendState::Idle: return TEXT("idle");
		case EBackendState::Discovering: return TEXT("discovering");
		case EBackendState::Running: return TEXT("running");
		case EBackendState::Stopping: return TEXT("stopping");
		case EBackendState::Completed: return TEXT("completed");
		case EBackendState::Failed: return TEXT("failed");
		case EBackendState::Draining: return TEXT("draining");
		default: return TEXT("unknown");
		}
	}
}
