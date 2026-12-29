#include "CortexObserve.h"

#include "CortexCommandRouter.h"
#include "CortexEngineCompat.h"
#include "CortexLogSummary.h"

namespace
{
	constexpr double ObserveMaxSettleSeconds = 10.0;
	constexpr double ObserveDefaultWaitSeconds = 5.0;
	constexpr double ObserveMaxWaitSeconds = 120.0;
	constexpr int32 ObserveScreenWidgets = 500;
	/** Widgets listed across added, changed and removed, and the text kept for each: the reply must stay small. */
	constexpr int32 ObserveListedWidgets = 40;
	constexpr int32 ObserveTextLimit = 100;

	struct FCortexScreenWidget
	{
		FString Screen;
		FString Ref;
		FString Name;
		FString Class;
		FString Text;
		bool bEnabled = true;
		bool bFocused = false;

		/** Identifies a widget without a ref, such as a list row. */
		FString Slot() const { return Screen + TEXT("|") + Name + TEXT("|") + Class; }

		bool LooksLike(const FCortexScreenWidget& Other) const
		{
			return Text.Equals(Other.Text, ESearchCase::CaseSensitive) && bEnabled == Other.bEnabled && bFocused == Other.bFocused;
		}
	};

	/** Code is INVALID_FIELD for a wrong shape and INVALID_VALUE for a wrong value. */
	bool Refuse(FCortexCommandResult& OutError, const FString& Code, const TCHAR* Problem)
	{
		OutError = FCortexCommandRouter::Error(Code, Problem);
		return false;
	}

	TArray<FCortexScreenWidget> ReadWidgets(const TSharedPtr<FJsonObject>& Tree)
	{
		TArray<FCortexScreenWidget> Widgets;
		const TArray<TSharedPtr<FJsonValue>>* Screens = nullptr;
		if (!Tree.IsValid() || !Tree->TryGetArrayField(TEXT("screens"), Screens))
		{
			return Widgets;
		}
		for (const TSharedPtr<FJsonValue>& ScreenValue : *Screens)
		{
			const TSharedPtr<FJsonObject> Screen = ScreenValue->AsObject();
			const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
			if (!Screen.IsValid() || !Screen->TryGetArrayField(TEXT("widgets"), Items))
			{
				continue;
			}
			FString ScreenClass;
			Screen->TryGetStringField(TEXT("class"), ScreenClass);
			for (const TSharedPtr<FJsonValue>& ItemValue : *Items)
			{
				const TSharedPtr<FJsonObject> Item = ItemValue->AsObject();
				if (!Item.IsValid())
				{
					continue;
				}
				FCortexScreenWidget& Widget = Widgets.AddDefaulted_GetRef();
				Widget.Screen = ScreenClass;
				Item->TryGetStringField(TEXT("ref"), Widget.Ref);
				Item->TryGetStringField(TEXT("name"), Widget.Name);
				Item->TryGetStringField(TEXT("class"), Widget.Class);
				Item->TryGetStringField(TEXT("text"), Widget.Text);
				Item->TryGetBoolField(TEXT("enabled"), Widget.bEnabled);
				Item->TryGetBoolField(TEXT("focused"), Widget.bFocused);
			}
		}
		return Widgets;
	}

	/** A widget as listed; without its ref, which only the caller knows to be usable. */
	TSharedPtr<FJsonObject> WidgetJson(const FCortexScreenWidget& Widget)
	{
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetStringField(TEXT("screen"), Widget.Screen);
		Json->SetStringField(TEXT("name"), Widget.Name);
		Json->SetStringField(TEXT("class"), Widget.Class);
		if (!Widget.Text.IsEmpty())
		{
			Json->SetStringField(TEXT("text"), Widget.Text.Left(ObserveTextLimit));
		}
		if (!Widget.bEnabled)
		{
			Json->SetBoolField(TEXT("enabled"), false);
		}
		if (Widget.bFocused)
		{
			Json->SetBoolField(TEXT("focused"), true);
		}
		return Json;
	}

	void SetFromTo(FJsonObject& Json, const TCHAR* Field, const TSharedPtr<FJsonValue>& From, const TSharedPtr<FJsonValue>& To)
	{
		TSharedPtr<FJsonObject> Change = MakeShared<FJsonObject>();
		Change->SetField(TEXT("from"), From);
		Change->SetField(TEXT("to"), To);
		Json.SetObjectField(Field, Change);
	}

