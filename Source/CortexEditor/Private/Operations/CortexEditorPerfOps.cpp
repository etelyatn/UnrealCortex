#include "Operations/CortexEditorPerfOps.h"

#include "Containers/Ticker.h"
#include "CortexCommandRouter.h"
#include "CortexEditorModule.h"
#include "CortexPIEUtils.h"
#include "CortexSafeFileContract.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "DynamicRHI.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Math/UnrealMathUtility.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "ProfilingDebugging/ResourceSize.h"
#include "ProfilingDebugging/TraceAuxiliary.h"
#include "RenderTimer.h"
#include "UObject/Class.h"
#include "UObject/Object.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"

#if STATS
#include "Stats/Stats.h"
#include "Stats/StatsData.h"
#include "Tasks/Pipe.h"
#include "Tasks/Task.h"
#include <atomic>

extern CORE_API UE::Tasks::FPipe GStatsPipe;
#endif

namespace CortexEditorPerfPrivate
{
	constexpr double TransportGraceSeconds = 5.0;
	constexpr double CsvTransportGraceSeconds = 10.0;
	constexpr double CsvHardStopGraceSeconds = 5.0;
	constexpr int32 MaxResultPasses = 500;
	constexpr int32 MaxCsvColumns = 64;
	constexpr int32 MaxMemoryReportEntries = 5000;
	constexpr int32 MaxMemoryScanTop = 100;

	int32 GPerfOutputSequence = 0;
	bool bShuttingDown = false;

	FCortexCommandResult MakeInvalidField(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
	}

	FCortexCommandResult MakeInvalidOperation(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, Message);
	}

	FCortexCommandResult MakeNotAvailable(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, Message);
	}

	double Round4(double Value)
	{
		return FMath::RoundToDouble(Value * 10000.0) / 10000.0;
	}

	double PercentileNearestRank(const TArray<double>& Sorted, double P)
	{
		if (Sorted.Num() == 0)
		{
			return 0.0;
		}
		const int32 Rank = FMath::CeilToInt(P * static_cast<double>(Sorted.Num()));
		const int32 Index = FMath::Clamp(Rank - 1, 0, Sorted.Num() - 1);
		return Sorted[Index];
	}

	bool TryReadNumber(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		const FString& Expectation,
		double Min,
		double Max,
		bool bIntegerOnly,
		double& InOutValue,
		FCortexCommandResult& OutError)
	{
		if (!Params.IsValid())
		{
			return true;
		}
		const TSharedPtr<FJsonValue>* Value = Params->Values.Find(Field);
		if (Value == nullptr || !Value->IsValid() || (*Value)->IsNull())
		{
			return true;
		}
		if ((*Value)->Type != EJson::Number)
		{
			OutError = MakeInvalidField(FString::Printf(TEXT("%s must be %s"), Field, *Expectation));
			return false;
		}
		const double Number = (*Value)->AsNumber();
		if (!FMath::IsFinite(Number)
			|| Number < Min
			|| Number > Max
			|| (bIntegerOnly && Number != FMath::FloorToDouble(Number)))
		{
			OutError = MakeInvalidField(FString::Printf(TEXT("%s must be %s"), Field, *Expectation));
			return false;
		}
		InOutValue = Number;
		return true;
	}

	bool TryReadOptionalString(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		bool& bOutPresent,
		FString& OutValue,
		FCortexCommandResult& OutError)
	{
		bOutPresent = false;
		if (!Params.IsValid())
		{
			return true;
		}
		const TSharedPtr<FJsonValue>* Value = Params->Values.Find(Field);
		if (Value == nullptr || !Value->IsValid() || (*Value)->IsNull())
		{
			return true;
		}
		if ((*Value)->Type != EJson::String)
		{
			OutError = MakeInvalidField(FString::Printf(TEXT("%s must be a string"), Field));
			return false;
		}
		OutValue = (*Value)->AsString();
		bOutPresent = true;
		return true;
	}

	FString MakeDefaultOutputName(const TCHAR* Prefix, const TCHAR* Extension)
	{
		const FDateTime Now = FDateTime::Now();
		return FString::Printf(
			TEXT("%s_%s_%03d_%d%s"),
			Prefix,
			*Now.ToString(TEXT("%Y%m%d_%H%M%S")),
			Now.GetMillisecond(),
			++GPerfOutputSequence,
			Extension);
	}

	/** Resolves output_path via FCortexSafeFileContract, forcing the command's native file extension. */
	bool ResolveOutputPath(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* DefaultPrefix,
		const TCHAR* Extension,
		FCortexResolvedFilePath& OutPath,
		FCortexCommandResult& OutError)
	{
		FString RequestedPath;
		if (Params.IsValid())
		{
			const TSharedPtr<FJsonValue>* Value = Params->Values.Find(TEXT("output_path"));
			if (Value != nullptr && Value->IsValid() && !(*Value)->IsNull())
			{
				if ((*Value)->Type != EJson::String)
				{
					OutError = MakeInvalidField(TEXT("output_path must be a string"));
					return false;
				}
				RequestedPath = (*Value)->AsString();
				if (!RequestedPath.IsEmpty() && RequestedPath.TrimStartAndEnd().IsEmpty())
				{
					OutError = MakeInvalidField(TEXT("output_path must not be whitespace-only"));
					return false;
				}
			}
		}

		FString ResolvedRequest;
		if (RequestedPath.IsEmpty())
		{
			ResolvedRequest = FPaths::Combine(
				FPaths::ProjectSavedDir() / TEXT("CortexPerf"),
				MakeDefaultOutputName(DefaultPrefix, Extension));
			ResolvedRequest = FPaths::ConvertRelativePathToFull(ResolvedRequest);
			FPaths::NormalizeFilename(ResolvedRequest);
			FPaths::RemoveDuplicateSlashes(ResolvedRequest);
		}
		else
		{
			ResolvedRequest = RequestedPath.TrimStartAndEnd();
		}

		FCortexResolvedFilePath BasePath;
		FString ErrorCode;
		FString ErrorMessage;
		if (!FCortexSafeFileContract::ResolveWritePath(ResolvedRequest, BasePath, ErrorCode, ErrorMessage))
		{
			OutError = FCortexCommandRouter::Error(ErrorCode, ErrorMessage);
			return false;
		}

		const FString ExistingExtension = FPaths::GetExtension(BasePath.AbsolutePath, true);
		if (ExistingExtension.Equals(Extension, ESearchCase::IgnoreCase))
		{
			OutPath = BasePath;
			return true;
		}

		const FString WithExtension = FPaths::SetExtension(BasePath.AbsolutePath, Extension);
		if (!FCortexSafeFileContract::ResolveWritePath(WithExtension, OutPath, ErrorCode, ErrorMessage))
		{
			OutError = FCortexCommandRouter::Error(ErrorCode, ErrorMessage);
			return false;
		}
		return true;
	}

	void SplitCsvFields(const FString& Line, TArray<FString>& OutFields)
	{
		OutFields.Reset();
		FString Current;
		bool bInQuotes = false;
		for (int32 Index = 0; Index < Line.Len(); ++Index)
		{
			const TCHAR Character = Line[Index];
			if (bInQuotes)
			{
				if (Character == TEXT('"'))
				{
					if (Index + 1 < Line.Len() && Line[Index + 1] == TEXT('"'))
					{
						Current.AppendChar(TEXT('"'));
						++Index;
					}
					else
					{
						bInQuotes = false;
					}
				}
				else
				{
					Current.AppendChar(Character);
				}
			}
			else if (Character == TEXT('"') && Current.IsEmpty())
			{
				bInQuotes = true;
			}
			else if (Character == TEXT(','))
			{
				OutFields.Add(Current);
				Current.Reset();
			}
			else
			{
				Current.AppendChar(Character);
			}
		}
		OutFields.Add(Current);
	}

	bool TryParseCsvNumber(const FString& Token, double& OutValue)
	{
		const FString Trimmed = Token.TrimStartAndEnd();
		if (Trimmed.IsEmpty())
		{
			return false;
		}
		bool bHasDigit = false;
		for (const TCHAR Character : Trimmed)
		{
			const bool bDigit = Character >= TEXT('0') && Character <= TEXT('9');
			bHasDigit |= bDigit;
			if (!bDigit
				&& Character != TEXT('-')
				&& Character != TEXT('+')
				&& Character != TEXT('.')
				&& Character != TEXT('e')
				&& Character != TEXT('E'))
			{
				return false;
			}
		}
		if (!bHasDigit)
		{
			return false;
		}
		const double Value = FCString::Atod(*Trimmed);
		if (!FMath::IsFinite(Value))
		{
			return false;
		}
		OutValue = Value;
		return true;
	}
}

bool FCortexEditorPerfOps::DecodeGpuStatRecord(
	const FName& ShortName,
	const FName& GroupName,
	const FString& Description,
	FCortexGpuPassRecord& OutRecord)
{
	const FString GroupString = GroupName.ToString();
	if (!GroupString.StartsWith(TEXT("STATGROUP_"), ESearchCase::CaseSensitive))
	{
		return false;
	}
	const int32 Type = ShortName.GetNumber();
	if (Type < 0 || Type > 2)
	{
		return false;
	}

	FString Queue = GroupString;
	if (Queue.StartsWith(TEXT("STATGROUP_"), ESearchCase::CaseSensitive))
	{
		Queue.RightChopInline(10);
	}
	if (Queue.IsEmpty())
	{
		return false;
	}

	FName BaseName = ShortName;
	BaseName.SetNumber(0);
	FString Name = Description;
	Name.TrimStartAndEndInline();
	if (Name.IsEmpty())
	{
		FString Fallback = BaseName.ToString();
		if (Fallback.StartsWith(TEXT("STAT_"), ESearchCase::CaseSensitive))
		{
			Fallback.RightChopInline(5);
		}
		const FString QueuePrefix = Queue + TEXT("_");
		if (Fallback.StartsWith(QueuePrefix, ESearchCase::CaseSensitive))
		{
			Fallback.RightChopInline(QueuePrefix.Len());
		}
		Name = MoveTemp(Fallback);
	}

	OutRecord.Name = MoveTemp(Name);
	OutRecord.Queue = MoveTemp(Queue);
	OutRecord.Type = Type;
	OutRecord.ValueMs = 0.0;
	return true;
}

