// editor perf captures (issue 448): declarations/refusals, pure GPU-stat decoder and CSV footer parser,
// deferred frame timing / GPU / CSV captures with timeout cleanup, synchronous memory report, and
// trace start/stop ownership.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "CortexCommandRouter.h"
#include "CortexEditorCommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Operations/CortexEditorPerfOps.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "ProfilingDebugging/TraceAuxiliary.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	constexpr double PerfLatentWaitSeconds = 20.0;

	struct FPerfProbe
	{
		int32 CallbackCount = 0;
		TOptional<FCortexCommandResult> Result;
		double StartSeconds = 0.0;
		double WaitSeconds = PerfLatentWaitSeconds;

		bool WaitExpired() const
		{
			return (FPlatformTime::Seconds() - StartSeconds) > WaitSeconds;
		}
	};

	TSharedPtr<FJsonObject> MakePerfParams()
	{
		return MakeShared<FJsonObject>();
	}

	FCortexCommandResult StartPerfCommand(
		FCortexEditorCommandHandler& Handler,
		const TCHAR* Command,
		const TSharedPtr<FJsonObject>& Params,
		const TSharedRef<FPerfProbe>& Probe)
	{
		Probe->StartSeconds = FPlatformTime::Seconds();
		return Handler.Execute(Command, Params, [Probe](FCortexCommandResult Result)
		{
			++Probe->CallbackCount;
			Probe->Result = MoveTemp(Result);
		});
	}

	FString PerfTestSuffix()
	{
		return FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(12);
	}

	FString PerfTestRelativePath(const FString& FileName)
	{
		return FString::Printf(TEXT("Saved/CortexTests/Perf/%s"), *FileName);
	}

	FString PerfTestFullPath(const FString& RelativePath)
	{
		FString Full = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), RelativePath));
		FPaths::NormalizeFilename(Full);
		FPaths::CollapseRelativeDirectories(Full);
		FPaths::RemoveDuplicateSlashes(Full);
		return Full;
	}

	void PerfDeleteIfExists(const FString& Path)
	{
		if (!Path.IsEmpty() && IFileManager::Get().FileExists(*Path))
		{
			IFileManager::Get().Delete(*Path, false, true, true);
		}
	}

	bool PerfLoadJsonObject(const FString& Path, TSharedPtr<FJsonObject>& OutObject)
	{
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Path))
		{
			return false;
		}
		const TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(Text);
		return FJsonSerializer::Deserialize(Reader, OutObject) && OutObject.IsValid();
	}

	const FCortexParamInfo* FindPerfParam(const FCortexCommandInfo& Command, const FString& Name)
	{
		return Command.Params.FindByPredicate([&Name](const FCortexParamInfo& Param)
		{
			return Param.Name == Name;
		});
	}

	void CollectPerfCommandInfo(
		const FCortexEditorCommandHandler& Handler,
		TMap<FString, FCortexCommandInfo>& OutCommands)
	{
		for (const FCortexCommandInfo& Command : Handler.GetSupportedCommands())
		{
			OutCommands.Add(Command.Name, Command);
		}
	}

	TArray<TSharedPtr<FJsonValue>> PerfStringArray(const TArray<FString>& Values)
	{
		TArray<TSharedPtr<FJsonValue>> Result;
		Result.Reserve(Values.Num());
		for (const FString& Value : Values)
		{
			Result.Add(MakeShared<FJsonValueString>(Value));
		}
		return Result;
	}

	FString PerfSnapshotActiveTraceChannels()
	{
		TStringBuilder<256> Builder;
		FTraceAuxiliary::GetActiveChannelsString(Builder);
		FString Channels = Builder.ToString();
		while (Channels.EndsWith(TEXT(",")))
		{
			Channels.LeftChopInline(1);
		}
		return Channels;
	}

	bool PerfCsvProfilerIsIdle()
	{
#if CSV_PROFILER
		FCsvProfiler* Profiler = FCsvProfiler::Get();
		return Profiler != nullptr && !FCsvProfiler::IsCapturing() && !Profiler->IsWritingFile();
#else
		return true;
#endif
	}

	int32 PerfGetCsvCompressionMode()
	{
		IConsoleVariable* CompressionMode = IConsoleManager::Get().FindConsoleVariable(TEXT("csv.CompressionMode"));
		return CompressionMode != nullptr ? CompressionMode->GetInt() : -999;
	}

	void PerfSetCsvCompressionMode(const int32 Value)
	{
		if (IConsoleVariable* CompressionMode = IConsoleManager::Get().FindConsoleVariable(TEXT("csv.CompressionMode")))
		{
			CompressionMode->Set(Value, ECVF_SetByConsole);
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPerfDeclarationsTest,
	"Cortex.Editor.Perf.Declarations",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorPerfDeclarationsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexEditorCommandHandler Handler;
	TMap<FString, FCortexCommandInfo> Commands;
	CollectPerfCommandInfo(Handler, Commands);

	struct FExpectedPerfCommand
	{
		FString Name;
		TArray<FString> Params;
	};
	const TArray<FExpectedPerfCommand> Expected =
	{
		{ TEXT("get_frame_timing"), { TEXT("frames"), TEXT("source"), TEXT("timeout_seconds") } },
		{ TEXT("capture_gpu"), { TEXT("frames"), TEXT("passes"), TEXT("top_n"), TEXT("output_path"), TEXT("timeout_seconds") } },
		{ TEXT("csv_profile"), { TEXT("seconds"), TEXT("categories"), TEXT("output_path"), TEXT("timeout_seconds") } },
		{ TEXT("memory"), { TEXT("detail"), TEXT("top_n"), TEXT("output_path") } },
		{ TEXT("trace_start"), { TEXT("channels"), TEXT("output_path") } },
		{ TEXT("trace_stop"), { TEXT("trace_id"), TEXT("timeout_seconds") } },
	};
	for (const FExpectedPerfCommand& Entry : Expected)
	{
		const FCortexCommandInfo* Info = Commands.Find(Entry.Name);
		if (!TestTrue(FString::Printf(TEXT("%s is declared"), *Entry.Name), Info != nullptr))
		{
			continue;
		}
		TArray<FString> ActualParams;
		for (const FCortexParamInfo& Param : Info->Params)
		{
			ActualParams.Add(Param.Name);
		}
		for (const FString& ParamName : Entry.Params)
		{
			TestTrue(
				FString::Printf(TEXT("%s declares %s"), *Entry.Name, *ParamName),
				ActualParams.Contains(ParamName));
		}
		TestEqual(FString::Printf(TEXT("%s param count"), *Entry.Name), ActualParams.Num(), Entry.Params.Num());
	}

	const FCortexCommandInfo* TraceStopInfo = Commands.Find(TEXT("trace_stop"));
	if (TraceStopInfo != nullptr)
	{
		const FCortexParamInfo* TraceId = FindPerfParam(*TraceStopInfo, TEXT("trace_id"));
		if (TestTrue(TEXT("trace_stop declares trace_id"), TraceId != nullptr))
		{
			TestTrue(TEXT("trace_id is required"), TraceId->bRequired);
		}
	}

	int32 CallbackCount = 0;
	const auto ExpectInvalidField = [this, &Handler, &CallbackCount](const TCHAR* Label, const TCHAR* Command, const TSharedPtr<FJsonObject>& Params)
	{
		const FCortexCommandResult Result = Handler.Execute(
			Command, Params, [&CallbackCount](FCortexCommandResult) { ++CallbackCount; });
		TestFalse(FString::Printf(TEXT("%s is refused"), Label), Result.bSuccess);
		TestFalse(FString::Printf(TEXT("%s is not deferred"), Label), Result.bIsDeferred);
		TestEqual(FString::Printf(TEXT("%s code"), Label), Result.ErrorCode, CortexErrorCodes::InvalidField);
	};
	const auto WithNumber = [](const TCHAR* Field, double Value)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetNumberField(Field, Value);
		return Params;
	};
	const auto WithString = [](const TCHAR* Field, const TCHAR* Value)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(Field, Value);
		return Params;
	};

	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetNumberField(TEXT("frames"), 0);
		ExpectInvalidField(TEXT("get_frame_timing frames 0"), TEXT("get_frame_timing"), Params);
	}
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetNumberField(TEXT("frames"), 601);
		ExpectInvalidField(TEXT("get_frame_timing frames 601"), TEXT("get_frame_timing"), Params);
	}
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetNumberField(TEXT("frames"), 2.5);
		ExpectInvalidField(TEXT("get_frame_timing fractional frames"), TEXT("get_frame_timing"), Params);
	}
	ExpectInvalidField(TEXT("get_frame_timing invalid source"), TEXT("get_frame_timing"), WithString(TEXT("source"), TEXT("panel")));
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetNumberField(TEXT("timeout_seconds"), 301);
		ExpectInvalidField(TEXT("get_frame_timing timeout 301"), TEXT("get_frame_timing"), Params);
	}
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetNumberField(TEXT("passes"), 1);
		ExpectInvalidField(TEXT("capture_gpu passes number"), TEXT("capture_gpu"), Params);
	}
	ExpectInvalidField(TEXT("capture_gpu passes bogus"), TEXT("capture_gpu"), WithString(TEXT("passes"), TEXT("everything")));
	ExpectInvalidField(TEXT("capture_gpu top_n 0"), TEXT("capture_gpu"), WithNumber(TEXT("top_n"), 0.0));
	ExpectInvalidField(TEXT("capture_gpu top_n 201"), TEXT("capture_gpu"), WithNumber(TEXT("top_n"), 201.0));
	ExpectInvalidField(TEXT("csv_profile seconds 0.1"), TEXT("csv_profile"), WithNumber(TEXT("seconds"), 0.1));
	ExpectInvalidField(TEXT("csv_profile seconds 121"), TEXT("csv_profile"), WithNumber(TEXT("seconds"), 121.0));
	ExpectInvalidField(TEXT("csv_profile categories string"), TEXT("csv_profile"), WithString(TEXT("categories"), TEXT("CsvProfiler")));
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetArrayField(TEXT("categories"), PerfStringArray({ TEXT("NoSuchCsvCategory_Issue448") }));
		const FCortexCommandResult Result = Handler.Execute(TEXT("csv_profile"), Params, [&CallbackCount](FCortexCommandResult) { ++CallbackCount; });
		TestFalse(TEXT("csv_profile unknown category refused"), Result.bSuccess);
		TestTrue(
			TEXT("csv_profile unknown category is INVALID_FIELD or NOT_AVAILABLE"),
			Result.ErrorCode == CortexErrorCodes::InvalidField || Result.ErrorCode == CortexErrorCodes::NotAvailable);
	}
	ExpectInvalidField(TEXT("memory detail bogus"), TEXT("memory"), WithString(TEXT("detail"), TEXT("everything")));
	ExpectInvalidField(TEXT("memory top_n 0"), TEXT("memory"), WithNumber(TEXT("top_n"), 0.0));
	ExpectInvalidField(TEXT("memory top_n 101"), TEXT("memory"), WithNumber(TEXT("top_n"), 101.0));
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetNumberField(TEXT("output_path"), 42);
		ExpectInvalidField(TEXT("memory output_path number"), TEXT("memory"), Params);
	}
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetStringField(TEXT("output_path"), TEXT("../../outside-issue448.json"));
		const FCortexCommandResult Result = Handler.Execute(TEXT("memory"), Params);
		TestFalse(TEXT("memory traversal output_path refused"), Result.bSuccess);
		TestEqual(TEXT("memory traversal output_path code"), Result.ErrorCode, CortexErrorCodes::InvalidFilePath);
	}
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetArrayField(TEXT("categories"), TArray<TSharedPtr<FJsonValue>>());
		ExpectInvalidField(TEXT("csv_profile categories empty"), TEXT("csv_profile"), Params);
	}
	ExpectInvalidField(TEXT("trace_start channels string"), TEXT("trace_start"), WithString(TEXT("channels"), TEXT("cpu")));
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetArrayField(TEXT("channels"), TArray<TSharedPtr<FJsonValue>>());
		ExpectInvalidField(TEXT("trace_start channels empty"), TEXT("trace_start"), Params);
	}
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetArrayField(TEXT("channels"), PerfStringArray({ TEXT("bad channel") }));
		ExpectInvalidField(TEXT("trace_start channel token invalid"), TEXT("trace_start"), Params);
	}
	ExpectInvalidField(TEXT("trace_stop trace_id missing"), TEXT("trace_stop"), MakePerfParams());
	ExpectInvalidField(TEXT("trace_stop trace_id number"), TEXT("trace_stop"), WithNumber(TEXT("trace_id"), 1.0));

	// Deferred commands refuse a missing deferred callback before doing work.
	{
		const FCortexCommandResult Frame = Handler.Execute(TEXT("get_frame_timing"), MakePerfParams());
		TestEqual(TEXT("get_frame_timing without callback"), Frame.ErrorCode, CortexErrorCodes::InvalidOperation);
		TestFalse(TEXT("get_frame_timing starts nothing"), FCortexEditorPerfOps::IsFrameTimingActive());
		const FCortexCommandResult Gpu = Handler.Execute(TEXT("capture_gpu"), MakePerfParams());
		TestEqual(TEXT("capture_gpu without callback"), Gpu.ErrorCode, CortexErrorCodes::InvalidOperation);
		TestFalse(TEXT("capture_gpu starts nothing"), FCortexEditorPerfOps::IsGpuCaptureActive());
		const FCortexCommandResult Csv = Handler.Execute(TEXT("csv_profile"), MakePerfParams());
		TestEqual(TEXT("csv_profile without callback"), Csv.ErrorCode, CortexErrorCodes::InvalidOperation);
		TestFalse(TEXT("csv_profile starts nothing"), FCortexEditorPerfOps::IsCsvCaptureActive());
		const FCortexCommandResult Stop = Handler.Execute(TEXT("trace_stop"), WithString(TEXT("trace_id"), TEXT("missing")));
		TestEqual(TEXT("trace_stop without callback"), Stop.ErrorCode, CortexErrorCodes::InvalidOperation);
	}
	TestEqual(TEXT("declaration refusals invoked no callback"), CallbackCount, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPerfPureHelpersTest,
	"Cortex.Editor.Perf.PureHelpers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorPerfPureHelpersTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	// GPU stat identity decoding: FName number is the type; description is the pass; group is the queue.
	{
		const FName Group(TEXT("STATGROUP_GPU0_Graphics0"));
		FCortexGpuPassRecord Busy;
		TestTrue(TEXT("busy decodes"), FCortexEditorPerfOps::DecodeGpuStatRecord(
			FName(TEXT("STAT_GPU0_Graphics0_BasePass"), 0), Group, TEXT("BasePass"), Busy));
		TestEqual(TEXT("busy type"), Busy.Type, 0);
		TestEqual(TEXT("busy name"), Busy.Name, FString(TEXT("BasePass")));
		TestEqual(TEXT("busy queue"), Busy.Queue, FString(TEXT("GPU0_Graphics0")));

		FCortexGpuPassRecord Wait;
		TestTrue(TEXT("wait decodes"), FCortexEditorPerfOps::DecodeGpuStatRecord(
			FName(TEXT("STAT_GPU0_Graphics0_BasePass"), 1), Group, TEXT("BasePass"), Wait));
		TestEqual(TEXT("wait type"), Wait.Type, 1);

		FCortexGpuPassRecord Idle;
		TestTrue(TEXT("idle decodes"), FCortexEditorPerfOps::DecodeGpuStatRecord(
			FName(TEXT("STAT_GPU0_Graphics0_BasePass"), 2), Group, TEXT("BasePass"), Idle));
		TestEqual(TEXT("idle type"), Idle.Type, 2);

		FCortexGpuPassRecord Total;
		TestTrue(TEXT("queue total decodes"), FCortexEditorPerfOps::DecodeGpuStatRecord(
			FName(TEXT("STAT_GPU0_Graphics0_Unaccounted"), 0), Group, TEXT("Queue Total"), Total));
		TestEqual(TEXT("queue total name"), Total.Name, FString(TEXT("Queue Total")));
		TestEqual(TEXT("queue total queue"), Total.Queue, FString(TEXT("GPU0_Graphics0")));

		// Empty description falls back to the short stat name with the GPU prefix removed.
		FCortexGpuPassRecord Fallback;
		TestTrue(TEXT("fallback name decodes"), FCortexEditorPerfOps::DecodeGpuStatRecord(
			FName(TEXT("STAT_GPU0_Graphics0_ShadowDepths"), 0), Group, FString(), Fallback));
		TestEqual(TEXT("fallback strips STAT_ and queue prefix"), Fallback.Name, FString(TEXT("ShadowDepths")));

		TestFalse(TEXT("empty group is not a GPU record"), FCortexEditorPerfOps::DecodeGpuStatRecord(
			FName(TEXT("STAT_NonGpu"), 0), FName(), TEXT("NotGpu"), Fallback));
	}

	// Aggregation: Queue Total counts the queue, nested/wait/idle records are not passes, frames average.
	{
		TArray<FCortexGpuPassRecord> Records;
		Records.Add({ TEXT("Queue Total"), TEXT("GPU0_Graphics0"), 0, 10.0 });
		Records.Add({ TEXT("Queue Total"), TEXT("GPU0_Graphics0"), 0, 12.0 });
		Records.Add({ TEXT("BasePass"), TEXT("GPU0_Graphics0"), 0, 4.0 });
		Records.Add({ TEXT("BasePass"), TEXT("GPU0_Graphics0"), 0, 6.0 });
		Records.Add({ TEXT("BasePass"), TEXT("GPU0_Graphics0"), 1, 99.0 });
		Records.Add({ TEXT("BasePass"), TEXT("GPU0_Graphics0"), 2, 50.0 });
		Records.Add({ TEXT("ShadowDepths"), TEXT("GPU0_Graphics0"), 0, 2.0 });
		Records.Add({ TEXT("ShadowDepths"), TEXT("GPU0_Graphics0"), 0, 2.0 });
		const FCortexGpuPassAggregate Aggregate = FCortexEditorPerfOps::AggregateGpuPassRecords(Records, 2);
		TestEqual(TEXT("aggregate frames"), Aggregate.FrameCount, 2);
		TestEqual(TEXT("aggregate queue count"), Aggregate.QueueCount, 1);
		if (TestEqual(TEXT("two pass entries"), Aggregate.AllPasses.Num(), 2))
		{
			TestEqual(TEXT("top pass name"), Aggregate.AllPasses[0].Name, FString(TEXT("BasePass")));
			TestEqual(TEXT("top pass average"), Aggregate.AllPasses[0].AverageMs, 5.0);
			TestEqual(TEXT("top pass max"), Aggregate.AllPasses[0].MaxMs, 6.0);
			TestEqual(TEXT("second pass name"), Aggregate.AllPasses[1].Name, FString(TEXT("ShadowDepths")));
			TestEqual(TEXT("second pass average"), Aggregate.AllPasses[1].AverageMs, 2.0);
		}
	}

	// Total-only frames yield no passes (NOT_AVAILABLE at the command layer), not a synthesized total.
	{
		TArray<FCortexGpuPassRecord> TotalOnly;
		TotalOnly.Add({ TEXT("Queue Total"), TEXT("GPU0_Graphics0"), 0, 8.0 });
		const FCortexGpuPassAggregate Aggregate = FCortexEditorPerfOps::AggregateGpuPassRecords(TotalOnly, 1);
		TestEqual(TEXT("total-only has no passes"), Aggregate.AllPasses.Num(), 0);
		TestEqual(TEXT("total-only still counts queue"), Aggregate.QueueCount, 1);
	}

	// CSV parsing: footer header is authoritative (late columns), short rows leave missing trailing values,
	// metadata lines are skipped, max columns caps and flags truncation.
	{
		const FString Csv =
			TEXT("EVENTS,CsvProfiler/FrameTime,EarlyColumn\n")
			TEXT(",10.0,1\n")
			TEXT(",20.0,\n")
			TEXT(",30.0,3\n")
			TEXT("EVENTS,CsvProfiler/FrameTime,EarlyColumn,LateColumn\n")
			TEXT("[HasHeaderRowAtEnd],1\n")
			TEXT("[Commandline],-x\n");
		const FCortexCsvProfileSummary Summary = FCortexEditorPerfOps::ParseCsvProfileText(Csv, 64);
		TestTrue(TEXT("csv header found"), Summary.bHasHeader);
		TestEqual(TEXT("csv row count"), Summary.RowCount, 3);
		TestEqual(TEXT("csv column count from footer"), Summary.ColumnCount, 3);
		TestFalse(TEXT("csv not truncated"), Summary.bTruncated);
		if (TestEqual(TEXT("csv parsed columns"), Summary.Columns.Num(), 3))
		{
			TestEqual(TEXT("first column name"), Summary.Columns[0].Name, FString(TEXT("CsvProfiler/FrameTime")));
			TestTrue(TEXT("first column has values"), Summary.Columns[0].bHasValues);
			TestEqual(TEXT("first column avg"), Summary.Columns[0].Average, 20.0);
			TestEqual(TEXT("first column max"), Summary.Columns[0].Max, 30.0);
			TestEqual(TEXT("first column p95"), Summary.Columns[0].P95, 30.0);
			TestTrue(TEXT("second column has values"), Summary.Columns[1].bHasValues);
			TestEqual(TEXT("second column avg"), Summary.Columns[1].Average, 2.0);
			TestFalse(TEXT("late column has no row values"), Summary.Columns[2].bHasValues);
		}

		const FCortexCsvProfileSummary Capped = FCortexEditorPerfOps::ParseCsvProfileText(Csv, 2);
		TestEqual(TEXT("capped columns"), Capped.Columns.Num(), 2);
		TestEqual(TEXT("capped total count"), Capped.ColumnCount, 3);
		TestTrue(TEXT("capped is truncated"), Capped.bTruncated);

		const FCortexCsvProfileSummary NoFooter = FCortexEditorPerfOps::ParseCsvProfileText(TEXT("EVENTS,OnlyHeader\n,1\n"), 64);
		TestFalse(TEXT("missing footer is not a parsed header"), NoFooter.bHasHeader);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPerfFrameTimingTest,
	"Cortex.Editor.Perf.FrameTiming",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorPerfFrameTimingTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();

	// source=pie requires PIE.
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetStringField(TEXT("source"), TEXT("pie"));
		const FCortexCommandResult Result = Handler->Execute(TEXT("get_frame_timing"), Params, [](FCortexCommandResult) {});
		TestEqual(TEXT("pie source without PIE is PIE_NOT_ACTIVE"), Result.ErrorCode, CortexErrorCodes::PIENotActive);
		TestFalse(TEXT("pie refusal starts no capture"), FCortexEditorPerfOps::IsFrameTimingActive());
	}

	// Five editor/auto frames succeed with the documented shape.
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetNumberField(TEXT("frames"), 5);
		Params->SetNumberField(TEXT("timeout_seconds"), 10);
		const TSharedRef<FPerfProbe> Probe = MakeShared<FPerfProbe>();
		const FCortexCommandResult Started = StartPerfCommand(*Handler, TEXT("get_frame_timing"), Params, Probe);
		TestTrue(TEXT("frame timing is deferred"), Started.bIsDeferred);
		TestTrue(TEXT("frame timing transport outlives deadline"), Started.DeferredTimeoutSeconds >= 15.0);
		TestTrue(TEXT("frame timing active"), FCortexEditorPerfOps::IsFrameTimingActive());

		// A concurrent capture is refused without disturbing the first.
		{
			int32 ConcurrentCallbacks = 0;
			const FCortexCommandResult Concurrent = Handler->Execute(
				TEXT("get_frame_timing"), MakePerfParams(), [&ConcurrentCallbacks](FCortexCommandResult) { ++ConcurrentCallbacks; });
			TestEqual(TEXT("concurrent frame timing refused"), Concurrent.ErrorCode, CortexErrorCodes::InvalidOperation);
			TestEqual(TEXT("concurrent refusal invokes no callback"), ConcurrentCallbacks, 0);
		}

		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Handler, Probe]()
		{
			if (!Probe->Result.IsSet() && !Probe->WaitExpired())
			{
				return false;
			}
			if (!TestTrue(TEXT("frame timing answered"), Probe->Result.IsSet()))
			{
				return true;
			}
			TestEqual(TEXT("frame timing answers once"), Probe->CallbackCount, 1);
			TestFalse(TEXT("frame timing released"), FCortexEditorPerfOps::IsFrameTimingActive());
			const FCortexCommandResult& Result = Probe->Result.GetValue();
			if (!TestTrue(TEXT("frame timing succeeded"), Result.bSuccess) || !TestTrue(TEXT("frame timing data"), Result.Data.IsValid()))
			{
				AddInfo(FString::Printf(TEXT("frame timing error %s: %s"), *Result.ErrorCode, *Result.ErrorMessage));
				return true;
			}
			TestEqual(TEXT("frame timing source"), Result.Data->GetStringField(TEXT("source")), FString(TEXT("editor")));
			double FrameCount = 0.0;
			if (TestTrue(TEXT("frame_count present"), Result.Data->TryGetNumberField(TEXT("frame_count"), FrameCount)))
			{
				TestEqual(TEXT("frame_count"), static_cast<int32>(FrameCount), 5);
			}
			const TSharedPtr<FJsonObject>* FrameTime = nullptr;
			if (TestTrue(TEXT("frame_time_ms present"), Result.Data->TryGetObjectField(TEXT("frame_time_ms"), FrameTime)))
			{
				double Avg = 0.0, Min = 0.0, P50 = 0.0, P95 = 0.0, P99 = 0.0, Max = 0.0;
				TestTrue(TEXT("avg present"), (*FrameTime)->TryGetNumberField(TEXT("avg"), Avg));
				TestTrue(TEXT("min present"), (*FrameTime)->TryGetNumberField(TEXT("min"), Min));
				TestTrue(TEXT("p50 present"), (*FrameTime)->TryGetNumberField(TEXT("p50"), P50));
				TestTrue(TEXT("p95 present"), (*FrameTime)->TryGetNumberField(TEXT("p95"), P95));
				TestTrue(TEXT("p99 present"), (*FrameTime)->TryGetNumberField(TEXT("p99"), P99));
				TestTrue(TEXT("max present"), (*FrameTime)->TryGetNumberField(TEXT("max"), Max));
				TestTrue(TEXT("avg positive"), Avg > 0.0);
				TestTrue(TEXT("ordered percentiles"), Min <= P50 && P50 <= P95 && P95 <= P99 && P99 <= Max);
				TestTrue(TEXT("avg within min/max"), Avg >= Min && Avg <= Max);
			}
			const TSharedPtr<FJsonObject>* Fps = nullptr;
			if (TestTrue(TEXT("fps present"), Result.Data->TryGetObjectField(TEXT("fps"), Fps)))
			{
				double FpsAvg = 0.0, FpsMin = 0.0;
				TestTrue(TEXT("fps avg present"), (*Fps)->TryGetNumberField(TEXT("avg"), FpsAvg));
				TestTrue(TEXT("fps min present"), (*Fps)->TryGetNumberField(TEXT("min"), FpsMin));
				TestTrue(TEXT("fps avg positive"), FpsAvg > 0.0);
				TestTrue(TEXT("fps min positive"), FpsMin > 0.0);
				TestTrue(TEXT("fps min <= avg"), FpsMin <= FpsAvg);
			}
			for (const TCHAR* ThreadField : { TEXT("game_thread_ms"), TEXT("render_thread_ms") })
			{
				const TSharedPtr<FJsonObject>* ThreadObj = nullptr;
				if (TestTrue(FString::Printf(TEXT("%s present"), ThreadField), Result.Data->TryGetObjectField(ThreadField, ThreadObj)))
				{
					double Avg = 0.0, Max = 0.0;
					TestTrue(TEXT("thread avg present"), (*ThreadObj)->TryGetNumberField(TEXT("avg"), Avg));
					TestTrue(TEXT("thread max present"), (*ThreadObj)->TryGetNumberField(TEXT("max"), Max));
					TestTrue(TEXT("thread values non-negative"), Avg >= 0.0 && Max >= Avg);
				}
			}
			const TArray<TSharedPtr<FJsonValue>>* WorstFrames = nullptr;
			if (TestTrue(TEXT("worst_frames present"), Result.Data->TryGetArrayField(TEXT("worst_frames"), WorstFrames)))
			{
				TestTrue(TEXT("worst_frames bounded"), WorstFrames->Num() >= 1 && WorstFrames->Num() <= 5);
				double PreviousMs = 0.0;
				for (const TSharedPtr<FJsonValue>& Value : *WorstFrames)
				{
					const TSharedPtr<FJsonObject>* Entry = nullptr;
					if (TestTrue(TEXT("worst frame object"), Value.IsValid() && Value->TryGetObject(Entry)))
					{
						double Ms = 0.0;
						double Index = -1.0;
						TestTrue(TEXT("worst frame ms"), (*Entry)->TryGetNumberField(TEXT("ms"), Ms));
						TestTrue(TEXT("worst frame index"), (*Entry)->TryGetNumberField(TEXT("frame_index"), Index));
						TestTrue(TEXT("worst frame index range"), Index >= 0.0 && Index < 5.0);
						TestTrue(TEXT("worst frames sorted desc"), Ms <= PreviousMs || PreviousMs == 0.0);
						PreviousMs = Ms;
					}
				}
			}
			double Elapsed = 0.0;
			TestTrue(TEXT("elapsed_seconds present"), Result.Data->TryGetNumberField(TEXT("elapsed_seconds"), Elapsed));
			TestTrue(TEXT("elapsed_seconds positive"), Elapsed > 0.0);
			return true;
		}));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPerfFrameTimingTimeoutTest,
	"Cortex.Editor.Perf.FrameTimingTimeout",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorPerfFrameTimingTimeoutTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	TSharedPtr<FJsonObject> Params = MakePerfParams();
	Params->SetNumberField(TEXT("frames"), 600);
	Params->SetNumberField(TEXT("timeout_seconds"), 1);
	const TSharedRef<FPerfProbe> Probe = MakeShared<FPerfProbe>();
	Probe->WaitSeconds = 10.0;
	const FCortexCommandResult Started = StartPerfCommand(*Handler, TEXT("get_frame_timing"), Params, Probe);
	if (!TestTrue(TEXT("timeout capture is deferred"), Started.bIsDeferred))
	{
		AddInfo(FString::Printf(TEXT("start error %s: %s"), *Started.ErrorCode, *Started.ErrorMessage));
		return true;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Probe]()
	{
		if (!Probe->Result.IsSet() && !Probe->WaitExpired())
		{
			return false;
		}
		if (TestTrue(TEXT("timeout capture answered"), Probe->Result.IsSet()))
		{
			TestEqual(TEXT("timeout answers once"), Probe->CallbackCount, 1);
			TestFalse(TEXT("timeout capture failed"), Probe->Result.GetValue().bSuccess);
			TestEqual(TEXT("timeout code"), Probe->Result.GetValue().ErrorCode, CortexErrorCodes::Timeout);
			TestFalse(TEXT("timeout releases capture"), FCortexEditorPerfOps::IsFrameTimingActive());
		}
		return true;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPerfGpuCaptureTest,
	"Cortex.Editor.Perf.Gpu",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorPerfGpuCaptureTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	const FString TargetPath = PerfTestFullPath(PerfTestRelativePath(FString::Printf(TEXT("gpu_%s.json"), *PerfTestSuffix())));

	TSharedPtr<FJsonObject> Params = MakePerfParams();
	Params->SetNumberField(TEXT("frames"), 3);
	Params->SetNumberField(TEXT("timeout_seconds"), 10);
	Params->SetStringField(TEXT("output_path"), TargetPath);
	const TSharedRef<FPerfProbe> Probe = MakeShared<FPerfProbe>();
	const FCortexCommandResult Started = StartPerfCommand(*Handler, TEXT("capture_gpu"), Params, Probe);
	TestTrue(TEXT("gpu capture is deferred"), Started.bIsDeferred);
	TestTrue(TEXT("gpu capture active"), FCortexEditorPerfOps::IsGpuCaptureActive());

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Handler, Probe, TargetPath]()
	{
		if (!Probe->Result.IsSet() && !Probe->WaitExpired())
		{
			return false;
		}
		ON_SCOPE_EXIT
		{
			PerfDeleteIfExists(TargetPath);
		};
		if (!TestTrue(TEXT("gpu capture answered"), Probe->Result.IsSet()))
		{
			return true;
		}
		TestEqual(TEXT("gpu capture answers once"), Probe->CallbackCount, 1);
		TestFalse(TEXT("gpu capture released"), FCortexEditorPerfOps::IsGpuCaptureActive());
		const FCortexCommandResult& Result = Probe->Result.GetValue();
		if (!Result.bSuccess)
		{
			TestEqual(TEXT("unavailable gpu capability is NOT_AVAILABLE"), Result.ErrorCode, CortexErrorCodes::NotAvailable);
			TestTrue(TEXT("NOT_AVAILABLE carries a message"), !Result.ErrorMessage.IsEmpty());
			TestFalse(TEXT("NOT_AVAILABLE writes no report"), IFileManager::Get().FileExists(*TargetPath));
			AddInfo(FString::Printf(TEXT("GPU pass stats not emitted on this platform: %s"), *Result.ErrorMessage));
			return true;
		}
		TestTrue(TEXT("gpu capture data"), Result.Data.IsValid());
		if (Result.Data.IsValid())
		{
			double Frames = 0.0;
			TestTrue(TEXT("gpu frame_count present"), Result.Data->TryGetNumberField(TEXT("frame_count"), Frames));
			TestEqual(TEXT("gpu frame_count"), static_cast<int32>(Frames), 3);
			double QueueCount = 0.0;
			TestTrue(TEXT("gpu queue_count present"), Result.Data->TryGetNumberField(TEXT("queue_count"), QueueCount));
			TestTrue(TEXT("gpu queue_count positive"), QueueCount >= 1.0);
			const TArray<TSharedPtr<FJsonValue>>* Passes = nullptr;
			if (TestTrue(TEXT("gpu passes present"), Result.Data->TryGetArrayField(TEXT("passes"), Passes)))
			{
				TestTrue(TEXT("gpu passes non-empty"), Passes->Num() >= 1);
				bool bAnyPositive = false;
				for (const TSharedPtr<FJsonValue>& Value : *Passes)
				{
					const TSharedPtr<FJsonObject>* Entry = nullptr;
					if (TestTrue(TEXT("gpu pass object"), Value.IsValid() && Value->TryGetObject(Entry)))
					{
						FString Name;
						FString Queue;
						double Duration = 0.0;
						TestTrue(TEXT("gpu pass name"), (*Entry)->TryGetStringField(TEXT("name"), Name));
						TestTrue(TEXT("gpu pass queue"), (*Entry)->TryGetStringField(TEXT("queue"), Queue));
						TestTrue(TEXT("gpu pass duration"), (*Entry)->TryGetNumberField(TEXT("duration_ms"), Duration));
						TestTrue(TEXT("gpu pass name non-empty"), !Name.IsEmpty());
						TestTrue(TEXT("gpu pass queue non-empty"), !Queue.IsEmpty());
						TestFalse(TEXT("queue total is not a pass"), Name == TEXT("Queue Total"));
						bAnyPositive |= Duration > 0.0;
					}
				}
				TestTrue(TEXT("at least one gpu pass has positive duration"), bAnyPositive);
			}
			bool bTruncated = false;
			TestTrue(TEXT("gpu truncated present"), Result.Data->TryGetBoolField(TEXT("truncated"), bTruncated));
			FString ReportPath;
			TestTrue(TEXT("gpu output_path reported"), Result.Data->TryGetStringField(TEXT("output_path"), ReportPath));
			TestEqual(TEXT("gpu output_path matches"), ReportPath, TargetPath);
			TestTrue(TEXT("gpu report written"), IFileManager::Get().FileExists(*TargetPath));
			TSharedPtr<FJsonObject> Report;
			if (TestTrue(TEXT("gpu report parses"), PerfLoadJsonObject(TargetPath, Report)))
			{
				const TArray<TSharedPtr<FJsonValue>>* ReportPasses = nullptr;
				TestTrue(TEXT("gpu report has passes"), Report->TryGetArrayField(TEXT("passes"), ReportPasses) && ReportPasses->Num() >= 1);
			}
		}
		return true;
	}));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPerfGpuTimeoutTest,
	"Cortex.Editor.Perf.GpuTimeout",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorPerfGpuTimeoutTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	TSharedPtr<FJsonObject> TimeoutParams = MakePerfParams();
	TimeoutParams->SetNumberField(TEXT("frames"), 600);
	TimeoutParams->SetNumberField(TEXT("timeout_seconds"), 1);
	const TSharedRef<FPerfProbe> TimeoutProbe = MakeShared<FPerfProbe>();
	TimeoutProbe->WaitSeconds = 10.0;
	const FCortexCommandResult TimeoutStart = StartPerfCommand(*Handler, TEXT("capture_gpu"), TimeoutParams, TimeoutProbe);
	if (!TestTrue(TEXT("gpu timeout capture deferred"), TimeoutStart.bIsDeferred))
	{
		AddInfo(FString::Printf(TEXT("start error %s: %s"), *TimeoutStart.ErrorCode, *TimeoutStart.ErrorMessage));
		return true;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, TimeoutProbe]()
	{
		if (!TimeoutProbe->Result.IsSet() && !TimeoutProbe->WaitExpired())
		{
			return false;
		}
		if (TestTrue(TEXT("gpu timeout answered"), TimeoutProbe->Result.IsSet()))
		{
			TestEqual(TEXT("gpu timeout answers once"), TimeoutProbe->CallbackCount, 1);
			TestFalse(TEXT("gpu timeout failed"), TimeoutProbe->Result.GetValue().bSuccess);
			TestEqual(TEXT("gpu timeout code"), TimeoutProbe->Result.GetValue().ErrorCode, CortexErrorCodes::Timeout);
			TestFalse(TEXT("gpu timeout released"), FCortexEditorPerfOps::IsGpuCaptureActive());
		}
		return true;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPerfCsvProfileTest,
	"Cortex.Editor.Perf.CsvProfile",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorPerfCsvProfileTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	const FString RelativePath = PerfTestRelativePath(FString::Printf(TEXT("csv_%s.csv"), *PerfTestSuffix()));
	const FString TargetPath = PerfTestFullPath(RelativePath);

	// Forced gzip configuration is refused before anything starts.
	{
		const int32 OldMode = PerfGetCsvCompressionMode();
		if (OldMode != -999)
		{
			PerfSetCsvCompressionMode(1);
			int32 ForcedCallbacks = 0;
			const FCortexCommandResult Forced = Handler->Execute(
				TEXT("csv_profile"), MakePerfParams(), [&ForcedCallbacks](FCortexCommandResult) { ++ForcedCallbacks; });
			PerfSetCsvCompressionMode(OldMode);
			TestFalse(TEXT("forced gzip csv_profile refused"), Forced.bSuccess);
			TestEqual(TEXT("forced gzip csv_profile code"), Forced.ErrorCode, CortexErrorCodes::InvalidOperation);
			TestEqual(TEXT("forced gzip csv_profile invokes no callback"), ForcedCallbacks, 0);
			TestFalse(TEXT("forced gzip csv_profile starts nothing"), FCortexEditorPerfOps::IsCsvCaptureActive());
		}
	}

	TSharedPtr<FJsonObject> Params = MakePerfParams();
	Params->SetNumberField(TEXT("seconds"), 0.5);
	Params->SetNumberField(TEXT("timeout_seconds"), 15);
	Params->SetStringField(TEXT("output_path"), RelativePath);
	const TSharedRef<FPerfProbe> Probe = MakeShared<FPerfProbe>();
	const FCortexCommandResult Started = StartPerfCommand(*Handler, TEXT("csv_profile"), Params, Probe);
	if (TestTrue(TEXT("csv profile is deferred"), Started.bIsDeferred))
	{
		TestTrue(TEXT("csv profile active"), FCortexEditorPerfOps::IsCsvCaptureActive());

		// Concurrent CSV capture refused.
		{
			int32 ConcurrentCallbacks = 0;
			const FCortexCommandResult Concurrent = Handler->Execute(
				TEXT("csv_profile"), MakePerfParams(), [&ConcurrentCallbacks](FCortexCommandResult) { ++ConcurrentCallbacks; });
			TestEqual(TEXT("concurrent csv refused"), Concurrent.ErrorCode, CortexErrorCodes::InvalidOperation);
			TestEqual(TEXT("concurrent csv calls no callback"), ConcurrentCallbacks, 0);
		}

		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Probe, TargetPath]()
		{
			if (!Probe->Result.IsSet() && !Probe->WaitExpired())
			{
				return false;
			}
			ON_SCOPE_EXIT
			{
				PerfDeleteIfExists(TargetPath);
			};
			if (!TestTrue(TEXT("csv profile answered"), Probe->Result.IsSet()))
			{
				return true;
			}
			TestEqual(TEXT("csv profile answers once"), Probe->CallbackCount, 1);
			TestFalse(TEXT("csv profile released"), FCortexEditorPerfOps::IsCsvCaptureActive());
			const FCortexCommandResult& Result = Probe->Result.GetValue();
			if (!TestTrue(TEXT("csv profile succeeded"), Result.bSuccess))
			{
				AddInfo(FString::Printf(TEXT("csv error %s: %s"), *Result.ErrorCode, *Result.ErrorMessage));
				return true;
			}
			if (!TestTrue(TEXT("csv profile data"), Result.Data.IsValid()))
			{
				return true;
			}
			FString OutputPath;
			TestTrue(TEXT("csv output_path reported"), Result.Data->TryGetStringField(TEXT("output_path"), OutputPath));
			TestEqual(TEXT("csv output_path matches"), OutputPath, TargetPath);
			TestTrue(TEXT("csv file exists"), IFileManager::Get().FileExists(*TargetPath));
			TestTrue(TEXT("csv file size positive"), IFileManager::Get().FileSize(*TargetPath) > 0);
			double RowCount = 0.0;
			TestTrue(TEXT("csv row_count present"), Result.Data->TryGetNumberField(TEXT("row_count"), RowCount));
			TestTrue(TEXT("csv rows positive"), RowCount > 0.0);
			double ColumnCount = 0.0;
			TestTrue(TEXT("csv column_count present"), Result.Data->TryGetNumberField(TEXT("column_count"), ColumnCount));
			TestTrue(TEXT("csv column_count positive"), ColumnCount >= 1.0);
			bool bTruncated = false;
			TestTrue(TEXT("csv truncated present"), Result.Data->TryGetBoolField(TEXT("truncated"), bTruncated));
			double Duration = 0.0;
			TestTrue(TEXT("csv duration present"), Result.Data->TryGetNumberField(TEXT("duration_seconds"), Duration));
			TestTrue(TEXT("csv duration positive"), Duration > 0.0);

			const TArray<TSharedPtr<FJsonValue>>* Columns = nullptr;
			if (TestTrue(TEXT("csv columns present"), Result.Data->TryGetArrayField(TEXT("columns"), Columns)))
			{
				TestTrue(TEXT("csv columns bounded"), Columns->Num() >= 1 && Columns->Num() <= 64);
			}
			const TSharedPtr<FJsonObject>* Summary = nullptr;
			if (TestTrue(TEXT("csv summary present"), Result.Data->TryGetObjectField(TEXT("summary"), Summary)))
			{
				TestTrue(TEXT("csv summary non-empty"), (*Summary)->Values.Num() >= 1);
				int32 NumericSummaries = 0;
				for (const auto& Pair : (*Summary)->Values)
				{
					const TSharedPtr<FJsonObject>* Entry = nullptr;
					if (Pair.Value.IsValid() && Pair.Value->TryGetObject(Entry))
					{
						double Avg = 0.0, Max = 0.0, P95 = 0.0;
						if ((*Entry)->TryGetNumberField(TEXT("avg"), Avg)
							&& (*Entry)->TryGetNumberField(TEXT("max"), Max)
							&& (*Entry)->TryGetNumberField(TEXT("p95"), P95))
						{
							++NumericSummaries;
							TestTrue(TEXT("csv summary ordered"), Avg <= Max && P95 <= Max && Avg >= 0.0);
						}
					}
				}
				TestTrue(TEXT("csv summary has numeric columns"), NumericSummaries >= 1);
			}
			return true;
		}));
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPerfCsvTimeoutTest,
	"Cortex.Editor.Perf.CsvTimeout",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorPerfCsvTimeoutTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	const FString TimeoutPath = PerfTestFullPath(PerfTestRelativePath(FString::Printf(TEXT("csv_timeout_%s.csv"), *PerfTestSuffix())));
	TSharedPtr<FJsonObject> TimeoutParams = MakePerfParams();
	TimeoutParams->SetNumberField(TEXT("seconds"), 10);
	TimeoutParams->SetNumberField(TEXT("timeout_seconds"), 1);
	TimeoutParams->SetStringField(TEXT("output_path"), TimeoutPath);
	const TSharedRef<FPerfProbe> TimeoutProbe = MakeShared<FPerfProbe>();
	TimeoutProbe->WaitSeconds = 15.0;
	const FCortexCommandResult TimeoutStart = StartPerfCommand(*Handler, TEXT("csv_profile"), TimeoutParams, TimeoutProbe);
	if (!TestTrue(TEXT("csv timeout capture deferred"), TimeoutStart.bIsDeferred))
	{
		AddInfo(FString::Printf(TEXT("start error %s: %s"), *TimeoutStart.ErrorCode, *TimeoutStart.ErrorMessage));
		PerfDeleteIfExists(TimeoutPath);
		return true;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, TimeoutProbe, TimeoutPath]()
	{
		if (!TimeoutProbe->Result.IsSet() && !TimeoutProbe->WaitExpired())
		{
			return false;
		}
		ON_SCOPE_EXIT
		{
			PerfDeleteIfExists(TimeoutPath);
		};
		if (TestTrue(TEXT("csv timeout answered"), TimeoutProbe->Result.IsSet()))
		{
			TestEqual(TEXT("csv timeout answers once"), TimeoutProbe->CallbackCount, 1);
			TestFalse(TEXT("csv timeout failed"), TimeoutProbe->Result.GetValue().bSuccess);
			TestEqual(TEXT("csv timeout code"), TimeoutProbe->Result.GetValue().ErrorCode, CortexErrorCodes::Timeout);
			TestFalse(TEXT("csv timeout released"), FCortexEditorPerfOps::IsCsvCaptureActive());
			TestTrue(TEXT("csv profiler idle after timeout"), PerfCsvProfilerIsIdle());
		}
		return true;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPerfMemoryTest,
	"Cortex.Editor.Perf.Memory",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorPerfMemoryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCortexEditorCommandHandler Handler;
	const FString Suffix = PerfTestSuffix();
	const FString ClassesPath = PerfTestFullPath(PerfTestRelativePath(FString::Printf(TEXT("memory_classes_%s.json"), *Suffix)));
	const FString AssetsPath = PerfTestFullPath(PerfTestRelativePath(FString::Printf(TEXT("memory_assets_%s.json"), *Suffix)));
	const FString SummaryPath = PerfTestFullPath(PerfTestRelativePath(FString::Printf(TEXT("memory_summary_%s.json"), *Suffix)));
	ON_SCOPE_EXIT
	{
		PerfDeleteIfExists(ClassesPath);
		PerfDeleteIfExists(AssetsPath);
		PerfDeleteIfExists(SummaryPath);
	};

	const auto CheckReport = [this](const FString& Label, const FString& Path, const TCHAR* ExpectedDetail)
	{
		TSharedPtr<FJsonObject> Report;
		if (!TestTrue(FString::Printf(TEXT("%s report parses"), *Label), PerfLoadJsonObject(Path, Report)))
		{
			return;
		}
		TestEqual(FString::Printf(TEXT("%s report detail"), *Label), Report->GetStringField(TEXT("detail")), FString(ExpectedDetail));
		double TotalUsed = 0.0;
		TestTrue(TEXT("report total_used_mb"), Report->TryGetNumberField(TEXT("total_used_mb"), TotalUsed));
		TestTrue(TEXT("report total_used_mb positive"), TotalUsed > 0.0);
		const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
		TestTrue(FString::Printf(TEXT("%s report entries"), *Label), Report->TryGetArrayField(TEXT("entries"), Entries));
	};

	// classes (default detail) with explicit output_path
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetNumberField(TEXT("top_n"), 5);
		Params->SetStringField(TEXT("output_path"), ClassesPath);
		const FCortexCommandResult Result = Handler.Execute(TEXT("memory"), Params);
		if (TestTrue(FString::Printf(TEXT("memory classes succeeded (%s: %s)"), *Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess)
			&& TestTrue(TEXT("memory classes data"), Result.Data.IsValid()))
		{
			TestEqual(TEXT("memory default detail classes"), Result.Data->GetStringField(TEXT("detail")), FString(TEXT("classes")));
			double TotalUsed = 0.0;
			TestTrue(TEXT("memory total_used_mb present"), Result.Data->TryGetNumberField(TEXT("total_used_mb"), TotalUsed));
			TestTrue(TEXT("memory total_used_mb positive"), TotalUsed > 0.0);
			double TotalPhysical = 0.0;
			TestTrue(TEXT("memory total_physical_mb present"), Result.Data->TryGetNumberField(TEXT("total_physical_mb"), TotalPhysical));
			TestTrue(TEXT("memory total_physical_mb positive"), TotalPhysical > 0.0);
			double Available = 0.0;
			TestTrue(TEXT("memory available_physical_mb present"), Result.Data->TryGetNumberField(TEXT("available_physical_mb"), Available));
			TestTrue(TEXT("memory available non-negative"), Available >= 0.0);
			double PeakUsed = 0.0;
			TestTrue(TEXT("memory peak_used_mb present"), Result.Data->TryGetNumberField(TEXT("peak_used_mb"), PeakUsed));
			TestTrue(TEXT("memory peak_used_mb positive"), PeakUsed > 0.0);
			TestEqual(TEXT("memory report_path"), Result.Data->GetStringField(TEXT("report_path")), ClassesPath);
			const TArray<TSharedPtr<FJsonValue>>* TopEntries = nullptr;
			if (TestTrue(TEXT("memory top_entries present"), Result.Data->TryGetArrayField(TEXT("top_entries"), TopEntries)))
			{
				TestTrue(TEXT("memory top_entries bounded"), TopEntries->Num() <= 5);
				TestTrue(TEXT("memory classes top_entries non-empty"), TopEntries->Num() >= 1);
				double PreviousMb = -1.0;
				for (const TSharedPtr<FJsonValue>& Value : *TopEntries)
				{
					const TSharedPtr<FJsonObject>* Entry = nullptr;
					if (TestTrue(TEXT("memory entry object"), Value.IsValid() && Value->TryGetObject(Entry)))
					{
						FString Name;
						double Mb = 0.0;
						double Count = 0.0;
						TestTrue(TEXT("memory entry name"), (*Entry)->TryGetStringField(TEXT("name"), Name));
						TestTrue(TEXT("memory entry mb"), (*Entry)->TryGetNumberField(TEXT("mb"), Mb));
						TestTrue(TEXT("memory entry count"), (*Entry)->TryGetNumberField(TEXT("count"), Count));
						TestTrue(TEXT("memory entry name non-empty"), !Name.IsEmpty());
						TestTrue(TEXT("memory entry mb non-negative"), Mb >= 0.0);
						TestTrue(TEXT("memory entry count positive"), Count >= 1.0);
						TestTrue(TEXT("memory entries sorted desc"), Mb <= PreviousMb || PreviousMb < 0.0);
						PreviousMb = Mb;
					}
				}
			}
			TestTrue(TEXT("memory classes report exists"), IFileManager::Get().FileExists(*ClassesPath));
			CheckReport(TEXT("classes"), ClassesPath, TEXT("classes"));
		}
	}

	// assets detail
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetStringField(TEXT("detail"), TEXT("assets"));
		Params->SetNumberField(TEXT("top_n"), 3);
		Params->SetStringField(TEXT("output_path"), AssetsPath);
		const FCortexCommandResult Result = Handler.Execute(TEXT("memory"), Params);
		if (TestTrue(FString::Printf(TEXT("memory assets succeeded (%s: %s)"), *Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess)
			&& TestTrue(TEXT("memory assets data"), Result.Data.IsValid()))
		{
			TestEqual(TEXT("memory assets detail"), Result.Data->GetStringField(TEXT("detail")), FString(TEXT("assets")));
			const TArray<TSharedPtr<FJsonValue>>* TopEntries = nullptr;
			if (TestTrue(TEXT("assets top_entries present"), Result.Data->TryGetArrayField(TEXT("top_entries"), TopEntries)))
			{
				TestTrue(TEXT("assets top_entries bounded"), TopEntries->Num() <= 3);
				TestTrue(TEXT("assets top_entries non-empty"), TopEntries->Num() >= 1);
			}
			TestTrue(TEXT("assets report exists"), IFileManager::Get().FileExists(*AssetsPath));
			CheckReport(TEXT("assets"), AssetsPath, TEXT("assets"));
		}
	}

	// summary detail
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetStringField(TEXT("detail"), TEXT("summary"));
		Params->SetStringField(TEXT("output_path"), SummaryPath);
		const FCortexCommandResult Result = Handler.Execute(TEXT("memory"), Params);
		if (TestTrue(FString::Printf(TEXT("memory summary succeeded (%s: %s)"), *Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess)
			&& TestTrue(TEXT("memory summary data"), Result.Data.IsValid()))
		{
			TestEqual(TEXT("memory summary detail"), Result.Data->GetStringField(TEXT("detail")), FString(TEXT("summary")));
			const TArray<TSharedPtr<FJsonValue>>* TopEntries = nullptr;
			if (TestTrue(TEXT("summary top_entries present"), Result.Data->TryGetArrayField(TEXT("top_entries"), TopEntries)))
			{
				TestEqual(TEXT("summary top_entries empty"), TopEntries->Num(), 0);
			}
			TestTrue(TEXT("summary report exists"), IFileManager::Get().FileExists(*SummaryPath));
			CheckReport(TEXT("summary"), SummaryPath, TEXT("summary"));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorPerfTraceTest,
	"Cortex.Editor.Perf.Trace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorPerfTraceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (FTraceAuxiliary::GetTraceSystemStatus() == FTraceAuxiliary::ETraceSystemStatus::NotAvailable)
	{
		AddInfo(TEXT("Unreal Insights trace is not available in this editor build; trace checks skipped"));
		return true;
	}

	const TSharedRef<FCortexEditorCommandHandler> Handler = MakeShared<FCortexEditorCommandHandler>();
	const FString Suffix = PerfTestSuffix();
	const FString ExistingPath = PerfTestFullPath(PerfTestRelativePath(FString::Printf(TEXT("trace_existing_%s.utrace"), *Suffix)));
	const FString FirstPath = PerfTestFullPath(PerfTestRelativePath(FString::Printf(TEXT("trace_first_%s.utrace"), *Suffix)));
	const FString SecondPath = PerfTestFullPath(PerfTestRelativePath(FString::Printf(TEXT("trace_second_%s.utrace"), *Suffix)));

	// Existing destination refused; no truncate latch.
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(ExistingPath), true);
	if (TestTrue(TEXT("existing trace fixture written"), FFileHelper::SaveStringToFile(TEXT("existing"), *ExistingPath)))
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetStringField(TEXT("output_path"), ExistingPath);
		const FCortexCommandResult Existing = Handler->Execute(TEXT("trace_start"), Params);
		TestFalse(TEXT("existing trace destination refused"), Existing.bSuccess);
		TestEqual(TEXT("existing trace destination code"), Existing.ErrorCode, CortexErrorCodes::InvalidOperation);
		TestFalse(TEXT("existing refusal leaves no owned trace"), FCortexEditorPerfOps::IsTraceActive());
	}
	PerfDeleteIfExists(ExistingPath);

	if (FTraceAuxiliary::IsConnected())
	{
		AddInfo(TEXT("Unreal Insights trace is already active in this editor process; trace checks skipped"));
		return true;
	}

	const FString ChannelsBefore = PerfSnapshotActiveTraceChannels();

	// Start owned trace.
	TSharedPtr<FJsonObject> StartParams = MakePerfParams();
	StartParams->SetStringField(TEXT("output_path"), FirstPath);
	const FCortexCommandResult StartResult = Handler->Execute(TEXT("trace_start"), StartParams);
	if (!TestTrue(FString::Printf(TEXT("trace_start succeeded (%s: %s)"), *StartResult.ErrorCode, *StartResult.ErrorMessage), StartResult.bSuccess)
		|| !TestTrue(TEXT("trace_start data"), StartResult.Data.IsValid()))
	{
		return true;
	}
	const FString TraceId = StartResult.Data->GetStringField(TEXT("trace_id"));
	const FString EffectivePath = StartResult.Data->GetStringField(TEXT("path"));
	TestTrue(TEXT("trace_id non-empty"), !TraceId.IsEmpty());
	TestTrue(TEXT("trace path non-empty"), !EffectivePath.IsEmpty());
	TestTrue(TEXT("trace active"), FCortexEditorPerfOps::IsTraceActive());

	// Second start refused while owned trace exists.
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetStringField(TEXT("output_path"), SecondPath);
		const FCortexCommandResult Second = Handler->Execute(TEXT("trace_start"), Params);
		TestEqual(TEXT("second trace_start refused"), Second.ErrorCode, CortexErrorCodes::InvalidOperation);
	}

	// Wrong trace_id never stops it.
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetStringField(TEXT("trace_id"), TEXT("wrong-trace-id"));
		const FCortexCommandResult Wrong = Handler->Execute(TEXT("trace_stop"), Params, [](FCortexCommandResult) {});
		TestEqual(TEXT("wrong trace_id refused"), Wrong.ErrorCode, CortexErrorCodes::InvalidField);
		TestTrue(TEXT("wrong trace_id leaves trace active"), FCortexEditorPerfOps::IsTraceActive());
	}

	// Missing deferred callback refused without stopping.
	{
		TSharedPtr<FJsonObject> Params = MakePerfParams();
		Params->SetStringField(TEXT("trace_id"), TraceId);
		const FCortexCommandResult NoCallback = Handler->Execute(TEXT("trace_stop"), Params);
		TestEqual(TEXT("trace_stop without callback refused"), NoCallback.ErrorCode, CortexErrorCodes::InvalidOperation);
		TestTrue(TEXT("missing callback leaves trace active"), FCortexEditorPerfOps::IsTraceActive());
	}

	// Immediate stop (pending start retried on the ticker) and flush completion.
	TSharedPtr<FJsonObject> StopParams = MakePerfParams();
	StopParams->SetStringField(TEXT("trace_id"), TraceId);
	StopParams->SetNumberField(TEXT("timeout_seconds"), 15);
	const TSharedRef<FPerfProbe> Probe = MakeShared<FPerfProbe>();
	const FCortexCommandResult StopStarted = StartPerfCommand(*Handler, TEXT("trace_stop"), StopParams, Probe);
	TestTrue(TEXT("trace_stop deferred"), StopStarted.bIsDeferred);
	TestTrue(TEXT("trace_stop transport outlives deadline"), StopStarted.DeferredTimeoutSeconds >= 20.0);

	// A duplicate stop while the first stop is still active is refused without disturbing ownership.
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Handler, StopParams]()
	{
		if (FCortexEditorPerfOps::IsTraceActive())
		{
			int32 DuplicateCallbacks = 0;
			const FCortexCommandResult Duplicate = Handler->Execute(
				TEXT("trace_stop"), StopParams, [&DuplicateCallbacks](FCortexCommandResult) { ++DuplicateCallbacks; });
			TestEqual(TEXT("duplicate trace_stop refused"), Duplicate.ErrorCode, CortexErrorCodes::InvalidOperation);
			TestEqual(TEXT("duplicate trace_stop invokes no callback"), DuplicateCallbacks, 0);
		}
		return true;
	}));

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Probe, EffectivePath, TraceId, ChannelsBefore, FirstPath]()
	{
		if (!Probe->Result.IsSet() && !Probe->WaitExpired())
		{
			return false;
		}
		if (!TestTrue(TEXT("trace_stop answered"), Probe->Result.IsSet()))
		{
			PerfDeleteIfExists(FirstPath);
			return true;
		}
		TestEqual(TEXT("trace_stop answers once"), Probe->CallbackCount, 1);
		TestFalse(TEXT("trace_stop released"), FCortexEditorPerfOps::IsTraceActive());
		const FCortexCommandResult& Result = Probe->Result.GetValue();
		if (TestTrue(FString::Printf(TEXT("trace_stop succeeded (%s: %s)"), *Result.ErrorCode, *Result.ErrorMessage), Result.bSuccess)
			&& TestTrue(TEXT("trace_stop data"), Result.Data.IsValid()))
		{
			FString StopTraceId;
			TestTrue(TEXT("trace_stop echoes trace_id"), Result.Data->TryGetStringField(TEXT("trace_id"), StopTraceId));
			TestEqual(TEXT("trace_stop trace_id matches"), StopTraceId, TraceId);
			FString Path;
			TestTrue(TEXT("trace_stop path present"), Result.Data->TryGetStringField(TEXT("path"), Path));
			TestEqual(TEXT("trace_stop path matches start path"), Path, EffectivePath);
			double SizeBytes = 0.0;
			double Duration = 0.0;
			TestTrue(TEXT("trace_stop size present"), Result.Data->TryGetNumberField(TEXT("size_bytes"), SizeBytes));
			TestTrue(TEXT("trace_stop duration present"), Result.Data->TryGetNumberField(TEXT("duration_seconds"), Duration));
			TestTrue(TEXT("trace size positive"), SizeBytes > 0.0);
			TestTrue(TEXT("trace duration positive"), Duration > 0.0);
			TestTrue(TEXT("trace file exists"), IFileManager::Get().FileExists(*EffectivePath));
			if (IFileManager::Get().FileExists(*EffectivePath))
			{
				TestEqual(TEXT("trace reported size matches file"), static_cast<int64>(SizeBytes), IFileManager::Get().FileSize(*EffectivePath));
			}
		}
		PerfDeleteIfExists(EffectivePath);
		PerfDeleteIfExists(FirstPath);
		TestEqual(TEXT("trace channels restored after stop"), PerfSnapshotActiveTraceChannels(), ChannelsBefore);
		return true;
	}));

	// Start/stop a second trace quickly to prove owned state is reusable and channels restore again.
	const TSharedRef<FPerfProbe> SecondProbe = MakeShared<FPerfProbe>();
	const TSharedRef<bool> bSecondStopStarted = MakeShared<bool>(false);
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Handler, SecondPath, SecondProbe, bSecondStopStarted]()
	{
		if (FCortexEditorPerfOps::IsTraceActive())
		{
			return false;
		}
		TSharedPtr<FJsonObject> StartParams = MakePerfParams();
		StartParams->SetStringField(TEXT("output_path"), SecondPath);
		const FCortexCommandResult Start = Handler->Execute(TEXT("trace_start"), StartParams);
		if (!TestTrue(FString::Printf(TEXT("second trace_start succeeded (%s: %s)"), *Start.ErrorCode, *Start.ErrorMessage), Start.bSuccess)
			|| !Start.Data.IsValid())
		{
			return true;
		}
		const FString TraceId = Start.Data->GetStringField(TEXT("trace_id"));
		TSharedPtr<FJsonObject> StopParams = MakePerfParams();
		StopParams->SetStringField(TEXT("trace_id"), TraceId);
		StopParams->SetNumberField(TEXT("timeout_seconds"), 15);
		const FCortexCommandResult Stop = StartPerfCommand(*Handler, TEXT("trace_stop"), StopParams, SecondProbe);
		TestTrue(TEXT("second trace_stop deferred"), Stop.bIsDeferred);
		*bSecondStopStarted = true;
		return true;
	}));

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, SecondProbe, bSecondStopStarted, SecondPath, ChannelsBefore]()
	{
		if (!*bSecondStopStarted)
		{
			PerfDeleteIfExists(SecondPath);
			return true;
		}
		if (!SecondProbe->Result.IsSet() && !SecondProbe->WaitExpired())
		{
			return false;
		}
		if (TestTrue(TEXT("second trace_stop answered"), SecondProbe->Result.IsSet()))
		{
			TestEqual(TEXT("second trace_stop answers once"), SecondProbe->CallbackCount, 1);
			TestTrue(TEXT("second trace_stop succeeded"), SecondProbe->Result.GetValue().bSuccess);
			TestFalse(TEXT("second trace_stop released"), FCortexEditorPerfOps::IsTraceActive());
			double SizeBytes = 0.0;
			double Duration = 0.0;
			if (SecondProbe->Result.GetValue().Data.IsValid())
			{
				TestTrue(TEXT("second trace size"), SecondProbe->Result.GetValue().Data->TryGetNumberField(TEXT("size_bytes"), SizeBytes) && SizeBytes > 0.0);
				TestTrue(TEXT("second trace duration"), SecondProbe->Result.GetValue().Data->TryGetNumberField(TEXT("duration_seconds"), Duration) && Duration > 0.0);
			}
		}
		PerfDeleteIfExists(SecondPath);
		TestEqual(TEXT("trace channels restored after second stop"), PerfSnapshotActiveTraceChannels(), ChannelsBefore);
		return true;
	}));

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
