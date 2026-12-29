#include "CortexLogSummary.h"

#include "CortexCommandRouter.h"
#include "Dom/JsonValue.h"
#include "Misc/Crc.h"

namespace
{
	constexpr int32 LogSummaryPageLimit = 2000;
	constexpr int32 LogSummaryDistinctLimit = 10;
	constexpr int32 LogSummaryMessageLimit = 300;

	struct FCortexSummaryLine
	{
		FString Severity;
		FString Category;
		FString Message;
		int32 Count = 0;
		int32 LastIndex = 0;
	};

	/** FString map keys ignore case; log lines that differ only in case are different messages. */
	struct FCortexSummaryKeyFuncs : TDefaultMapKeyFuncs<FString, FCortexSummaryLine, false>
	{
		static bool Matches(const FString& A, const FString& B)
		{
			return A.Equals(B, ESearchCase::CaseSensitive);
		}
		static uint32 GetKeyHash(const FString& Key)
		{
			return FCrc::StrCrc32(*Key);
		}
	};
}

FCortexCommandResult FCortexLogSummary::Read(
	TFunctionRef<FCortexCommandResult(const TSharedRef<FJsonObject>&)> ReadPage,
	const int64 SinceCursor)
{
	int64 Cursor = SinceCursor;
	int64 WindowEnd = -1;
	int32 Errors = 0;
	int32 Warnings = 0;
	int32 Index = 0;
	bool bLost = false;
	bool bHasMore = true;
	TMap<FString, FCortexSummaryLine, FDefaultSetAllocator, FCortexSummaryKeyFuncs> Lines;
	while (bHasMore)
	{
		const TSharedRef<FJsonObject> Query = MakeShared<FJsonObject>();
		Query->SetStringField(TEXT("severity"), TEXT("warning"));
		Query->SetNumberField(TEXT("since_seconds"), -1);
		Query->SetNumberField(TEXT("since_cursor"), static_cast<double>(Cursor));
		Query->SetNumberField(TEXT("limit"), LogSummaryPageLimit);
		if (WindowEnd >= 0)
		{
			Query->SetNumberField(TEXT("until_cursor"), static_cast<double>(WindowEnd));
		}
		const FCortexCommandResult Page = ReadPage(Query);
		if (!Page.bSuccess || !Page.Data.IsValid())
		{
			return Page;
		}

		if (WindowEnd < 0)
		{
			WindowEnd = static_cast<int64>(Page.Data->GetNumberField(TEXT("window_end_cursor")));
			bLost = Page.Data->GetBoolField(TEXT("lost_before_cursor"));
		}
		for (const TSharedPtr<FJsonValue>& Value : Page.Data->GetArrayField(TEXT("entries")))
		{
			const TSharedPtr<FJsonObject> Entry = Value->AsObject();
			const FString Severity = Entry->GetStringField(TEXT("severity"));
			const FString Category = Entry->GetStringField(TEXT("category"));
			const FString Message = Entry->GetStringField(TEXT("message")).Left(LogSummaryMessageLimit);
			(Severity == TEXT("error") ? Errors : Warnings) += 1;
			FCortexSummaryLine& Line = Lines.FindOrAdd(Severity + TEXT("|") + Category + TEXT("|") + Message);
			Line.Severity = Severity;
			Line.Category = Category;
			Line.Message = Message;
			++Line.Count;
			Line.LastIndex = ++Index;
		}
		const int64 Next = static_cast<int64>(Page.Data->GetNumberField(TEXT("next_cursor")));
		bHasMore = Page.Data->GetBoolField(TEXT("has_more")) && Next > Cursor;
		Cursor = Next;
	}

	TArray<FCortexSummaryLine> Newest;
	Lines.GenerateValueArray(Newest);
	Newest.Sort([](const FCortexSummaryLine& A, const FCortexSummaryLine& B) { return A.LastIndex > B.LastIndex; });
	Newest.SetNum(FMath::Min(Newest.Num(), LogSummaryDistinctLimit));

	TArray<TSharedPtr<FJsonValue>> Entries;
	for (int32 LineIndex = Newest.Num() - 1; LineIndex >= 0; --LineIndex)
	{
		const FCortexSummaryLine& Line = Newest[LineIndex];
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("severity"), Line.Severity);
		Entry->SetStringField(TEXT("category"), Line.Category);
		Entry->SetStringField(TEXT("message"), Line.Message);
		Entry->SetNumberField(TEXT("count"), Line.Count);
		Entries.Add(MakeShared<FJsonValueObject>(Entry));
	}

	TSharedPtr<FJsonObject> Summary = MakeShared<FJsonObject>();
	Summary->SetNumberField(TEXT("errors"), Errors);
	Summary->SetNumberField(TEXT("warnings"), Warnings);
	Summary->SetArrayField(TEXT("entries"), Entries);
	// An empty buffer has no window end; the window then stays where it was.
	Summary->SetNumberField(TEXT("cursor"), static_cast<double>(WindowEnd >= 0 ? WindowEnd : Cursor));
	if (bLost)
	{
		Summary->SetBoolField(TEXT("lost"), true);
	}
	return FCortexCommandRouter::Success(Summary);
}