FCortexGpuPassAggregate FCortexEditorPerfOps::AggregateGpuPassRecords(
	const TArray<FCortexGpuPassRecord>& Records,
	int32 FrameCount)
{
	using namespace CortexEditorPerfPrivate;

	FCortexGpuPassAggregate Out;
	Out.FrameCount = FMath::Max(FrameCount, 0);
	if (Out.FrameCount == 0)
	{
		return Out;
	}

	struct FAccumulator
	{
		FString Name;
		FString Queue;
		double SumMs = 0.0;
		double MaxMs = 0.0;
	};

	TSet<FString> Queues;
	TMap<FString, FAccumulator> Accumulators;
	for (const FCortexGpuPassRecord& Record : Records)
	{
		if (!Record.Queue.IsEmpty())
		{
			Queues.Add(Record.Queue);
		}
		if (Record.Type != 0 || Record.Name.IsEmpty())
		{
			continue;
		}
		if (Record.Name.Equals(TEXT("Queue Total"), ESearchCase::IgnoreCase))
		{
			continue;
		}
		const FString Key = Record.Queue + TEXT("\x1f") + Record.Name;
		FAccumulator& Accumulator = Accumulators.FindOrAdd(Key);
		if (Accumulator.Name.IsEmpty())
		{
			Accumulator.Name = Record.Name;
			Accumulator.Queue = Record.Queue;
		}
		const double Value = FMath::IsFinite(Record.ValueMs) ? FMath::Max(0.0, Record.ValueMs) : 0.0;
		Accumulator.SumMs += Value;
		Accumulator.MaxMs = FMath::Max(Accumulator.MaxMs, Value);
	}

	Out.QueueCount = Queues.Num();
	Out.AllPasses.Reserve(Accumulators.Num());
	for (const auto& Pair : Accumulators)
	{
		FCortexGpuPassSummary Summary;
		Summary.Name = Pair.Value.Name;
		Summary.Queue = Pair.Value.Queue;
		Summary.AverageMs = Pair.Value.SumMs / static_cast<double>(Out.FrameCount);
		Summary.MaxMs = Pair.Value.MaxMs;
		Out.AllPasses.Add(MoveTemp(Summary));
	}
	Out.AllPasses.Sort([](const FCortexGpuPassSummary& A, const FCortexGpuPassSummary& B)
	{
		if (A.AverageMs != B.AverageMs)
		{
			return A.AverageMs > B.AverageMs;
		}
		if (A.MaxMs != B.MaxMs)
		{
			return A.MaxMs > B.MaxMs;
		}
		if (A.Name != B.Name)
		{
			return A.Name < B.Name;
		}
		return A.Queue < B.Queue;
	});
	return Out;
}

FCortexCsvProfileSummary FCortexEditorPerfOps::ParseCsvProfileText(const FString& CsvText, int32 MaxColumns)
{
	using namespace CortexEditorPerfPrivate;

	FCortexCsvProfileSummary Out;
	TArray<FString> Lines;
	CsvText.ParseIntoArray(Lines, TEXT("\n"), false);

	TArray<FString> Fields;
	int32 FooterIndex = INDEX_NONE;
	TArray<FString> FooterFields;
	for (int32 LineIndex = 0; LineIndex < Lines.Num(); ++LineIndex)
	{
		FString Line = Lines[LineIndex];
		Line.RemoveFromEnd(TEXT("\r"));
		if (Line.TrimStartAndEnd().IsEmpty())
		{
			continue;
		}
		SplitCsvFields(Line, Fields);
		if (Fields.Num() >= 1 && Fields[0] == TEXT("EVENTS"))
		{
			FooterIndex = LineIndex;
			FooterFields = Fields;
		}
	}
	// A capture with data has an opening header line and a footer header line; a lone header line is incomplete.
	if (FooterIndex <= 0 || FooterFields.Num() < 1)
	{
		return Out;
	}

	Out.bHasHeader = true;
	const int32 SeriesCount = FooterFields.Num() - 1;
	Out.ColumnCount = SeriesCount;
	const int32 IncludedCount = FMath::Clamp(MaxColumns, 0, SeriesCount);
	Out.bTruncated = SeriesCount > IncludedCount;

	TArray<TArray<double>> ColumnValues;
	ColumnValues.SetNum(IncludedCount);
	Out.Columns.Reserve(IncludedCount);
	for (int32 ColumnIndex = 0; ColumnIndex < IncludedCount; ++ColumnIndex)
	{
		FCortexCsvColumnSummary Column;
		Column.Name = FooterFields[ColumnIndex + 1];
		Out.Columns.Add(MoveTemp(Column));
	}

	for (int32 LineIndex = 0; LineIndex < FooterIndex; ++LineIndex)
	{
		FString Line = Lines[LineIndex];
		Line.RemoveFromEnd(TEXT("\r"));
		if (Line.TrimStartAndEnd().IsEmpty())
		{
			continue;
		}
		SplitCsvFields(Line, Fields);
		if (Fields.Num() == 0 || Fields[0].StartsWith(TEXT("[")))
		{
			continue;
		}
		if (Fields[0] == TEXT("EVENTS"))
		{
			continue;
		}
		++Out.RowCount;
		for (int32 ColumnIndex = 0; ColumnIndex < IncludedCount; ++ColumnIndex)
		{
			const int32 FieldIndex = ColumnIndex + 1;
			if (!Fields.IsValidIndex(FieldIndex))
			{
				continue;
			}
			double Value = 0.0;
			if (TryParseCsvNumber(Fields[FieldIndex], Value))
			{
				ColumnValues[ColumnIndex].Add(Value);
			}
		}
	}

	for (int32 ColumnIndex = 0; ColumnIndex < IncludedCount; ++ColumnIndex)
	{
		const TArray<double>& Values = ColumnValues[ColumnIndex];
		FCortexCsvColumnSummary& Column = Out.Columns[ColumnIndex];
		if (Values.Num() == 0)
		{
			continue;
		}
		double Sum = 0.0;
		double Max = Values[0];
		for (const double Value : Values)
		{
			Sum += Value;
			Max = FMath::Max(Max, Value);
		}
		TArray<double> Sorted = Values;
		Sorted.Sort();
		Column.bHasValues = true;
		Column.Average = Sum / static_cast<double>(Values.Num());
		Column.Max = Max;
		Column.P95 = PercentileNearestRank(Sorted, 0.95);
	}
	return Out;
}

namespace CortexEditorPerfPrivate
{
	// ---------------------------------------------------------------------------------------------
	// Frame timing capture
	// ---------------------------------------------------------------------------------------------

	struct FFrameTimingParams
	{
		int32 Frames = 60;
		FString Source = TEXT("auto");
		double TimeoutSeconds = 30.0;
	};

	struct FFrameTimingCapture : public TSharedFromThis<FFrameTimingCapture>
	{
		FFrameTimingParams Params;
		FDeferredResponseCallback Callback;
		FString ResolvedSource;
		TWeakObjectPtr<UWorld> RequiredPieWorld;
		FTSTicker::FDelegateHandle TickerHandle;
		double StartSeconds = 0.0;
		double LastTickSeconds = 0.0;
		double DeadlineSeconds = 0.0;
		bool bAnchored = false;
		bool bCompleted = false;
		bool bInTick = false;
		TArray<double> FrameMs;
		TArray<double> GameMs;
		TArray<double> RenderMs;
		TArray<double> GpuMs;

		void Start()
		{
			StartSeconds = FPlatformTime::Seconds();
			DeadlineSeconds = StartSeconds + Params.TimeoutSeconds;
			LastTickSeconds = StartSeconds;
			const TSharedRef<FFrameTimingCapture> Self = AsShared();
			TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
				FTickerDelegate::CreateLambda([Self](float DeltaTime)
				{
					(void)DeltaTime;
					return Self->Tick();
				}),
				0.0f);
		}

		bool Tick()
		{
			bInTick = true;
			const bool bKeep = TickInternal();
			bInTick = false;
			if (!bKeep)
			{
				TickerHandle.Reset();
			}
			return bKeep;
		}

		bool TickInternal();
		void Complete(FCortexCommandResult Result);
		void AbortForShutdown();
	};

	TSharedPtr<FFrameTimingCapture> GActiveFrameTiming;

	TSharedPtr<FJsonObject> MakeAvgMaxJson(const TArray<double>& Values, bool& bOutValid)
	{
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		bOutValid = Values.Num() > 0;
		if (!bOutValid)
		{
			Json->SetNumberField(TEXT("avg"), 0.0);
			Json->SetNumberField(TEXT("max"), 0.0);
			return Json;
		}
		double Sum = 0.0;
		double Max = Values[0];
		for (const double Value : Values)
		{
			Sum += Value;
			Max = FMath::Max(Max, Value);
		}
		Json->SetNumberField(TEXT("avg"), Round4(Sum / static_cast<double>(Values.Num())));
		Json->SetNumberField(TEXT("max"), Round4(Max));
		return Json;
	}

	bool FFrameTimingCapture::TickInternal()
	{
		if (bCompleted)
		{
			return false;
		}
		const double Now = FPlatformTime::Seconds();

		if (ResolvedSource == TEXT("pie"))
		{
			UWorld* PieWorld = FCortexPIEUtils::GetPIEWorld();
			if (PieWorld == nullptr || !RequiredPieWorld.IsValid() || PieWorld != RequiredPieWorld.Get())
			{
				Complete(FCortexCommandRouter::Error(
					CortexErrorCodes::PIETerminated,
					TEXT("PIE terminated during editor.get_frame_timing")));
				return false;
			}
		}

		if (!bAnchored)
		{
			bAnchored = true;
			LastTickSeconds = Now;
			return true;
		}

		if (Now > DeadlineSeconds)
		{
			FCortexCommandResult Timeout = FCortexCommandRouter::Error(
				CortexErrorCodes::Timeout,
				FString::Printf(
					TEXT("Frame timing collected %d of %d frames within %.1f seconds."),
					FrameMs.Num(), Params.Frames, Params.TimeoutSeconds));
			Timeout.AddContext(TEXT("frames_captured"), FrameMs.Num());
			Timeout.AddContext(TEXT("frames_requested"), Params.Frames);
			Complete(MoveTemp(Timeout));
			return false;
		}

		FrameMs.Add(FMath::Max(0.0, (Now - LastTickSeconds) * 1000.0));
		LastTickSeconds = Now;
		const double GameSampleMs = FPlatformTime::ToMilliseconds(GGameThreadTime);
		const double RenderSampleMs = FPlatformTime::ToMilliseconds(GRenderThreadTime);
		const double GpuFrameMs = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles(0));
		GameMs.Add(FMath::Max(0.0, GameSampleMs));
		RenderMs.Add(FMath::Max(0.0, RenderSampleMs));
		GpuMs.Add(FMath::Max(0.0, GpuFrameMs));

		if (FrameMs.Num() < Params.Frames)
		{
			return true;
		}

		TArray<double> SortedFrameMs = FrameMs;
		SortedFrameMs.Sort();
		double Sum = 0.0;
		for (const double Value : SortedFrameMs)
		{
			Sum += Value;
		}
		const double Average = Sum / static_cast<double>(SortedFrameMs.Num());
		const double Minimum = SortedFrameMs[0];
		const double Maximum = SortedFrameMs.Last();

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("source"), ResolvedSource);
		Data->SetNumberField(TEXT("frame_count"), FrameMs.Num());

		TSharedPtr<FJsonObject> FrameTime = MakeShared<FJsonObject>();
		FrameTime->SetNumberField(TEXT("avg"), Round4(Average));
		FrameTime->SetNumberField(TEXT("min"), Round4(Minimum));
		FrameTime->SetNumberField(TEXT("p50"), Round4(PercentileNearestRank(SortedFrameMs, 0.50)));
		FrameTime->SetNumberField(TEXT("p95"), Round4(PercentileNearestRank(SortedFrameMs, 0.95)));
		FrameTime->SetNumberField(TEXT("p99"), Round4(PercentileNearestRank(SortedFrameMs, 0.99)));
		FrameTime->SetNumberField(TEXT("max"), Round4(Maximum));
		Data->SetObjectField(TEXT("frame_time_ms"), FrameTime);

		TSharedPtr<FJsonObject> Fps = MakeShared<FJsonObject>();
		Fps->SetNumberField(TEXT("avg"), Average > 0.0 ? Round4(1000.0 / Average) : 0.0);
		Fps->SetNumberField(TEXT("min"), Maximum > 0.0 ? Round4(1000.0 / Maximum) : 0.0);
		Data->SetObjectField(TEXT("fps"), Fps);

		bool bGameValid = false;
		bool bRenderValid = false;
		Data->SetObjectField(TEXT("game_thread_ms"), MakeAvgMaxJson(GameMs, bGameValid));
		Data->SetObjectField(TEXT("render_thread_ms"), MakeAvgMaxJson(RenderMs, bRenderValid));
		bool bAnyGpu = false;
		for (const double GpuValue : GpuMs)
		{
			bAnyGpu |= GpuValue > 0.0;
		}
		if (bAnyGpu)
		{
			bool bGpuValid = false;
			Data->SetObjectField(TEXT("gpu_ms"), MakeAvgMaxJson(GpuMs, bGpuValid));
		}

		TArray<int32> WorstOrder;
		WorstOrder.Reserve(FrameMs.Num());
		for (int32 Index = 0; Index < FrameMs.Num(); ++Index)
		{
			WorstOrder.Add(Index);
		}
		WorstOrder.Sort([this](const int32 A, const int32 B)
		{
			if (FrameMs[A] != FrameMs[B])
			{
				return FrameMs[A] > FrameMs[B];
			}
			return A < B;
		});
		TArray<TSharedPtr<FJsonValue>> WorstFrames;
		const int32 WorstCount = FMath::Min(5, WorstOrder.Num());
		for (int32 Index = 0; Index < WorstCount; ++Index)
		{
			const int32 FrameIndex = WorstOrder[Index];
			TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetNumberField(TEXT("frame_index"), FrameIndex);
			Entry->SetNumberField(TEXT("ms"), Round4(FrameMs[FrameIndex]));
			WorstFrames.Add(MakeShared<FJsonValueObject>(Entry));
		}
		Data->SetArrayField(TEXT("worst_frames"), WorstFrames);
		Data->SetNumberField(TEXT("elapsed_seconds"), Round4(Now - StartSeconds));

		Complete(FCortexCommandRouter::Success(Data));
		return false;
	}

	void FFrameTimingCapture::Complete(FCortexCommandResult Result)
	{
		if (bCompleted)
		{
			return;
		}
		bCompleted = true;
		if (GActiveFrameTiming.Get() == this)
		{
			GActiveFrameTiming.Reset();
		}
		if (!bInTick && TickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
			TickerHandle.Reset();
		}
		FDeferredResponseCallback Local = MoveTemp(Callback);
		Callback = nullptr;
		if (Local)
		{
			Local(MoveTemp(Result));
		}
	}

	void FFrameTimingCapture::AbortForShutdown()
	{
		if (bCompleted)
		{
			return;
		}
		if (TickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
			TickerHandle.Reset();
		}
		Complete(FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotAvailable,
			TEXT("Frame timing capture cancelled: the CortexEditor module is shutting down")));
	}

	// ---------------------------------------------------------------------------------------------
	// CSV profile capture
	// ---------------------------------------------------------------------------------------------