	TSharedPtr<FJsonValue> ChangedJson(const FCortexScreenWidget& Old, const FCortexScreenWidget& New)
	{
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetStringField(TEXT("screen"), New.Screen);
		Json->SetStringField(TEXT("name"), New.Name);
		if (!New.Ref.IsEmpty())
		{
			Json->SetStringField(TEXT("ref"), New.Ref);
		}
		if (!Old.Text.Equals(New.Text, ESearchCase::CaseSensitive))
		{
			SetFromTo(*Json, TEXT("text"),
				MakeShared<FJsonValueString>(Old.Text.Left(ObserveTextLimit)),
				MakeShared<FJsonValueString>(New.Text.Left(ObserveTextLimit)));
		}
		if (Old.bEnabled != New.bEnabled)
		{
			SetFromTo(*Json, TEXT("enabled"),
				MakeShared<FJsonValueBoolean>(Old.bEnabled), MakeShared<FJsonValueBoolean>(New.bEnabled));
		}
		if (Old.bFocused != New.bFocused)
		{
			SetFromTo(*Json, TEXT("focused"),
				MakeShared<FJsonValueBoolean>(Old.bFocused), MakeShared<FJsonValueBoolean>(New.bFocused));
		}
		return MakeShared<FJsonValueObject>(Json);
	}

	/** Lists Values under Field while the shared budget lasts and counts the rest in <Field>_more. */
	void SetCapped(FJsonObject& Changes, const TCHAR* Field, TArray<TSharedPtr<FJsonValue>>& Values, int32& Budget)
	{
		if (Values.IsEmpty())
		{
			return;
		}
		const int32 Listed = FMath::Min(Values.Num(), Budget);
		Budget -= Listed;
		if (Listed < Values.Num())
		{
			Changes.SetNumberField(FString(Field) + TEXT("_more"), Values.Num() - Listed);
			Values.SetNum(Listed);
		}
		if (Listed > 0)
		{
			Changes.SetArrayField(Field, Values);
		}
	}

	void DiffWidgets(const TArray<FCortexScreenWidget>& Before, const TArray<FCortexScreenWidget>& After, FJsonObject& Changes)
	{
		// Before index paired with each after widget, or INDEX_NONE for an added one.
		TArray<int32> Pairs;
		Pairs.Init(INDEX_NONE, After.Num());
		TArray<bool> Taken;
		Taken.Init(false, Before.Num());

		const auto Pair = [&Before, &After, &Pairs, &Taken](TFunctionRef<bool(const FCortexScreenWidget&, const FCortexScreenWidget&)> Matches)
		{
			for (int32 New = 0; New < After.Num(); ++New)
			{
				for (int32 Old = 0; Old < Before.Num() && Pairs[New] == INDEX_NONE; ++Old)
				{
					if (!Taken[Old] && Matches(Before[Old], After[New]))
					{
						Pairs[New] = Old;
						Taken[Old] = true;
					}
				}
			}
		};
		// A ref holds for the widget's lifetime. Rows have none: identical rows pair up first, so an
		// inserted or removed row does not turn every later one into a change.
		Pair([](const FCortexScreenWidget& Old, const FCortexScreenWidget& New)
		{
			return !New.Ref.IsEmpty() && Old.Ref == New.Ref;
		});
		Pair([](const FCortexScreenWidget& Old, const FCortexScreenWidget& New)
		{
			return New.Ref.IsEmpty() && Old.Ref.IsEmpty() && Old.Slot() == New.Slot() && Old.LooksLike(New);
		});
		Pair([](const FCortexScreenWidget& Old, const FCortexScreenWidget& New)
		{
			return New.Ref.IsEmpty() && Old.Ref.IsEmpty() && Old.Slot() == New.Slot();
		});

		TArray<TSharedPtr<FJsonValue>> Added;
		TArray<TSharedPtr<FJsonValue>> Changed;
		TArray<TSharedPtr<FJsonValue>> Removed;
		for (int32 New = 0; New < After.Num(); ++New)
		{
			if (Pairs[New] == INDEX_NONE)
			{
				const TSharedPtr<FJsonObject> Json = WidgetJson(After[New]);
				if (!After[New].Ref.IsEmpty())
				{
					Json->SetStringField(TEXT("ref"), After[New].Ref);
				}
				Added.Add(MakeShared<FJsonValueObject>(Json));
			}
			else if (!Before[Pairs[New]].LooksLike(After[New]))
			{
				Changed.Add(ChangedJson(Before[Pairs[New]], After[New]));
			}
		}
		for (int32 Old = 0; Old < Before.Num(); ++Old)
		{
			if (!Taken[Old])
			{
				// Its ref has expired or points at a hidden widget.
				Removed.Add(MakeShared<FJsonValueObject>(WidgetJson(Before[Old])));
			}
		}

		int32 Budget = ObserveListedWidgets;
		SetCapped(Changes, TEXT("changed"), Changed, Budget);
		SetCapped(Changes, TEXT("added"), Added, Budget);
		SetCapped(Changes, TEXT("removed"), Removed, Budget);
	}

