#include "Operations/CortexAutomationFilter.h"

#include "AutomationControllerSettings.h"

namespace CortexAutomation
{
	namespace
	{
		constexpr int32 MaxFilterEntries = 32;
		constexpr int32 MaxFilterChars = 256;

		bool ParseGroupFilters(const FString& GroupName, TArray<FNameFilter>& OutFilters, FString& OutError)
		{
			if (GroupName.IsEmpty())
			{
				OutError = TEXT("Group filter name must not be empty");
				return false;
			}

			const UAutomationControllerSettings* Settings =
				UAutomationControllerSettings::StaticClass()->GetDefaultObject<UAutomationControllerSettings>();
			const FAutomatedTestGroup* Group = nullptr;
			if (Settings != nullptr)
			{
				for (const FAutomatedTestGroup& Entry : Settings->Groups)
				{
					if (Entry.Name.Equals(GroupName, ESearchCase::CaseSensitive))
					{
						Group = &Entry;
						break;
					}
				}
			}
			if (Group == nullptr)
			{
				OutError = FString::Printf(TEXT("No automation test group named '%s'"), *GroupName);
				return false;
			}

			for (const FAutomatedTestFilter& Filter : Group->Filters)
			{
				if (Filter.Tags.Num() > 0)
				{
					// FAutomatedTestTagFilter does not expose its expression text, so a group that
					// constrains membership by tags cannot be evaluated faithfully; refuse rather
					// than widen the selection.
					OutError = FString::Printf(
						TEXT("Automation test group '%s' uses tag filters that cannot be evaluated; list explicit filters instead"),
						*GroupName);
					return false;
				}
				FNameFilter Converted;
				Converted.Contains = Filter.Contains;
				Converted.bMatchFromStart = Filter.MatchFromStart;
				Converted.bMatchFromEnd = Filter.MatchFromEnd;
				for (const FAutomatedTestFilterBase& Exclude : Filter.Exclude)
				{
					FNameFilterBase Base;
					Base.Contains = Exclude.Contains;
					Base.bMatchFromStart = Exclude.MatchFromStart;
					Base.bMatchFromEnd = Exclude.MatchFromEnd;
					Converted.Exclude.Add(MoveTemp(Base));
				}
				OutFilters.Add(MoveTemp(Converted));
			}
			return true;
		}

		bool ParseExpressionToken(const FString& RawToken, TArray<FNameFilter>& OutFilters, FString& OutError)
		{
			const FString Token = RawToken.TrimStartAndEnd();
			if (Token.IsEmpty())
			{
				OutError = TEXT("Filter expressions must not contain empty '+' alternatives");
				return false;
			}

			const FString StartPrefix = TEXT("StartsWith:");
			const FString GroupPrefix = TEXT("Group:");
			if (Token.StartsWith(StartPrefix))
			{
				FString Prefix = Token.RightChop(StartPrefix.Len()).TrimStartAndEnd();
				if (Prefix.IsEmpty())
				{
					OutError = TEXT("StartsWith: filter requires a non-empty prefix");
					return false;
				}
				if (!Prefix.EndsWith(TEXT(".")))
				{
					Prefix += TEXT(".");
				}
				FNameFilter Filter;
				Filter.Contains = MoveTemp(Prefix);
				Filter.bMatchFromStart = true;
				OutFilters.Add(MoveTemp(Filter));
				return true;
			}
			if (Token.StartsWith(GroupPrefix))
			{
				return ParseGroupFilters(Token.RightChop(GroupPrefix.Len()).TrimStartAndEnd(), OutFilters, OutError);
			}

			FString Body = Token;
			bool bMatchFromStart = false;
			bool bMatchFromEnd = false;
			if (Body.StartsWith(TEXT("^")))
			{
				bMatchFromStart = true;
				Body.RightChopInline(1);
			}
			if (Body.EndsWith(TEXT("$")))
			{
				bMatchFromEnd = true;
				Body.LeftChopInline(1);
			}
			Body.TrimStartAndEndInline();
			if (Body.IsEmpty())
			{
				OutError = FString::Printf(TEXT("Filter token '%s' has an empty match body"), *Token);
				return false;
			}
			FNameFilter Filter;
			Filter.Contains = MoveTemp(Body);
			Filter.bMatchFromStart = bMatchFromStart;
			Filter.bMatchFromEnd = bMatchFromEnd;
			OutFilters.Add(MoveTemp(Filter));
			return true;
		}