#if CSV_PROFILER
	struct FCsvRestoreEntry
	{
		uint32 CategoryIndex = 0;
	};

	struct FCsvProfileCapture : public TSharedFromThis<FCsvProfileCapture>
	{
		FDeferredResponseCallback Callback;
		FTSTicker::FDelegateHandle TickerHandle;
		FCsvProfiler* Profiler = nullptr;
		FString ExpectedPath;
		FString ActualPath;
		TArray<FCsvRestoreEntry> Restores;
		TSharedFuture<FString> EndFuture;
		bool bEndFutureValid = false;
		bool bEngineStarted = false;
		bool bStopRequested = false;
		bool bTimedOut = false;
		bool bCategoriesRestored = false;
		bool bCompleted = false;
		bool bInTick = false;
		int32 StartQueuedTicks = 0;
		double StartSeconds = 0.0;
		double Seconds = 2.0;
		double TimeoutSeconds = 30.0;
		double DeadlineSeconds = 0.0;
		double HardStopDeadlineSeconds = 0.0;

		void Start();
		bool Tick();
		bool TickInternal();
		void RequestStop();
		void RestoreCategories();
		void Complete(FCortexCommandResult Result);
		void AbortForShutdown();
	};

	TSharedPtr<FCsvProfileCapture> GActiveCsvCapture;

	void FCsvProfileCapture::Start()
	{
		StartSeconds = FPlatformTime::Seconds();
		DeadlineSeconds = StartSeconds + TimeoutSeconds;
		const TSharedRef<FCsvProfileCapture> Self = AsShared();
		TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateLambda([Self](float DeltaTime)
			{
				(void)DeltaTime;
				return Self->Tick();
			}),
			0.0f);
	}

	bool FCsvProfileCapture::Tick()
	{
		bInTick = true;
		const bool bKeep = TickInternal();
		bInTick = false;
		if (!bKeep)
		{
			TickerHandle.Reset();
		}
		return bKeep;
	}

	void FCsvProfileCapture::RestoreCategories()
	{
		if (bCategoriesRestored)
		{
			return;
		}
		bCategoriesRestored = true;
		if (Profiler != nullptr)
		{
			for (const FCsvRestoreEntry& Entry : Restores)
			{
				Profiler->EnableCategoryByIndex(Entry.CategoryIndex, false);
			}
		}
		Restores.Reset();
	}

	void FCsvProfileCapture::RequestStop()
	{
		if (bStopRequested)
		{
			return;
		}
		bStopRequested = true;
		if (Profiler != nullptr && Profiler->IsCapturing())
		{
			EndFuture = Profiler->EndCapture();
			bEndFutureValid = EndFuture.IsValid();
		}
	}

	bool FCsvProfileCapture::TickInternal()
	{
		if (bCompleted || Profiler == nullptr)
		{
			return false;
		}
		const double Now = FPlatformTime::Seconds();

		if (!bEngineStarted)
		{
			const FString CurrentPath = Profiler->GetOutputFilename();
			if (Profiler->IsCapturing())
			{
				if (FCortexSafeFileContract::AreSameCanonicalFile(CurrentPath, ExpectedPath))
				{
					bEngineStarted = true;
				}
				else
				{
					// Another capture owns the profiler. Our queued Start (if any) is dropped when the
					// engine processes it while that capture is active; give it a few frames before failing.
					++StartQueuedTicks;
					if (Now >= DeadlineSeconds)
					{
						bTimedOut = true;
					}
					if (StartQueuedTicks >= 3 && !Profiler->IsWritingFile() && !Profiler->IsEndCapturePending())
					{
						RestoreCategories();
						Complete(MakeInvalidOperation(FString::Printf(
							TEXT("CSV profiler is capturing a different file: %s"), *CurrentPath)));
						return false;
					}
					return true;
				}
			}
			else if (Profiler->IsWritingFile() || Profiler->IsEndCapturePending())
			{
				// Another CSV write/finalize state is in progress and keeps the profiler from consuming our
				// queued Start. Wait for it to clear so the Start applies (and is then stopped if timed out)
				// instead of leaving a queued Start that would begin an uncancelled capture later.
				if (Now >= DeadlineSeconds)
				{
					bTimedOut = true;
				}
				return true;
			}
			else if (!CurrentPath.IsEmpty() && FCortexSafeFileContract::AreSameCanonicalFile(CurrentPath, ExpectedPath))
			{
				// BeginCapture was consumed for our path and the engine did not end up capturing (the file
				// writer failed, or the capture ended externally); no capture is left running.
				RestoreCategories();
				if (bTimedOut || Now >= DeadlineSeconds)
				{
					FCortexCommandResult Timeout = FCortexCommandRouter::Error(
						CortexErrorCodes::Timeout,
						FString::Printf(
							TEXT("CSV profile did not start within %.1f seconds."),
							TimeoutSeconds));
					Timeout.AddContext(TEXT("output_path"), ExpectedPath);
					Complete(MoveTemp(Timeout));
				}
				else
				{
					Complete(FCortexCommandRouter::Error(
						CortexErrorCodes::SaveFailed,
						TEXT("CSV profiler did not start the capture (the engine may have failed to create the output file; see LogCsvProfiler)")));
				}
				return false;
			}
			else
			{
				// Either no Start has been processed yet (OutputFilename empty) or another capture's
				// OutputFilename has not been cleared yet. Keep ownership until our Start applies or fails;
				// never return while a queued Start could later begin an uncancelled capture.
				if (!CurrentPath.IsEmpty())
				{
					++StartQueuedTicks;
					if (StartQueuedTicks >= 3)
					{
						RestoreCategories();
						if (Now >= DeadlineSeconds)
						{
							bTimedOut = true;
						}
						if (bTimedOut)
						{
							FCortexCommandResult Timeout = FCortexCommandRouter::Error(
								CortexErrorCodes::Timeout,
								FString::Printf(
									TEXT("CSV profile did not start within %.1f seconds."),
									TimeoutSeconds));
							Timeout.AddContext(TEXT("output_path"), ExpectedPath);
							Complete(MoveTemp(Timeout));
						}
						else
						{
							Complete(MakeInvalidOperation(FString::Printf(
								TEXT("CSV profiler processed a different output path: %s"), *CurrentPath)));
						}
						return false;
					}
				}
				if (Now >= DeadlineSeconds)
				{
					bTimedOut = true;
				}
				return true;
			}
		}

		// Engine capture is (or was) started and owned.
		if (!Profiler->IsCapturing() && !bStopRequested)
		{
			RestoreCategories();
			Complete(MakeInvalidOperation(TEXT("CSV capture stopped outside Cortex before it was requested to end")));
			return false;
		}

		if (!bStopRequested)
		{
			if (Now >= DeadlineSeconds)
			{
				bTimedOut = true;
				HardStopDeadlineSeconds = Now + CsvHardStopGraceSeconds;
				RequestStop();
			}
			else if (Now - StartSeconds >= Seconds)
			{
				RequestStop();
			}
		}

		if (bStopRequested)
		{
			if (!bEndFutureValid && !Profiler->IsCapturing() && !Profiler->IsWritingFile() && !Profiler->IsEndCapturePending())
			{
				RestoreCategories();
				Complete(FCortexCommandRouter::Error(
					CortexErrorCodes::SaveFailed,
					TEXT("CSV profiler did not accept the stop request or produced no completion handle")));
				return false;
			}

			if (bEndFutureValid && EndFuture.IsReady())
			{
				const FString FileName = EndFuture.Get();
				RestoreCategories();
				if (FileName.IsEmpty())
				{
					Complete(FCortexCommandRouter::Error(
						CortexErrorCodes::SaveFailed,
						TEXT("CSV profiler finished without an output filename")));
					return false;
				}
				ActualPath = FileName;
				if (bTimedOut)
				{
					FCortexCommandResult Timeout = FCortexCommandRouter::Error(
						CortexErrorCodes::Timeout,
						FString::Printf(
							TEXT("CSV profile exceeded its %.1f second deadline before %.1f seconds of capture completed."),
							TimeoutSeconds, Seconds));
					Timeout.AddContext(TEXT("output_path"), ActualPath);
					Complete(MoveTemp(Timeout));
					return false;
				}

				FCortexResolvedFilePath ReadPath;
				FString ErrorCode;
				FString ErrorMessage;
				if (!FCortexSafeFileContract::ResolveReadPath(ActualPath, ReadPath, ErrorCode, ErrorMessage))
				{
					Complete(FCortexCommandRouter::Error(ErrorCode, ErrorMessage));
					return false;
				}
				FString CsvText;
				if (!FCortexSafeFileContract::ReadTextFile(ReadPath, CsvText, ErrorCode, ErrorMessage))
				{
					Complete(FCortexCommandRouter::Error(ErrorCode, ErrorMessage));
					return false;
				}
				const FCortexCsvProfileSummary Summary = FCortexEditorPerfOps::ParseCsvProfileText(CsvText, MaxCsvColumns);
				if (!Summary.bHasHeader)
				{
					Complete(MakeInvalidOperation(TEXT("CSV output did not contain a complete EVENTS header row")));
					return false;
				}

				TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
				Data->SetStringField(TEXT("output_path"), ActualPath);
				Data->SetNumberField(TEXT("row_count"), Summary.RowCount);
				Data->SetNumberField(TEXT("column_count"), Summary.ColumnCount);
				Data->SetBoolField(TEXT("truncated"), Summary.bTruncated);
				Data->SetNumberField(TEXT("duration_seconds"), Round4(Now - StartSeconds));

				TArray<TSharedPtr<FJsonValue>> ColumnsJson;
				TSharedPtr<FJsonObject> SummaryJson = MakeShared<FJsonObject>();
				for (const FCortexCsvColumnSummary& Column : Summary.Columns)
				{
					ColumnsJson.Add(MakeShared<FJsonValueString>(Column.Name));
					if (Column.bHasValues)
					{
						TSharedPtr<FJsonObject> ColumnJson = MakeShared<FJsonObject>();
						ColumnJson->SetNumberField(TEXT("avg"), Round4(Column.Average));
						ColumnJson->SetNumberField(TEXT("max"), Round4(Column.Max));
						ColumnJson->SetNumberField(TEXT("p95"), Round4(Column.P95));
						SummaryJson->SetObjectField(Column.Name, ColumnJson);
					}
				}
				Data->SetArrayField(TEXT("columns"), ColumnsJson);
				Data->SetObjectField(TEXT("summary"), SummaryJson);
				Complete(FCortexCommandRouter::Success(Data));
				return false;
			}

			if (Now >= DeadlineSeconds && !bTimedOut)
			{
				bTimedOut = true;
				HardStopDeadlineSeconds = Now + CsvHardStopGraceSeconds;
			}
			if (bTimedOut && HardStopDeadlineSeconds > 0.0 && Now >= HardStopDeadlineSeconds)
			{
				RestoreCategories();
				FCortexCommandResult Timeout = FCortexCommandRouter::Error(
					CortexErrorCodes::Timeout,
					TEXT("CSV profile deadline expired while waiting for the engine to finalize the capture file"));
				Timeout.AddContext(TEXT("output_path"), ActualPath.IsEmpty() ? ExpectedPath : ActualPath);
				Complete(MoveTemp(Timeout));
				return false;
			}
		}
		return true;
	}

	void FCsvProfileCapture::Complete(FCortexCommandResult Result)
	{
		if (bCompleted)
		{
			return;
		}
		bCompleted = true;
		RestoreCategories();
		if (GActiveCsvCapture.Get() == this)
		{
			GActiveCsvCapture.Reset();
		}
		if (!bInTick && TickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
			TickerHandle.Reset();
		}
		FDeferredResponseCallback Local = MoveTemp(Callback);
		Callback = nullptr;
		if (Local)
		{
			Local(MoveTemp(Result));
		}
	}

	void FCsvProfileCapture::AbortForShutdown()
	{
		if (bCompleted)
		{
			return;
		}
		RestoreCategories();
		if (Profiler != nullptr && Profiler->IsCapturing() && !bStopRequested
			&& FCortexSafeFileContract::AreSameCanonicalFile(Profiler->GetOutputFilename(), ExpectedPath))
		{
			Profiler->EndCapture();
			bStopRequested = true;
		}
		if (TickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
			TickerHandle.Reset();
		}
		Complete(FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotAvailable,
			TEXT("CSV profile cancelled: the CortexEditor module is shutting down")));
	}