	TSharedPtr<FJsonObject> FailureJson(const FCortexCommandResult& Result)
	{
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetStringField(TEXT("error"), Result.ErrorCode);
		Json->SetStringField(TEXT("message"), Result.ErrorMessage);
		return Json;
	}

	bool IsTrue(const TSharedPtr<FJsonObject>& Data, const TCHAR* Field)
	{
		bool bValue = false;
		return Data.IsValid() && Data->TryGetBoolField(Field, bValue) && bValue;
	}
}

bool FCortexObserve::Parse(const TSharedPtr<FJsonValue>& Value, FCortexObserveSpec& OutSpec, FCortexCommandResult& OutError)
{
	const TSharedPtr<FJsonObject>* Object = nullptr;
	if (!Value.IsValid() || !Value->TryGetObject(Object))
	{
		return Refuse(OutError, CortexErrorCodes::InvalidField, TEXT("observe is an object: {} or {settle} or {wait}"));
	}
	for (const auto& Field : (*Object)->Values)
	{
		const FString Name = CortexEngineCompat::JsonKeyToString(Field.Key);
		if (Name != TEXT("settle") && Name != TEXT("wait"))
		{
			return Refuse(OutError, CortexErrorCodes::InvalidField,
				*FString::Printf(TEXT("observe does not take '%s'; it takes settle or wait"), *Name));
		}
	}

	const TSharedPtr<FJsonValue> Settle = (*Object)->TryGetField(TEXT("settle"));
	const TSharedPtr<FJsonValue> Wait = (*Object)->TryGetField(TEXT("wait"));
	if (Settle.IsValid() && Wait.IsValid())
	{
		return Refuse(OutError, CortexErrorCodes::InvalidField, TEXT("observe takes settle or wait, not both"));
	}
	if (Settle.IsValid())
	{
		if (Settle->Type != EJson::Number || !(Settle->AsNumber() >= 0.0 && Settle->AsNumber() <= ObserveMaxSettleSeconds))
		{
			return Refuse(OutError, CortexErrorCodes::InvalidValue, TEXT("observe.settle is a number of seconds from 0 to 10"));
		}
		OutSpec.SettleSeconds = Settle->AsNumber();
		OutSpec.BudgetSeconds = OutSpec.SettleSeconds;
	}
	if (Wait.IsValid())
	{
		const TSharedPtr<FJsonObject>* Condition = nullptr;
		FString Type;
		if (!Wait->TryGetObject(Condition) || !(*Condition)->TryGetStringField(TEXT("type"), Type) || Type.IsEmpty())
		{
			return Refuse(OutError, CortexErrorCodes::InvalidField, TEXT("observe.wait is an object of qa.wait_for params with a type"));
		}
		double Seconds = ObserveDefaultWaitSeconds;
		if ((*Condition)->HasField(TEXT("timeout"))
			&& (!(*Condition)->TryGetNumberField(TEXT("timeout"), Seconds) || !(Seconds >= 0.0 && Seconds <= ObserveMaxWaitSeconds)))
		{
			return Refuse(OutError, CortexErrorCodes::InvalidValue, TEXT("observe.wait.timeout is a number of seconds from 0 to 120"));
		}
		OutSpec.Wait = *Condition;
		OutSpec.BudgetSeconds = Seconds;
	}
	return true;
}

