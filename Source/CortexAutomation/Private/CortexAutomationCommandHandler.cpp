#include "CortexAutomationCommandHandler.h"

#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Operations/CortexAutomationBackend.h"
#include "Operations/CortexAutomationJobManager.h"

FCortexAutomationCommandHandler::FCortexAutomationCommandHandler()
	: FCortexAutomationCommandHandler(nullptr, nullptr)
{
}

FCortexAutomationCommandHandler::FCortexAutomationCommandHandler(
	TSharedPtr<CortexAutomation::ICortexAutomationBackend> InBackend,
	TFunction<double()> InClock)
{
	if (!InBackend.IsValid())
	{
		InBackend = MakeShared<CortexAutomation::FCortexAutomationEngineBackend>(InClock);
	}
	JobManager = MakeShared<CortexAutomation::FCortexAutomationJobManager>(MoveTemp(InBackend), MoveTemp(InClock));
}

FCortexAutomationCommandHandler::~FCortexAutomationCommandHandler()
{
	Shutdown();
}

void FCortexAutomationCommandHandler::Shutdown()
{
	if (JobManager.IsValid())
	{
		JobManager->Shutdown();
		JobManager.Reset();
	}
}

FCortexCommandResult FCortexAutomationCommandHandler::Execute(
	const FString& Command,
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	if (!JobManager.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("CortexAutomation has been shut down"));
	}
	if (Command == TEXT("list_tests"))
	{
		return JobManager->ListTests(Params);
	}
	if (Command == TEXT("run_tests"))
	{
		return JobManager->RunTests(Params);
	}
	if (Command == TEXT("get_run"))
	{
		return JobManager->GetRun(Params);
	}
	if (Command == TEXT("cancel_run"))
	{
		return JobManager->CancelRun(Params, MoveTemp(DeferredCallback));
	}
	if (Command == TEXT("list_reports"))
	{
		return JobManager->ListReports(Params);
	}
	return FCortexCommandRouter::Error(
		CortexErrorCodes::UnknownCommand,
		FString::Printf(TEXT("Unknown automation command: %s"), *Command));
}

TArray<FCortexCommandInfo> FCortexAutomationCommandHandler::GetSupportedCommands() const
{
	TArray<FCortexCommandInfo> Commands;

	Commands.Add(
		FCortexCommandInfo{
			TEXT("list_tests"),
			TEXT("List discoverable automation tests with prefix/contains filtering and a native limit/cursor page. Read-only.")
		}
			.Optional(TEXT("prefix"), TEXT("string"), TEXT("Case-insensitive full_name prefix filter"))
			.Optional(TEXT("contains"), TEXT("string"), TEXT("Case-insensitive full_name substring filter"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Page size 1..200; default 50"))
			.Optional(TEXT("cursor"), TEXT("string"), TEXT("Opaque next_cursor returned by a previous page"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("run_tests"),
			TEXT("Validate filters, start the engine automation controller for the matched tests, and return a job_id immediately. Filters are required; one-shot (not batchable).")
		}
			.Required(TEXT("filters"), TEXT("array"), TEXT("Engine filter expressions (+, StartsWith:, ^, $, Group:); 1..32 non-empty strings"))
			.Optional(TEXT("exclude"), TEXT("array"), TEXT("Engine filter expressions removing tests after filters match"))
			.Optional(TEXT("timeout_seconds"), TEXT("number"), TEXT("Whole-job timeout in seconds > 0 and <= 3600; default 300"))
			.Optional(TEXT("job_id"), TEXT("string"), TEXT("Caller-chosen job id [A-Za-z0-9._-], 1..128 chars; duplicates return JOB_ALREADY_EXISTS"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("get_run"),
			TEXT("Read an automation job: compact status/counts plus a page of tests or dirty_packages. Unknown jobs return JOB_NOT_FOUND.")
		}
			.Required(TEXT("job_id"), TEXT("string"), TEXT("Job id returned by run_tests"))
			.Optional(TEXT("field"), TEXT("string"), TEXT("tests (default) or dirty_packages"))
			.Optional(TEXT("limit"), TEXT("number"), TEXT("Page size 1..200; default 50"))
			.Optional(TEXT("cursor"), TEXT("string"), TEXT("Opaque next_cursor for the same field"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("cancel_run"),
			TEXT("Stop the active automation run, wait for worker teardown, and report partial counts. Terminal jobs return their summary. Direct TCP route only.")
		}
			.Required(TEXT("job_id"), TEXT("string"), TEXT("Job id to cancel"))
			.StrictParams()
	);

	Commands.Add(
		FCortexCommandInfo{
			TEXT("list_reports"),
			TEXT("List retained automation run summaries in this editor session, newest first. Read-only.")
		}
			.StrictParams()
	);

	return Commands;
}