#endif // CSV_PROFILER

	// ---------------------------------------------------------------------------------------------
	// Owned trace state and trace stop capture
	// ---------------------------------------------------------------------------------------------

	struct FOwnedTraceState
	{
		FString TraceId;
		FString Path;
		FString PreviousChannels;
		double StartSeconds = 0.0;
	};

	TSharedPtr<FOwnedTraceState> GOwnedTrace;

	FString SnapshotActiveTraceChannels()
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

	void RestoreTraceChannels(const FString& PreviousChannels)
	{
		FTraceAuxiliary::DisableChannels(nullptr);
		if (!PreviousChannels.IsEmpty())
		{
			FTraceAuxiliary::EnableChannels(*PreviousChannels);
		}
	}

	bool IsValidTraceChannelToken(const FString& Token)
	{
		if (Token.IsEmpty() || Token.Len() > 64)
		{
			return false;
		}
		for (const TCHAR Character : Token)
		{
			const bool bAlpha = (Character >= TEXT('a') && Character <= TEXT('z'))
				|| (Character >= TEXT('A') && Character <= TEXT('Z'));
			const bool bDigit = Character >= TEXT('0') && Character <= TEXT('9');
			if (!bAlpha && !bDigit && Character != TEXT('_'))
			{
				return false;
			}
		}
		return true;
	}

	struct FTraceStopCapture : public TSharedFromThis<FTraceStopCapture>
	{
		FString TraceId;
		FString Path;
		FString PreviousChannels;
		double StartSeconds = 0.0;
		double StopSeconds = 0.0;
		double DeadlineSeconds = 0.0;
		FDeferredResponseCallback Callback;
		FTSTicker::FDelegateHandle TickerHandle;
		bool bStopSucceeded = false;
		bool bChannelsRestored = false;
		bool bCompleted = false;
		bool bInTick = false;
		int64 LastSizeBytes = -1;
		int32 StableSizeTicks = 0;

		void Start();
		bool Tick();
		bool TickInternal();
		void RestoreChannels();
		void ClearOwnedTraceIfMatches();
		void Complete(FCortexCommandResult Result);
		void AbortForShutdown();
	};

	TSharedPtr<FTraceStopCapture> GActiveTraceStop;

	void FTraceStopCapture::Start()
	{
		DeadlineSeconds = FPlatformTime::Seconds() + FMath::Max(0.0, DeadlineSeconds);
		const TSharedRef<FTraceStopCapture> Self = AsShared();
		TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateLambda([Self](float DeltaTime)
			{
				(void)DeltaTime;
				return Self->Tick();
			}),
			0.0f);
	}

	bool FTraceStopCapture::Tick()
	{
		bInTick = true;
		const bool bKeep = TickInternal();
		bInTick = false;
		if (!bKeep)
		{
			TickerHandle.Reset();
		}
		return bKeep;
	}

	void FTraceStopCapture::RestoreChannels()
	{
		if (bChannelsRestored)
		{
			return;
		}
		bChannelsRestored = true;
		RestoreTraceChannels(PreviousChannels);
	}

	void FTraceStopCapture::ClearOwnedTraceIfMatches()
	{
		if (GOwnedTrace.IsValid() && GOwnedTrace->TraceId == TraceId)
		{
			GOwnedTrace.Reset();
		}
	}

	bool FTraceStopCapture::TickInternal()
	{
		if (bCompleted)
		{
			return false;
		}
		const double Now = FPlatformTime::Seconds();

		if (!bStopSucceeded)
		{
			const bool bConnected = FTraceAuxiliary::IsConnected();
			const FString CurrentDest = FTraceAuxiliary::GetTraceDestinationString();
			if (!bConnected || CurrentDest != Path)
			{
				RestoreChannels();
				ClearOwnedTraceIfMatches();
				Complete(MakeInvalidOperation(TEXT("The Cortex-owned trace is no longer active or was replaced")));
				return false;
			}
			if (FTraceAuxiliary::Stop())
			{
				bStopSucceeded = true;
				StopSeconds = Now;
				RestoreChannels();
			}
			else if (Now >= DeadlineSeconds)
			{
				// Last attempt; the start may still have been pending.
				FTraceAuxiliary::Stop();
				RestoreChannels();
				ClearOwnedTraceIfMatches();
				FCortexCommandResult Timeout = FCortexCommandRouter::Error(
					CortexErrorCodes::Timeout,
					TEXT("Trace stop was not confirmed before the deadline; the engine still reports the trace as pending/active"));
				Timeout.AddContext(TEXT("path"), Path);
				Complete(MoveTemp(Timeout));
				return false;
			}
			else
			{
				return true;
			}
		}

		if (bStopSucceeded)
		{
			if (FTraceAuxiliary::IsConnected())
			{
				if (Now >= DeadlineSeconds)
				{
					RestoreChannels();
					ClearOwnedTraceIfMatches();
					FCortexCommandResult Timeout = FCortexCommandRouter::Error(
						CortexErrorCodes::Timeout,
						TEXT("Trace did not close before the deadline"));
					Timeout.AddContext(TEXT("path"), Path);
					Complete(MoveTemp(Timeout));
					return false;
				}
				return true;
			}

			const int64 SizeBytes = IFileManager::Get().FileSize(*Path);
			if (SizeBytes > 0)
			{
				if (SizeBytes == LastSizeBytes)
				{
					++StableSizeTicks;
				}
				else
				{
					LastSizeBytes = SizeBytes;
					StableSizeTicks = 1;
				}
				if (StableSizeTicks >= 2)
				{
					RestoreChannels();
					TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
					Data->SetStringField(TEXT("trace_id"), TraceId);
					Data->SetStringField(TEXT("path"), Path);
					Data->SetNumberField(TEXT("size_bytes"), static_cast<double>(SizeBytes));
					Data->SetNumberField(TEXT("duration_seconds"), Round4(FMath::Max(StopSeconds - StartSeconds, 0.0001)));
					ClearOwnedTraceIfMatches();
					Complete(FCortexCommandRouter::Success(Data));
					return false;
				}
			}

			if (Now >= DeadlineSeconds)
			{
				RestoreChannels();
				ClearOwnedTraceIfMatches();
				FCortexCommandResult Timeout = FCortexCommandRouter::Error(
					CortexErrorCodes::Timeout,
					SizeBytes > 0
						? TEXT("Trace file did not stabilize before the deadline")
						: TEXT("Trace stopped but produced no output file before the deadline"));
				Timeout.AddContext(TEXT("path"), Path);
				Complete(MoveTemp(Timeout));
				return false;
			}
			return true;
		}
		return true;
	}

	void FTraceStopCapture::Complete(FCortexCommandResult Result)
	{
		if (bCompleted)
		{
			return;
		}
		bCompleted = true;
		RestoreChannels();
		if (GActiveTraceStop.Get() == this)
		{
			GActiveTraceStop.Reset();
		}
		if (!bInTick && TickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
			TickerHandle.Reset();
		}
		FDeferredResponseCallback Local = MoveTemp(Callback);
		Callback = nullptr;
		if (Local)
		{
			Local(MoveTemp(Result));
		}
	}

	void FTraceStopCapture::AbortForShutdown()
	{
		if (bCompleted)
		{
			return;
		}
		if (!bStopSucceeded)
		{
			for (int32 Attempt = 0; Attempt < 100 && FTraceAuxiliary::IsConnected(); ++Attempt)
			{
				if (FTraceAuxiliary::Stop())
				{
					bStopSucceeded = true;
					StopSeconds = FPlatformTime::Seconds();
					break;
				}
				FPlatformProcess::Sleep(0.01f);
			}
		}
		RestoreChannels();
		ClearOwnedTraceIfMatches();
		if (TickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
			TickerHandle.Reset();
		}
		Complete(FCortexCommandRouter::Error(
			CortexErrorCodes::EditorNotAvailable,
			TEXT("Trace stop cancelled: the CortexEditor module is shutting down")));
	}

	// ---------------------------------------------------------------------------------------------
	// GPU capture (stats pipe)
	// ---------------------------------------------------------------------------------------------