FCortexCommandResult FCortexObserve::CheckWait(FCortexCommandRouter& Router, const TSharedPtr<FJsonObject>& Wait)
{
	const TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->Values = Wait->Values;
	Params->SetBoolField(TEXT("_check_only"), true);
	FCortexCommandResult Result = Router.Execute(TEXT("qa.wait_for"), Params);

	// A missing actor or object may be what the action creates; only the shape of the condition is final.
	if (!Result.bSuccess
		&& (Result.ErrorCode == CortexErrorCodes::InvalidCondition || Result.ErrorCode == CortexErrorCodes::InvalidField))
	{
		Result.ErrorMessage = TEXT("observe.wait: ") + Result.ErrorMessage;
		return Result;
	}
	return FCortexCommandRouter::Success(nullptr);
}

FCortexCommandResult FCortexObserve::ReadScreen(FCortexCommandRouter& Router)
{
	const TSharedRef<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetBoolField(TEXT("compact"), true);
	Params->SetNumberField(TEXT("max_nodes"), ObserveScreenWidgets);
	return Router.Execute(TEXT("umg.get_live_tree"), Params);
}

FCortexCommandResult FCortexObserve::Compose(
	FCortexCommandRouter& Router,
	const TArray<FCortexCommandResult>& StepResults,
	const FCortexCommandResult& ScreenBefore,
	const int64 LogCursor)
{
	if (StepResults.IsEmpty())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::Timeout, TEXT("The observed command did not run in time"));
	}
	const FCortexCommandResult& Action = StepResults[0];
	if (!Action.bSuccess || IsTrue(Action.Data, TEXT("refused")))
	{
		return Action;
	}

	const TSharedPtr<FJsonObject> Changes = MakeShared<FJsonObject>();
	if (StepResults.Num() < 2)
	{
		Changes->SetBoolField(TEXT("timed_out"), true);
	}
	else
	{
		const FCortexCommandResult& Waited = StepResults[1];
		bool bMet = true;
		if (!Waited.bSuccess)
		{
			Changes->SetObjectField(TEXT("wait_error"), FailureJson(Waited));
			bMet = false;
		}
		else if (Waited.Data.IsValid())
		{
			Waited.Data->TryGetBoolField(TEXT("condition_met"), bMet);
		}
		if (!bMet)
		{
			Changes->SetBoolField(TEXT("condition_met"), false);
		}
	}

	const FCortexCommandResult ScreenAfter = ReadScreen(Router);
	const FCortexCommandResult& Unread = !ScreenBefore.bSuccess ? ScreenBefore : ScreenAfter;
	if (!Unread.bSuccess)
	{
		Changes->SetObjectField(TEXT("ui_error"), FailureJson(Unread));
	}
	else
	{
		DiffWidgets(ReadWidgets(ScreenBefore.Data), ReadWidgets(ScreenAfter.Data), *Changes);
		if (IsTrue(ScreenBefore.Data, TEXT("truncated")) || IsTrue(ScreenAfter.Data, TEXT("truncated")))
		{
			Changes->SetBoolField(TEXT("truncated"), true);
		}
	}

	const FCortexCommandResult Logs = FCortexLogSummary::Read(
		[&Router](const TSharedRef<FJsonObject>& Query) { return Router.Execute(TEXT("editor.get_recent_logs"), Query); },
		LogCursor);
	if (!Logs.bSuccess)
	{
		Changes->SetObjectField(TEXT("logs"), FailureJson(Logs));
	}
	else if (Logs.Data->GetNumberField(TEXT("errors")) + Logs.Data->GetNumberField(TEXT("warnings")) > 0
		|| Logs.Data->HasField(TEXT("lost")))
	{
		Logs.Data->RemoveField(TEXT("cursor"));
		Changes->SetObjectField(TEXT("logs"), Logs.Data);
	}

	FCortexCommandResult Result = Action;
	Result.Data = MakeShared<FJsonObject>();
	if (Action.Data.IsValid())
	{
		Result.Data->Values = Action.Data->Values;
	}
	Result.Data->SetObjectField(TEXT("changes"), Changes);
	return Result;
}
