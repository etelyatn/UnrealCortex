#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

class FJsonObject;

/** Plain GPU stat record copied out of the stats pipe (no stats-system types). */
struct FCortexGpuPassRecord
{
	FString Name;
	FString Queue;
	/** 0 = Busy, 1 = Wait, 2 = Idle (engine FGPUStat::EType). */
	int32 Type = 0;
	double ValueMs = 0.0;
};

struct FCortexGpuPassSummary
{
	FString Name;
	FString Queue;
	double AverageMs = 0.0;
	double MaxMs = 0.0;
};

struct FCortexGpuPassAggregate
{
	int32 FrameCount = 0;
	int32 QueueCount = 0;
	TArray<FCortexGpuPassSummary> AllPasses;
};

struct FCortexCsvColumnSummary
{
	FString Name;
	double Average = 0.0;
	double Max = 0.0;
	double P95 = 0.0;
	bool bHasValues = false;
};

struct FCortexCsvProfileSummary
{
	int32 RowCount = 0;
	int32 ColumnCount = 0;
	bool bTruncated = false;
	bool bHasHeader = false;
	TArray<FCortexCsvColumnSummary> Columns;
};

/**
 * editor perf capture commands:
 *   editor.get_frame_timing (deferred)  - frame-time distribution + game/render/GPU split
 *   editor.capture_gpu      (deferred)  - per-queue GPU pass timings from the new GPU profiler stats
 *   editor.csv_profile      (deferred)  - CSV profiler capture + inline per-column summary
 *   editor.memory           (sync)      - process totals + top-N assets/classes + JSON report
 *   editor.trace_start      (sync)      - start an owned Unreal Insights file trace
 *   editor.trace_stop       (deferred)  - stop the owned trace and report path/size/duration
 *
 * editor.capture_stats remains the CPU stats call-tree tool; get_frame_timing reports frame
 * distribution and thread/GPU split instead of per-function scopes.
 *
 * Deferred commands validate their callback before side effects, set DeferredTimeoutSeconds to the
 * native deadline plus cleanup grace, complete exactly once, clear the active guard before invoking
 * the callback and leave no capture running after success, timeout, refusal or module shutdown.
 */
class FCortexEditorPerfOps
{
public:
	static FCortexCommandResult GetFrameTiming(
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback);

	static FCortexCommandResult CaptureGpu(
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback);

	static FCortexCommandResult CsvProfile(
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback);

	static FCortexCommandResult Memory(const TSharedPtr<FJsonObject>& Params);

	static FCortexCommandResult TraceStart(const TSharedPtr<FJsonObject>& Params);

	static FCortexCommandResult TraceStop(
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback);

	/** Module shutdown, game thread. Closes admission, aborts owned captures, restores channels and drains the stats pipe. */
	static void Shutdown();

	/** True while the corresponding deferred capture / owned trace is active (its callback has not completed). Game thread. */
	static bool IsFrameTimingActive();
	static bool IsGpuCaptureActive();
	static bool IsCsvCaptureActive();
	static bool IsTraceActive();

	/**
	 * Decodes a GPU stat message identity. ShortName's FName number is the FName-encoded FGPUStat::EType
	 * (0 Busy, 1 Wait, 2 Idle); it is cleared for the display name. Description is the pass name; the group
	 * name without STATGROUP_ is the queue. Returns false when the record is not a GPU stat.
	 */
	static bool DecodeGpuStatRecord(
		const FName& ShortName,
		const FName& GroupName,
		const FString& Description,
		FCortexGpuPassRecord& OutRecord);

	/**
	 * Aggregates raw GPU records over FrameCount frames: counts distinct queues, excludes the
	 * "Queue Total" record from passes, keeps only Busy (Type 0) entries as passes, averages per
	 * captured frame, tracks max, and sorts by average desc then name. No passes -> empty AllPasses.
	 */
	static FCortexGpuPassAggregate AggregateGpuPassRecords(
		const TArray<FCortexGpuPassRecord>& Records,
		int32 FrameCount);

	/**
	 * Parses a CSV profiler file: the last EVENTS,... footer line is the authoritative column list,
	 * earlier data rows may be shorter (missing trailing values ignored), metadata lines start with '['.
	 * Returns at most MaxColumns series columns in Columns (bTruncated when more exist).
	 */
	static FCortexCsvProfileSummary ParseCsvProfileText(const FString& CsvText, int32 MaxColumns);
};