#if STATS
	struct FGpuCaptureParams
	{
		int32 Frames = 30;
		FString Passes = TEXT("top");
		int32 TopN = 20;
		double TimeoutSeconds = 30.0;
		FCortexResolvedFilePath OutputPath;
		bool bHasOutputPath = false;
	};

	struct FGpuMailboxResult
	{
		FString Refusal;
		int32 FrameCount = 0;
		int32 QueueCount = 0;
		TArray<FCortexGpuPassSummary> AllPasses;
	};

	class FGpuCapture;
	TSharedPtr<FGpuCapture, ESPMode::ThreadSafe> GActiveGpuCapture;

	class FGpuCapture : public TSharedFromThis<FGpuCapture, ESPMode::ThreadSafe>
	{
	public:
		FGpuCapture(const FGpuCaptureParams& InParams, FDeferredResponseCallback InCallback)
			: Params(InParams)
			, Callback(MoveTemp(InCallback))
		{
		}

		void Start()
		{
			check(IsInGameThread());
			const TSharedRef<FGpuCapture, ESPMode::ThreadSafe> Self = AsShared();
			DeadlineSeconds = FPlatformTime::Seconds() + Params.TimeoutSeconds;
			GActiveGpuCapture = Self;
			bPipeEverUsed = true;
			GStatsPipe.Launch(TEXT("CortexPerfGpuBegin"), [Self]()
			{
				Self->BeginOnStatsPipe();
			});
			TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
				FTickerDelegate::CreateLambda([Self](float DeltaTime)
				{
					(void)DeltaTime;
					return Self->TickOnGameThread();
				}),
				0.0f);
		}

		void AbortForShutdown()
		{
			check(IsInGameThread());
			if (bCompleted)
			{
				return;
			}
			if (TickerHandle.IsValid())
			{
				FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
				TickerHandle.Reset();
			}
			RequestEndOnStatsPipe();
			Complete(FCortexCommandRouter::Error(
				CortexErrorCodes::EditorNotAvailable,
				TEXT("Stats capture cancelled: the CortexEditor module is shutting down")));
		}

	private:
		const FGpuCaptureParams Params;
		FDeferredResponseCallback Callback;
		bool bCompleted = false;
		bool bInTick = false;
		double DeadlineSeconds = 0.0;
		FTSTicker::FDelegateHandle TickerHandle;
		FCriticalSection MailboxLock;
		TOptional<FGpuMailboxResult> Mailbox;
		std::atomic<int32> FramesCaptured{ 0 };
		std::atomic<int32> State{ 0 };
		std::atomic<bool> bUnsubscribeAck{ false };

		// Stats pipe only.
		TArray<FCortexGpuPassRecord> Records;
		FDelegateHandle Handle;
		bool bSubscribed = false;
		int32 NumFrames = 0;

		enum ECaptureState : int32
		{
			Capturing = 0,
			NthFrameClaimed = 1,
			TimedOut = 2,
		};

		void BeginOnStatsPipe()
		{
			FStatsThreadState& Stats = FStatsThreadState::GetLocalState();
			if (Stats.NewRawStatPacket.IsBound())
			{
				FGpuMailboxResult Refused;
				Refused.Refusal = TEXT("Stats raw-stats mode is active (stat dumpspam), which delivers raw packets instead of frames, so GPU pass stats cannot be captured. Stop it first (stat dumpspam -stop)");
				FScopeLock Lock(&MailboxLock);
				Mailbox = MoveTemp(Refused);
				return;
			}
			if (State.load(std::memory_order_acquire) != Capturing)
			{
				return;
			}
			FThreadStats::PrimaryEnableAdd();
			Handle = Stats.NewFrameDelegate.AddRaw(this, &FGpuCapture::OnNewFrame);
			bSubscribed = true;
		}

		void EndOnStatsPipe()
		{
			if (!bSubscribed)
			{
				return;
			}
			bSubscribed = false;
			FStatsThreadState::GetLocalState().NewFrameDelegate.Remove(Handle);
			Handle.Reset();
			FThreadStats::PrimaryEnableSubtract();
			Records.Empty();
		}

		void OnNewFrame(int64 TargetFrame)
		{
			if (!bSubscribed)
			{
				return;
			}
			const double ArrivalSeconds = FPlatformTime::Seconds();
			const TSharedRef<FGpuCapture, ESPMode::ThreadSafe> Pin = AsShared();

			if (State.load(std::memory_order_acquire) != Capturing)
			{
				EndOnStatsPipe();
				return;
			}

			const bool bLastFrame = (NumFrames + 1) >= Params.Frames;
			if (bLastFrame)
			{
				int32 Expected = Capturing;
				if (ArrivalSeconds > DeadlineSeconds
					|| !State.compare_exchange_strong(Expected, NthFrameClaimed, std::memory_order_acq_rel))
				{
					EndOnStatsPipe();
					return;
				}
			}

			FStatsThreadState& Stats = FStatsThreadState::GetLocalState();
			FRawStatStackNode FrameRoot;
			TArray<FStatMessage> NonStackStats;
			Stats.UncondenseStackStats(TargetFrame, FrameRoot, nullptr, &NonStackStats);
			for (const FStatMessage& Message : NonStackStats)
			{
				if (!Message.NameAndInfo.GetFlag(EStatMetaFlags::IsGPU))
				{
					continue;
				}
				if (Message.NameAndInfo.GetField<EStatDataType>() != EStatDataType::ST_double)
				{
					continue;
				}
				if (Message.NameAndInfo.GetField<EStatOperation>() != EStatOperation::Set)
				{
					continue;
				}
				FCortexGpuPassRecord Record;
				if (!FCortexEditorPerfOps::DecodeGpuStatRecord(
						Message.NameAndInfo.GetShortName(),
						Message.NameAndInfo.GetGroupName(),
						Message.NameAndInfo.GetDescription(),
						Record))
				{
					continue;
				}
				Record.ValueMs = Message.GetValue_double();
				Records.Add(MoveTemp(Record));
			}

			++NumFrames;
			FramesCaptured.store(NumFrames, std::memory_order_relaxed);

			if (bLastFrame)
			{
				FGpuMailboxResult Result;
				Result.FrameCount = NumFrames;
				const FCortexGpuPassAggregate Aggregate = FCortexEditorPerfOps::AggregateGpuPassRecords(Records, NumFrames);
				Result.QueueCount = Aggregate.QueueCount;
				Result.AllPasses = Aggregate.AllPasses;
				EndOnStatsPipe();
				FScopeLock Lock(&MailboxLock);
				Mailbox = MoveTemp(Result);
			}
		}

		void RequestEndOnStatsPipe()
		{
			const TSharedRef<FGpuCapture, ESPMode::ThreadSafe> Self = AsShared();
			GStatsPipe.Launch(TEXT("CortexPerfGpuEnd"), [Self]()
			{
				Self->EndOnStatsPipe();
				Self->bUnsubscribeAck.store(true, std::memory_order_release);
			});
		}

		bool TickOnGameThread()
		{
			if (bCompleted)
			{
				return false;
			}
			bInTick = true;
			const bool bKeep = TickInternal();
			bInTick = false;
			if (!bKeep)
			{
				TickerHandle.Reset();
			}
			return bKeep;
		}

		bool TickInternal()
		{
			TOptional<FGpuMailboxResult> Ready;
			{
				FScopeLock Lock(&MailboxLock);
				Ready = MoveTemp(Mailbox);
				Mailbox.Reset();
			}
			if (Ready.IsSet())
			{
				CompleteWithResult(Ready.GetValue());
				return false;
			}

			const int32 CurrentState = State.load(std::memory_order_acquire);
			if (CurrentState == NthFrameClaimed)
			{
				return true;
			}
			if (CurrentState == TimedOut)
			{
				if (bUnsubscribeAck.load(std::memory_order_acquire))
				{
					CompleteWithTimeout(FramesCaptured.load(std::memory_order_relaxed));
					return false;
				}
				return true;
			}

			if (FPlatformTime::Seconds() >= DeadlineSeconds)
			{
				int32 Expected = Capturing;
				if (State.compare_exchange_strong(Expected, TimedOut, std::memory_order_acq_rel))
				{
					RequestEndOnStatsPipe();
				}
			}
			return true;
		}

		void CompleteWithTimeout(int32 Captured)
		{
			FCortexCommandResult Timeout = FCortexCommandRouter::Error(
				CortexErrorCodes::Timeout,
				FString::Printf(
					TEXT("GPU capture collected %d of %d frames within %.1f seconds."),
					Captured, Params.Frames, Params.TimeoutSeconds));
			Timeout.AddContext(TEXT("frames_captured"), Captured);
			Timeout.AddContext(TEXT("frames_requested"), Params.Frames);
			Complete(MoveTemp(Timeout));
		}

		void CompleteWithResult(const FGpuMailboxResult& Result)
		{
			if (!Result.Refusal.IsEmpty())
			{
				Complete(MakeInvalidOperation(Result.Refusal));
				return;
			}
			if (Result.AllPasses.Num() == 0)
			{
				Complete(MakeNotAvailable(
					TEXT("No GPU pass statistics were recorded during the capture; the active RHI/platform does not emit per-pass GPU stats (or emitted only Queue Total records)")));
				return;
			}

			const int32 InlineLimit = Params.Passes == TEXT("all")
				? FMath::Min(MaxResultPasses, Result.AllPasses.Num())
				: FMath::Min(Params.TopN, Result.AllPasses.Num());
			const bool bTruncated = Result.AllPasses.Num() > InlineLimit;

			if (Params.bHasOutputPath)
			{
				TSharedPtr<FJsonObject> Report = MakeShared<FJsonObject>();
				Report->SetNumberField(TEXT("frame_count"), Result.FrameCount);
				Report->SetNumberField(TEXT("queue_count"), Result.QueueCount);
				Report->SetStringField(TEXT("generated_at"), FDateTime::UtcNow().ToString(TEXT("%Y-%m-%dT%H:%M:%SZ")));
				TArray<TSharedPtr<FJsonValue>> ReportPasses;
				for (const FCortexGpuPassSummary& Pass : Result.AllPasses)
				{
					TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
					Entry->SetStringField(TEXT("name"), Pass.Name);
					Entry->SetStringField(TEXT("queue"), Pass.Queue);
					Entry->SetNumberField(TEXT("duration_ms"), Round4(Pass.AverageMs));
					Entry->SetNumberField(TEXT("max_ms"), Round4(Pass.MaxMs));
					ReportPasses.Add(MakeShared<FJsonValueObject>(Entry));
				}
				Report->SetArrayField(TEXT("passes"), ReportPasses);
				const FCortexJsonFileWriteResult WriteResult = FCortexSafeFileContract::WriteJsonReportAtomic(Params.OutputPath, Report.ToSharedRef());
				if (!WriteResult.bWritten)
				{
					Complete(FCortexCommandRouter::Error(
						WriteResult.ErrorCode.IsEmpty() ? CortexErrorCodes::SaveFailed : WriteResult.ErrorCode,
						WriteResult.ErrorMessage));
					return;
				}
			}

			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetNumberField(TEXT("frame_count"), Result.FrameCount);
			Data->SetNumberField(TEXT("queue_count"), Result.QueueCount);
			TArray<TSharedPtr<FJsonValue>> PassesJson;
			PassesJson.Reserve(InlineLimit);
			for (int32 Index = 0; Index < InlineLimit; ++Index)
			{
				const FCortexGpuPassSummary& Pass = Result.AllPasses[Index];
				TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
				Entry->SetStringField(TEXT("name"), Pass.Name);
				Entry->SetStringField(TEXT("queue"), Pass.Queue);
				Entry->SetNumberField(TEXT("duration_ms"), Round4(Pass.AverageMs));
				Entry->SetNumberField(TEXT("max_ms"), Round4(Pass.MaxMs));
				PassesJson.Add(MakeShared<FJsonValueObject>(Entry));
			}
			Data->SetArrayField(TEXT("passes"), PassesJson);
			Data->SetBoolField(TEXT("truncated"), bTruncated);
			if (Params.bHasOutputPath)
			{
				Data->SetStringField(TEXT("output_path"), Params.OutputPath.AbsolutePath);
			}
			Complete(FCortexCommandRouter::Success(Data));
		}

		void Complete(FCortexCommandResult Result)
		{
			if (bCompleted)
			{
				return;
			}
			bCompleted = true;
			if (GActiveGpuCapture.Get() == this)
			{
				GActiveGpuCapture.Reset();
			}
			if (!bInTick && TickerHandle.IsValid())
			{
				FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
				TickerHandle.Reset();
			}
			FDeferredResponseCallback Local = MoveTemp(Callback);
			Callback = nullptr;
			if (Local)
			{
				Local(MoveTemp(Result));
			}
		}

	public:
		static bool bPipeEverUsed;
	};

	bool FGpuCapture::bPipeEverUsed = false;