		bool ParseExpressionsInto(const TArray<FString>& Expressions, TArray<FNameFilter>& OutFilters, FString& OutError)
		{
			if (Expressions.Num() > MaxFilterEntries)
			{
				OutError = FString::Printf(TEXT("At most %d filter expressions are allowed"), MaxFilterEntries);
				return false;
			}
			for (const FString& Expression : Expressions)
			{
				const FString Trimmed = Expression.TrimStartAndEnd();
				if (Trimmed.IsEmpty())
				{
					OutError = TEXT("Filter expressions must be non-empty strings");
					return false;
				}
				if (Trimmed.Len() > MaxFilterChars)
				{
					OutError = FString::Printf(TEXT("Filter expressions must be at most %d characters"), MaxFilterChars);
					return false;
				}
				TArray<FString> Tokens;
				Trimmed.ParseIntoArray(Tokens, TEXT("+"), false);
				for (const FString& Token : Tokens)
				{
					if (!ParseExpressionToken(Token, OutFilters, OutError))
					{
						return false;
					}
				}
			}
			return true;
		}
	}

	bool FNameFilterBase::Passes(const FString& FullPath) const
	{
		if (bMatchFromStart || bMatchFromEnd)
		{
			bool bMeetsMatch = true;
			if (bMatchFromStart)
			{
				bMeetsMatch = FullPath.StartsWith(Contains);
			}
			if (bMatchFromEnd && bMeetsMatch)
			{
				bMeetsMatch = FullPath.EndsWith(Contains);
			}
			return bMeetsMatch;
		}
		return FullPath.Contains(Contains);
	}

	bool FNameFilter::Passes(const FString& FullPath) const
	{
		bool bMeetsMatch = FNameFilterBase::Passes(FullPath);
		if (bMeetsMatch && Exclude.Num() > 0)
		{
			for (const FNameFilterBase& Excluded : Exclude)
			{
				if (Excluded.Passes(FullPath))
				{
					return false;
				}
			}
		}
		return bMeetsMatch;
	}

	bool ParseFilterList(
		const TArray<FString>& Expressions,
		TArray<FNameFilter>& OutFilters,
		FString& OutError)
	{
		OutFilters.Reset();
		if (Expressions.Num() == 0)
		{
			OutError = TEXT("filters must contain at least one non-empty expression");
			return false;
		}
		return ParseExpressionsInto(Expressions, OutFilters, OutError);
	}

	bool ParseFilterArray(
		const TArray<FString>& Expressions,
		FFilterSpec& OutSpec,
		FString& OutError)
	{
		OutSpec = FFilterSpec();
		return ParseFilterList(Expressions, OutSpec.Include, OutError);
	}

	bool FilterSpecMatches(const FFilterSpec& Spec, const FString& FullPath)
	{
		if (Spec.Include.Num() == 0)
		{
			return false;
		}
		bool bIncludeMatch = false;
		for (const FNameFilter& Filter : Spec.Include)
		{
			if (Filter.Passes(FullPath))
			{
				bIncludeMatch = true;
				break;
			}
		}
		if (!bIncludeMatch)
		{
			return false;
		}
		for (const FNameFilter& Filter : Spec.Exclude)
		{
			if (Filter.Passes(FullPath))
			{
				return false;
			}
		}
		return true;
	}

	TArray<FString> FlagsToStrings(EAutomationTestFlags Flags)
	{
		TArray<FString> Result;
		auto AddIf = [Flags, &Result](EAutomationTestFlags Flag, const TCHAR* Name)
		{
			if (EnumHasAnyFlags(Flags, Flag))
			{
				Result.Add(Name);
			}
		};
		AddIf(EAutomationTestFlags::EditorContext, TEXT("EditorContext"));
		AddIf(EAutomationTestFlags::ClientContext, TEXT("ClientContext"));
		AddIf(EAutomationTestFlags::ServerContext, TEXT("ServerContext"));
		AddIf(EAutomationTestFlags::CommandletContext, TEXT("CommandletContext"));
		AddIf(EAutomationTestFlags::ProgramContext, TEXT("ProgramContext"));
		AddIf(EAutomationTestFlags::NonNullRHI, TEXT("NonNullRHI"));
		AddIf(EAutomationTestFlags::RequiresUser, TEXT("RequiresUser"));
		AddIf(EAutomationTestFlags::SupportsAutoRTFM, TEXT("SupportsAutoRTFM"));
		AddIf(EAutomationTestFlags::Disabled, TEXT("Disabled"));
		AddIf(EAutomationTestFlags::CriticalPriority, TEXT("CriticalPriority"));
		AddIf(EAutomationTestFlags::HighPriority, TEXT("HighPriority"));
		AddIf(EAutomationTestFlags::MediumPriority, TEXT("MediumPriority"));
		AddIf(EAutomationTestFlags::LowPriority, TEXT("LowPriority"));
		AddIf(EAutomationTestFlags::SmokeFilter, TEXT("SmokeFilter"));
		AddIf(EAutomationTestFlags::EngineFilter, TEXT("EngineFilter"));
		AddIf(EAutomationTestFlags::ProductFilter, TEXT("ProductFilter"));
		AddIf(EAutomationTestFlags::PerfFilter, TEXT("PerfFilter"));
		AddIf(EAutomationTestFlags::StressFilter, TEXT("StressFilter"));
		AddIf(EAutomationTestFlags::NegativeFilter, TEXT("NegativeFilter"));
		return Result;
	}
}