#endif // STATS
}

// ---------------------------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------------------------

FCortexCommandResult FCortexEditorPerfOps::GetFrameTiming(
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	using namespace CortexEditorPerfPrivate;

	FFrameTimingParams Parsed;
	FCortexCommandResult ParamError;
	double Frames = Parsed.Frames;
	if (!TryReadNumber(Params, TEXT("frames"), TEXT("an integer from 1 to 600"), 1.0, 600.0, true, Frames, ParamError))
	{
		return ParamError;
	}
	Parsed.Frames = static_cast<int32>(Frames);

	bool bSourcePresent = false;
	FString SourceValue;
	if (!TryReadOptionalString(Params, TEXT("source"), bSourcePresent, SourceValue, ParamError))
	{
		return ParamError;
	}
	if (bSourcePresent)
	{
		SourceValue = SourceValue.TrimStartAndEnd().ToLower();
		if (SourceValue != TEXT("auto") && SourceValue != TEXT("pie") && SourceValue != TEXT("editor"))
		{
			return MakeInvalidField(TEXT("source must be auto, pie, or editor"));
		}
		Parsed.Source = SourceValue;
	}

	double Timeout = Parsed.TimeoutSeconds;
	if (!TryReadNumber(Params, TEXT("timeout_seconds"), TEXT("a number from 1 to 300"), 1.0, 300.0, false, Timeout, ParamError))
	{
		return ParamError;
	}
	Parsed.TimeoutSeconds = Timeout;

	if (!DeferredCallback)
	{
		return MakeInvalidOperation(TEXT("editor.get_frame_timing answers through a deferred callback; this call has none"));
	}
	if (bShuttingDown)
	{
		return MakeInvalidOperation(TEXT("The CortexEditor module is shutting down; perf captures are closed"));
	}
	if (GActiveFrameTiming.IsValid())
	{
		return MakeInvalidOperation(TEXT("A frame timing capture is already running; wait for it to finish before starting another"));
	}

	UWorld* PieWorld = FCortexPIEUtils::GetPIEWorld();
	FString ResolvedSource;
	if (Parsed.Source == TEXT("pie"))
	{
		if (PieWorld == nullptr)
		{
			return FCortexPIEUtils::PIENotActiveError();
		}
		ResolvedSource = TEXT("pie");
	}
	else if (Parsed.Source == TEXT("editor"))
	{
		ResolvedSource = TEXT("editor");
	}
	else
	{
		ResolvedSource = PieWorld != nullptr ? TEXT("pie") : TEXT("editor");
	}

	const TSharedRef<FFrameTimingCapture> Capture = MakeShared<FFrameTimingCapture>();
	Capture->Params = Parsed;
	Capture->Callback = MoveTemp(DeferredCallback);
	Capture->ResolvedSource = ResolvedSource;
	Capture->RequiredPieWorld = ResolvedSource == TEXT("pie") ? PieWorld : nullptr;
	GActiveFrameTiming = Capture;
	Capture->Start();

	FCortexCommandResult Deferred;
	Deferred.bIsDeferred = true;
	Deferred.DeferredTimeoutSeconds = Parsed.TimeoutSeconds + TransportGraceSeconds;
	return Deferred;
}

FCortexCommandResult FCortexEditorPerfOps::CaptureGpu(
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	using namespace CortexEditorPerfPrivate;

	FCortexCommandResult ParamError;
	int32 Frames = 30;
	double FramesValue = 30.0;
	if (!TryReadNumber(Params, TEXT("frames"), TEXT("an integer from 1 to 600"), 1.0, 600.0, true, FramesValue, ParamError))
	{
		return ParamError;
	}
	Frames = static_cast<int32>(FramesValue);

	FString Passes = TEXT("top");
	bool bPassesPresent = false;
	if (!TryReadOptionalString(Params, TEXT("passes"), bPassesPresent, Passes, ParamError))
	{
		return ParamError;
	}
	if (bPassesPresent)
	{
		Passes = Passes.TrimStartAndEnd().ToLower();
		if (Passes != TEXT("all") && Passes != TEXT("top"))
		{
			return MakeInvalidField(TEXT("passes must be top or all"));
		}
	}

	int32 TopN = 20;
	double TopNValue = 20.0;
	if (!TryReadNumber(Params, TEXT("top_n"), TEXT("an integer from 1 to 200"), 1.0, 200.0, true, TopNValue, ParamError))
	{
		return ParamError;
	}
	TopN = static_cast<int32>(TopNValue);

	double Timeout = 30.0;
	if (!TryReadNumber(Params, TEXT("timeout_seconds"), TEXT("a number from 1 to 300"), 1.0, 300.0, false, Timeout, ParamError))
	{
		return ParamError;
	}

	FCortexResolvedFilePath OutputPath;
	bool bHasOutputPath = false;
	if (Params.IsValid())
	{
		const TSharedPtr<FJsonValue>* OutputValue = Params->Values.Find(TEXT("output_path"));
		if (OutputValue != nullptr && OutputValue->IsValid() && !(*OutputValue)->IsNull())
		{
			if ((*OutputValue)->Type != EJson::String)
			{
				return MakeInvalidField(TEXT("output_path must be a string"));
			}
			FString RequestedOutput = (*OutputValue)->AsString().TrimStartAndEnd();
			if (!RequestedOutput.IsEmpty())
			{
				bHasOutputPath = true;
				if (!ResolveOutputPath(Params, TEXT("gpu"), TEXT(".json"), OutputPath, ParamError))
				{
					return ParamError;
				}
			}
		}
	}

	if (!DeferredCallback)
	{
		return MakeInvalidOperation(TEXT("editor.capture_gpu answers through a deferred callback; this call has none"));
	}
	if (bShuttingDown)
	{
		return MakeInvalidOperation(TEXT("The CortexEditor module is shutting down; perf captures are closed"));
	}

#if STATS
	if (!FThreadStats::WillEverCollectData())
	{
		return MakeNotAvailable(TEXT("Stats collection is disabled for this editor process, so GPU pass capture is unavailable"));
	}
	if (GActiveGpuCapture.IsValid())
	{
		return MakeInvalidOperation(TEXT("A GPU capture is already running; wait for it to finish before starting another"));
	}

	CortexEditorPerfPrivate::FGpuCaptureParams Parsed;
	Parsed.Frames = Frames;
	Parsed.Passes = Passes;
	Parsed.TopN = TopN;
	Parsed.TimeoutSeconds = Timeout;
	Parsed.OutputPath = OutputPath;
	Parsed.bHasOutputPath = bHasOutputPath;

	const TSharedRef<CortexEditorPerfPrivate::FGpuCapture, ESPMode::ThreadSafe> Capture =
		MakeShared<CortexEditorPerfPrivate::FGpuCapture, ESPMode::ThreadSafe>(Parsed, MoveTemp(DeferredCallback));
	Capture->Start();

	FCortexCommandResult Deferred;
	Deferred.bIsDeferred = true;
	Deferred.DeferredTimeoutSeconds = Timeout + TransportGraceSeconds;
	return Deferred;
#else
	(void)Frames;
	(void)Passes;
	(void)TopN;
	(void)Timeout;
	(void)OutputPath;
	(void)bHasOutputPath;
	return MakeNotAvailable(TEXT("Stats are compiled out of this editor build (STATS=0), so GPU pass capture is unavailable"));
#endif
}

FCortexCommandResult FCortexEditorPerfOps::CsvProfile(
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	using namespace CortexEditorPerfPrivate;

	FCortexCommandResult ParamError;
	double Seconds = 2.0;
	if (!TryReadNumber(Params, TEXT("seconds"), TEXT("a number from 0.5 to 120"), 0.5, 120.0, false, Seconds, ParamError))
	{
		return ParamError;
	}
	double Timeout = 30.0;
	if (!TryReadNumber(Params, TEXT("timeout_seconds"), TEXT("a number from 1 to 300"), 1.0, 300.0, false, Timeout, ParamError))
	{
		return ParamError;
	}

	TArray<FString> RequestedCategories;
	if (Params.IsValid())
	{
		const TSharedPtr<FJsonValue>* CategoriesValue = Params->Values.Find(TEXT("categories"));
		if (CategoriesValue != nullptr && CategoriesValue->IsValid() && !(*CategoriesValue)->IsNull())
		{
			if ((*CategoriesValue)->Type != EJson::Array)
			{
				return MakeInvalidField(TEXT("categories must be an array of strings"));
			}
			const TArray<TSharedPtr<FJsonValue>>& Entries = (*CategoriesValue)->AsArray();
			if (Entries.Num() == 0 || Entries.Num() > 64)
			{
				return MakeInvalidField(TEXT("categories must contain between 1 and 64 non-empty names"));
			}
			for (const TSharedPtr<FJsonValue>& Entry : Entries)
			{
				FString CategoryName;
				if (!Entry.IsValid() || Entry->Type != EJson::String)
				{
					return MakeInvalidField(TEXT("categories must be an array of non-empty strings"));
				}
				CategoryName = Entry->AsString().TrimStartAndEnd();
				if (CategoryName.IsEmpty())
				{
					return MakeInvalidField(TEXT("categories must be an array of non-empty strings"));
				}
				RequestedCategories.Add(MoveTemp(CategoryName));
			}
		}
	}

	FCortexResolvedFilePath OutputPath;
	if (!ResolveOutputPath(Params, TEXT("csv"), TEXT(".csv"), OutputPath, ParamError))
	{
		return ParamError;
	}

	if (!DeferredCallback)
	{
		return MakeInvalidOperation(TEXT("editor.csv_profile answers through a deferred callback; this call has none"));
	}
	if (bShuttingDown)
	{
		return MakeInvalidOperation(TEXT("The CortexEditor module is shutting down; perf captures are closed"));
	}

#if CSV_PROFILER
	FCsvProfiler* Profiler = FCsvProfiler::Get();
	if (Profiler == nullptr)
	{
		return MakeNotAvailable(TEXT("CSV profiler is not available in this editor process"));
	}
	if (Profiler->IsCapturing() || Profiler->IsWritingFile() || Profiler->IsEndCapturePending())
	{
		return MakeInvalidOperation(TEXT("A CSV profiler capture is already active or finalizing"));
	}
	if (GActiveCsvCapture.IsValid())
	{
		return MakeInvalidOperation(TEXT("A Cortex CSV profile capture is already running"));
	}
	{
		IConsoleVariable* CompressionMode = IConsoleManager::Get().FindConsoleVariable(TEXT("csv.CompressionMode"));
		IConsoleVariable* BufferSize = IConsoleManager::Get().FindConsoleVariable(TEXT("csv.WriteBufferSize"));
		if (CompressionMode != nullptr && BufferSize != nullptr
			&& CompressionMode->GetInt() == 1 && BufferSize->GetInt() > 0)
		{
			return MakeInvalidOperation(TEXT("csv.CompressionMode=1 forces gzip-compressed .csv.gz output, which editor.csv_profile cannot summarize inline; set csv.CompressionMode=0 or -1"));
		}
	}

	TArray<uint32> CategoryIndexes;
	for (const FString& CategoryName : RequestedCategories)
	{
		const int32 CategoryIndex = FCsvProfiler::GetCategoryIndex(CategoryName);
		if (CategoryIndex < 0)
		{
			return MakeInvalidField(FString::Printf(TEXT("Unknown CSV category: %s"), *CategoryName));
		}
		CategoryIndexes.AddUnique(static_cast<uint32>(CategoryIndex));
	}

	FString PrepareErrorCode;
	FString PrepareErrorMessage;
	if (!FCortexSafeFileContract::PrepareWritePath(OutputPath, PrepareErrorCode, PrepareErrorMessage))
	{
		return FCortexCommandRouter::Error(PrepareErrorCode, PrepareErrorMessage);
	}

	const TSharedRef<FCsvProfileCapture> Capture = MakeShared<FCsvProfileCapture>();
	Capture->Callback = MoveTemp(DeferredCallback);
	Capture->Profiler = Profiler;
	Capture->ExpectedPath = OutputPath.AbsolutePath;
	Capture->Seconds = Seconds;
	Capture->TimeoutSeconds = Timeout;
	for (const uint32 CategoryIndex : CategoryIndexes)
	{
		if (!Profiler->IsCategoryEnabled(CategoryIndex))
		{
			Profiler->EnableCategoryByIndex(CategoryIndex, true);
			FCsvRestoreEntry Entry;
			Entry.CategoryIndex = CategoryIndex;
			Capture->Restores.Add(Entry);
		}
	}
	GActiveCsvCapture = Capture;
	Profiler->BeginCapture(-1, FPaths::GetPath(OutputPath.AbsolutePath), FPaths::GetCleanFilename(OutputPath.AbsolutePath), ECsvProfilerFlags::None);
	Capture->Start();

	FCortexCommandResult Deferred;
	Deferred.bIsDeferred = true;
	Deferred.DeferredTimeoutSeconds = Timeout + CsvTransportGraceSeconds;
	return Deferred;
#else
	(void)Seconds;
	(void)Timeout;
	(void)RequestedCategories;
	(void)OutputPath;
	return MakeNotAvailable(TEXT("CSV profiler is compiled out of this editor build (CSV_PROFILER=0)"));
#endif
}

FCortexCommandResult FCortexEditorPerfOps::Memory(const TSharedPtr<FJsonObject>& Params)
{
	using namespace CortexEditorPerfPrivate;

	FCortexCommandResult ParamError;
	FString Detail = TEXT("classes");
	bool bDetailPresent = false;
	if (!TryReadOptionalString(Params, TEXT("detail"), bDetailPresent, Detail, ParamError))
	{
		return ParamError;
	}
	if (bDetailPresent)
	{
		Detail = Detail.TrimStartAndEnd().ToLower();
		if (Detail != TEXT("classes") && Detail != TEXT("assets") && Detail != TEXT("summary"))
		{
			return MakeInvalidField(TEXT("detail must be classes, assets, or summary"));
		}
	}

	double TopNValue = 20.0;
	if (!TryReadNumber(Params, TEXT("top_n"), TEXT("an integer from 1 to 100"), 1.0, static_cast<double>(MaxMemoryScanTop), true, TopNValue, ParamError))
	{
		return ParamError;
	}
	const int32 TopN = static_cast<int32>(TopNValue);

	FCortexResolvedFilePath OutputPath;
	if (!ResolveOutputPath(Params, TEXT("memory"), TEXT(".json"), OutputPath, ParamError))
	{
		return ParamError;
	}

	const FPlatformMemoryStats MemoryStats = FPlatformMemory::GetStats();
	const double BytesToMb = 1.0 / (1024.0 * 1024.0);
	const double TotalUsedMb = Round4(static_cast<double>(MemoryStats.UsedPhysical) * BytesToMb);
	const double TotalPhysicalMb = Round4(static_cast<double>(MemoryStats.TotalPhysical) * BytesToMb);
	const double AvailablePhysicalMb = Round4(static_cast<double>(MemoryStats.AvailablePhysical) * BytesToMb);
	const double PeakUsedMb = Round4(static_cast<double>(MemoryStats.PeakUsedPhysical) * BytesToMb);

	struct FMemoryEntry
	{
		FString Name;
		int64 Bytes = 0;
		int32 Count = 0;
	};
	TArray<FMemoryEntry> AllEntries;
	int32 TotalEntries = 0;
	bool bReportTruncated = false;

	if (Detail != TEXT("summary"))
	{
		struct FGroupAccumulator
		{
			int64 Bytes = 0;
			int32 Count = 0;
		};
		TMap<FString, FGroupAccumulator> Groups;
		for (TObjectIterator<UObject> It; It; ++It)
		{
			UObject* Object = *It;
			if (Object == nullptr || !IsValid(Object) || Object->HasAnyFlags(RF_Transient))
			{
				continue;
			}
			UPackage* Package = Object->GetOutermost();
			if (Package == nullptr || Package->HasAnyFlags(RF_Transient) || Package->HasAnyPackageFlags(PKG_CompiledIn))
			{
				continue;
			}
			const FString PackageName = Package->GetName();
			if (PackageName.IsEmpty()
				|| PackageName.StartsWith(TEXT("/Script/"), ESearchCase::CaseSensitive)
				|| PackageName.StartsWith(TEXT("/Temp/"), ESearchCase::CaseSensitive)
				|| PackageName.StartsWith(TEXT("/Memory/"), ESearchCase::CaseSensitive)
				|| PackageName.Equals(TEXT("/Engine/Transient"), ESearchCase::CaseSensitive))
			{
				continue;
			}
			const FString Key = Detail == TEXT("assets")
				? PackageName
				: Object->GetClass()->GetName();
			FGroupAccumulator& Group = Groups.FindOrAdd(Key);
			Group.Bytes += static_cast<int64>(Object->GetResourceSizeBytes(EResourceSizeMode::Exclusive));
			++Group.Count;
		}

		AllEntries.Reserve(Groups.Num());
		for (const auto& Pair : Groups)
		{
			FMemoryEntry Entry;
			Entry.Name = Pair.Key;
			Entry.Bytes = FMath::Max<int64>(0, Pair.Value.Bytes);
			Entry.Count = Pair.Value.Count;
			AllEntries.Add(MoveTemp(Entry));
		}
		AllEntries.Sort([](const FMemoryEntry& A, const FMemoryEntry& B)
		{
			if (A.Bytes != B.Bytes)
			{
				return A.Bytes > B.Bytes;
			}
			if (A.Count != B.Count)
			{
				return A.Count > B.Count;
			}
			return A.Name < B.Name;
		});

		const bool bAnyPositive = AllEntries.Num() > 0 && AllEntries[0].Bytes > 0;
		if (bAnyPositive)
		{
			AllEntries.RemoveAll([](const FMemoryEntry& Entry) { return Entry.Bytes <= 0; });
		}
		TotalEntries = AllEntries.Num();
		if (AllEntries.Num() > MaxMemoryReportEntries)
		{
			AllEntries.SetNum(MaxMemoryReportEntries);
			bReportTruncated = true;
		}
	}

	auto MakeEntryArray = [BytesToMb](const TArray<FMemoryEntry>& Entries, int32 Limit) -> TArray<TSharedPtr<FJsonValue>>
	{
		TArray<TSharedPtr<FJsonValue>> Array;
		const int32 Count = FMath::Min(Limit, Entries.Num());
		Array.Reserve(Count);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const FMemoryEntry& Entry = Entries[Index];
			TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
			Json->SetStringField(TEXT("name"), Entry.Name);
			Json->SetNumberField(TEXT("mb"), Round4(static_cast<double>(Entry.Bytes) * BytesToMb));
			Json->SetNumberField(TEXT("count"), Entry.Count);
			Array.Add(MakeShared<FJsonValueObject>(Json));
		}
		return Array;
	};

	TSharedPtr<FJsonObject> Report = MakeShared<FJsonObject>();
	Report->SetStringField(TEXT("generated_at"), FDateTime::UtcNow().ToString(TEXT("%Y-%m-%dT%H:%M:%SZ")));
	Report->SetStringField(TEXT("detail"), Detail);
	Report->SetNumberField(TEXT("total_used_mb"), TotalUsedMb);
	Report->SetNumberField(TEXT("total_physical_mb"), TotalPhysicalMb);
	Report->SetNumberField(TEXT("available_physical_mb"), AvailablePhysicalMb);
	Report->SetNumberField(TEXT("peak_used_mb"), PeakUsedMb);
	Report->SetArrayField(TEXT("entries"), MakeEntryArray(AllEntries, MaxMemoryReportEntries));
	Report->SetNumberField(TEXT("total_entries"), TotalEntries);
	Report->SetBoolField(TEXT("truncated"), bReportTruncated);

	const FCortexJsonFileWriteResult WriteResult = FCortexSafeFileContract::WriteJsonReportAtomic(OutputPath, Report.ToSharedRef());
	if (!WriteResult.bWritten)
	{
		return FCortexCommandRouter::Error(
			WriteResult.ErrorCode.IsEmpty() ? CortexErrorCodes::SaveFailed : WriteResult.ErrorCode,
			WriteResult.ErrorMessage);
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("detail"), Detail);
	Data->SetNumberField(TEXT("total_used_mb"), TotalUsedMb);
	Data->SetNumberField(TEXT("total_physical_mb"), TotalPhysicalMb);
	Data->SetNumberField(TEXT("available_physical_mb"), AvailablePhysicalMb);
	Data->SetNumberField(TEXT("peak_used_mb"), PeakUsedMb);
	Data->SetNumberField(TEXT("top_n"), TopN);
	Data->SetArrayField(TEXT("top_entries"), Detail == TEXT("summary") ? TArray<TSharedPtr<FJsonValue>>() : MakeEntryArray(AllEntries, TopN));
	Data->SetNumberField(TEXT("total_entries"), TotalEntries);
	Data->SetStringField(TEXT("report_path"), OutputPath.AbsolutePath);
	Data->SetBoolField(TEXT("truncated"), bReportTruncated);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexEditorPerfOps::TraceStart(const TSharedPtr<FJsonObject>& Params)
{
	using namespace CortexEditorPerfPrivate;

	FCortexCommandResult ParamError;
	TArray<FString> Channels;
	bool bChannelsProvided = false;
	if (Params.IsValid())
	{
		const TSharedPtr<FJsonValue>* ChannelsValue = Params->Values.Find(TEXT("channels"));
		if (ChannelsValue != nullptr && ChannelsValue->IsValid() && !(*ChannelsValue)->IsNull())
		{
			bChannelsProvided = true;
			if ((*ChannelsValue)->Type != EJson::Array)
			{
				return MakeInvalidField(TEXT("channels must be an array of strings"));
			}
			const TArray<TSharedPtr<FJsonValue>>& Entries = (*ChannelsValue)->AsArray();
			if (Entries.Num() == 0 || Entries.Num() > 32)
			{
				return MakeInvalidField(TEXT("channels must contain between 1 and 32 entries"));
			}
			for (const TSharedPtr<FJsonValue>& Entry : Entries)
			{
				if (!Entry.IsValid() || Entry->Type != EJson::String)
				{
					return MakeInvalidField(TEXT("channels must be an array of non-empty strings"));
				}
				const FString Token = Entry->AsString().TrimStartAndEnd();
				if (!IsValidTraceChannelToken(Token))
				{
					return MakeInvalidField(FString::Printf(
						TEXT("Invalid trace channel name (expected [A-Za-z0-9_], at most 64 characters): %s"), *Token));
				}
				Channels.Add(Token);
			}
		}
	}

	FCortexResolvedFilePath OutputPath;
	if (!ResolveOutputPath(Params, TEXT("trace"), TEXT(".utrace"), OutputPath, ParamError))
	{
		return ParamError;
	}
	if (!bChannelsProvided)
	{
		Channels.Add(TEXT("default"));
	}

	if (bShuttingDown)
	{
		return MakeInvalidOperation(TEXT("The CortexEditor module is shutting down; trace commands are closed"));
	}
	if (FTraceAuxiliary::GetTraceSystemStatus() == FTraceAuxiliary::ETraceSystemStatus::NotAvailable)
	{
		return MakeNotAvailable(TEXT("Unreal Insights trace is not available in this editor build (trace support is compiled out or disabled)"));
	}
	if (FTraceAuxiliary::IsConnected())
	{
		return MakeInvalidOperation(FString::Printf(
			TEXT("A trace is already active to %s"), *FTraceAuxiliary::GetTraceDestinationString()));
	}
	if (GOwnedTrace.IsValid())
	{
		return MakeInvalidOperation(TEXT("A Cortex-owned trace is already active; stop it with editor.trace_stop first"));
	}
	if (IFileManager::Get().FileExists(*OutputPath.AbsolutePath))
	{
		return MakeInvalidOperation(FString::Printf(
			TEXT("Trace output_path already exists; choose a new file: %s"), *OutputPath.AbsolutePath));
	}

	FString PrepareErrorCode;
	FString PrepareErrorMessage;
	if (!FCortexSafeFileContract::PrepareWritePath(OutputPath, PrepareErrorCode, PrepareErrorMessage))
	{
		return FCortexCommandRouter::Error(PrepareErrorCode, PrepareErrorMessage);
	}

	const FString PreviousChannels = SnapshotActiveTraceChannels();
	const FString JoinedChannels = FString::Join(Channels, TEXT(","));
	const double StartSeconds = FPlatformTime::Seconds();
	const bool bStarted = FTraceAuxiliary::Start(
		FTraceAuxiliary::EConnectionType::File,
		*OutputPath.AbsolutePath,
		*JoinedChannels,
		nullptr);
	if (!bStarted)
	{
		RestoreTraceChannels(PreviousChannels);
		if (FTraceAuxiliary::GetTraceSystemStatus() == FTraceAuxiliary::ETraceSystemStatus::NotAvailable)
		{
			return MakeNotAvailable(TEXT("Unreal Insights trace is not available in this editor build"));
		}
		return MakeInvalidOperation(FString::Printf(
			TEXT("Failed to start the trace at %s"), *OutputPath.AbsolutePath));
	}

	const FString EffectivePath = FTraceAuxiliary::GetTraceDestinationString();
	if (EffectivePath.IsEmpty())
	{
		FTraceAuxiliary::Stop();
		RestoreTraceChannels(PreviousChannels);
		return MakeInvalidOperation(TEXT("Trace started but published no destination path"));
	}

	const TSharedRef<FOwnedTraceState> Owned = MakeShared<FOwnedTraceState>();
	Owned->TraceId = FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphens);
	Owned->Path = EffectivePath;
	Owned->PreviousChannels = PreviousChannels;
	Owned->StartSeconds = StartSeconds;
	GOwnedTrace = Owned;

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("trace_id"), Owned->TraceId);
	Data->SetStringField(TEXT("path"), Owned->Path);
	TArray<TSharedPtr<FJsonValue>> ChannelsJson;
	for (const FString& Channel : Channels)
	{
		ChannelsJson.Add(MakeShared<FJsonValueString>(Channel));
	}
	Data->SetArrayField(TEXT("channels"), ChannelsJson);
	Data->SetNumberField(TEXT("started_at_seconds"), StartSeconds);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexEditorPerfOps::TraceStop(
	const TSharedPtr<FJsonObject>& Params,
	FDeferredResponseCallback DeferredCallback)
{
	using namespace CortexEditorPerfPrivate;

	FCortexCommandResult ParamError;
	bool bTraceIdPresent = false;
	FString TraceId;
	if (!TryReadOptionalString(Params, TEXT("trace_id"), bTraceIdPresent, TraceId, ParamError))
	{
		return ParamError;
	}
	if (!bTraceIdPresent || TraceId.TrimStartAndEnd().IsEmpty())
	{
		return MakeInvalidField(TEXT("trace_id must be a non-empty string"));
	}
	TraceId = TraceId.TrimStartAndEnd();

	double Timeout = 15.0;
	if (!TryReadNumber(Params, TEXT("timeout_seconds"), TEXT("a number from 1 to 120"), 1.0, 120.0, false, Timeout, ParamError))
	{
		return ParamError;
	}

	if (!DeferredCallback)
	{
		return MakeInvalidOperation(TEXT("editor.trace_stop answers through a deferred callback; this call has none"));
	}
	if (bShuttingDown)
	{
		return MakeInvalidOperation(TEXT("The CortexEditor module is shutting down; trace commands are closed"));
	}
	if (!GOwnedTrace.IsValid())
	{
		return MakeInvalidOperation(TEXT("No Cortex-owned trace is active"));
	}
	if (GOwnedTrace->TraceId != TraceId)
	{
		return MakeInvalidField(TEXT("trace_id does not match the active Cortex-owned trace"));
	}
	if (GActiveTraceStop.IsValid())
	{
		return MakeInvalidOperation(TEXT("A trace stop is already in progress"));
	}
	if (!FTraceAuxiliary::IsConnected() || FTraceAuxiliary::GetTraceDestinationString() != GOwnedTrace->Path)
	{
		const FString PreviousChannels = GOwnedTrace->PreviousChannels;
		GOwnedTrace.Reset();
		RestoreTraceChannels(PreviousChannels);
		return MakeInvalidOperation(TEXT("The Cortex-owned trace is no longer active or was replaced"));
	}

	const TSharedRef<FTraceStopCapture> Capture = MakeShared<FTraceStopCapture>();
	Capture->TraceId = TraceId;
	Capture->Path = GOwnedTrace->Path;
	Capture->PreviousChannels = GOwnedTrace->PreviousChannels;
	Capture->StartSeconds = GOwnedTrace->StartSeconds;
	Capture->DeadlineSeconds = Timeout;
	Capture->Callback = MoveTemp(DeferredCallback);
	GActiveTraceStop = Capture;
	Capture->Start();

	FCortexCommandResult Deferred;
	Deferred.bIsDeferred = true;
	Deferred.DeferredTimeoutSeconds = Timeout + TransportGraceSeconds;
	return Deferred;
}

void FCortexEditorPerfOps::Shutdown()
{
	using namespace CortexEditorPerfPrivate;

	bShuttingDown = true;

	if (GActiveFrameTiming.IsValid())
	{
		const TSharedPtr<FFrameTimingCapture> Active = GActiveFrameTiming;
		Active->AbortForShutdown();
	}
	GActiveFrameTiming.Reset();

#if CSV_PROFILER
	if (GActiveCsvCapture.IsValid())
	{
		const TSharedPtr<FCsvProfileCapture> Active = GActiveCsvCapture;
		Active->AbortForShutdown();
	}
	GActiveCsvCapture.Reset();
#endif

	if (GActiveTraceStop.IsValid())
	{
		const TSharedPtr<FTraceStopCapture> Active = GActiveTraceStop;
		Active->AbortForShutdown();
	}
	GActiveTraceStop.Reset();
	if (GOwnedTrace.IsValid())
	{
		for (int32 Attempt = 0; Attempt < 100 && FTraceAuxiliary::IsConnected(); ++Attempt)
		{
			if (FTraceAuxiliary::Stop())
			{
				break;
			}
			FPlatformProcess::Sleep(0.01f);
		}
		RestoreTraceChannels(GOwnedTrace->PreviousChannels);
		GOwnedTrace.Reset();
	}

#if STATS
	if (GActiveGpuCapture.IsValid())
	{
		const TSharedPtr<CortexEditorPerfPrivate::FGpuCapture, ESPMode::ThreadSafe> Active = GActiveGpuCapture;
		Active->AbortForShutdown();
	}
	GActiveGpuCapture.Reset();
	if (CortexEditorPerfPrivate::FGpuCapture::bPipeEverUsed)
	{
		UE::Tasks::FTask Barrier = GStatsPipe.Launch(TEXT("CortexPerfGpuDrain"), []() {});
		Barrier.Wait();
	}
#endif
}

bool FCortexEditorPerfOps::IsFrameTimingActive()
{
	return CortexEditorPerfPrivate::GActiveFrameTiming.IsValid();
}

bool FCortexEditorPerfOps::IsGpuCaptureActive()
{
#if STATS
	return CortexEditorPerfPrivate::GActiveGpuCapture.IsValid();
#else
	return false;
#endif
}

bool FCortexEditorPerfOps::IsCsvCaptureActive()
{
#if CSV_PROFILER
	return CortexEditorPerfPrivate::GActiveCsvCapture.IsValid();
#else
	return false;
#endif
}

bool FCortexEditorPerfOps::IsTraceActive()
{
	return CortexEditorPerfPrivate::GOwnedTrace.IsValid();
}
