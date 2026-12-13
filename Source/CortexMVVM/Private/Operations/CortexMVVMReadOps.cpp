#include "Operations/CortexMVVMReadOps.h"

#include "Blueprint/WidgetTree.h"
#include "CortexMVVMErrorCodes.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Extensions/MVVMViewBlueprintListViewBaseExtension.h"
#include "MVVMBlueprintView.h"
#include "MVVMBlueprintViewCondition.h"
#include "MVVMBlueprintPin.h"
#include "MVVMBlueprintViewConversionFunction.h"
#include "MVVMBlueprintViewEvent.h"
#include "MVVMEditorSubsystem.h"
#include "MVVMWidgetBlueprintExtension_View.h"
#include "Operations/CortexMVVMCommon.h"
#include "ScopedTransaction.h"
#include "Types/MVVMBindingMode.h"
#include "Types/MVVMConditionOperation.h"
#include "WidgetBlueprint.h"

namespace CortexMVVM
{
	namespace
	{
		FString BindingModeName(EMVVMBindingMode Mode)
		{
			switch (Mode)
			{
			case EMVVMBindingMode::OneTimeToDestination:
				return TEXT("one_time");
			case EMVVMBindingMode::OneWayToDestination:
				return TEXT("one_way");
			case EMVVMBindingMode::TwoWay:
				return TEXT("two_way");
			case EMVVMBindingMode::OneTimeToSource:
				return TEXT("one_time_to_source");
			case EMVVMBindingMode::OneWayToSource:
				return TEXT("one_way_to_source");
			default:
				return TEXT("unknown");
			}
		}

		FString ConditionOperationName(EMVVMConditionOperation Operation)
		{
			switch (Operation)
			{
			case EMVVMConditionOperation::Equal:
				return TEXT("equal");
			case EMVVMConditionOperation::NotEqual:
				return TEXT("not_equal");
			case EMVVMConditionOperation::MoreThan:
				return TEXT("more_than");
			case EMVVMConditionOperation::MoreThanOrEqual:
				return TEXT("more_than_or_equal");
			case EMVVMConditionOperation::LessThan:
				return TEXT("less_than");
			case EMVVMConditionOperation::LessThanOrEqual:
				return TEXT("less_than_or_equal");
			case EMVVMConditionOperation::BetweenInclusive:
				return TEXT("between_inclusive");
			default:
				return TEXT("unknown");
			}
		}

		TSharedPtr<FJsonValue> ConversionName(const UWidgetBlueprint* WidgetBlueprint, const UMVVMBlueprintViewConversionFunction* Conversion)
		{
			if (Conversion == nullptr)
			{
				return MakeShared<FJsonValueNull>();
			}
			const FMVVMBlueprintFunctionReference Function = Conversion->GetConversionFunction();
			(void)WidgetBlueprint;
			return MakeShared<FJsonValueString>(Function.ToString());
		}

		TArray<TSharedPtr<FJsonValue>> TextsToJson(const TArray<FText>& Texts)
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			for (const FText& Text : Texts)
			{
				Values.Add(MakeShared<FJsonValueString>(Text.ToString()));
			}
			return Values;
		}

		bool GetRawName(const UObject* Object, const TCHAR* PropertyName, FName& OutName)
		{
			const FNameProperty* Property = CastField<FNameProperty>(Object->GetClass()->FindPropertyByName(PropertyName));
			if (Property == nullptr)
			{
				return false;
			}
			OutName = Property->GetPropertyValue_InContainer(Object);
			return true;
		}

		bool GetRawGuid(const UObject* Object, const TCHAR* PropertyName, FGuid& OutGuid)
		{
			const FStructProperty* Property = CastField<FStructProperty>(Object->GetClass()->FindPropertyByName(PropertyName));
			if (Property == nullptr || Property->Struct != TBaseStructure<FGuid>::Get())
			{
				return false;
			}
			OutGuid = *Property->ContainerPtrToValuePtr<FGuid>(Object);
			return true;
		}
	}

	FString PathOrphanReason(
		const UWidgetBlueprint* WidgetBlueprint,
		const UMVVMBlueprintView* View,
		const FMVVMBlueprintPropertyPath& Path)
	{
		switch (Path.GetSource(WidgetBlueprint))
		{
		case EMVVMBlueprintFieldPathSource::Widget:
		{
			const bool bFound = WidgetBlueprint->WidgetTree != nullptr
				&& WidgetBlueprint->WidgetTree->FindWidget(Path.GetWidgetName()) != nullptr;
			if (!bFound)
			{
				return FString::Printf(TEXT("widget '%s' no longer exists"), *Path.GetWidgetName().ToString());
			}
			break;
		}
		case EMVVMBlueprintFieldPathSource::ViewModel:
			if (View->FindViewModel(Path.GetViewModelId()) == nullptr)
			{
				return TEXT("the viewmodel is no longer attached");
			}
			break;
		case EMVVMBlueprintFieldPathSource::SelfContext:
			break;
		default:
			return TEXT("the path has no source");
		}

		if (!Path.HasPaths())
		{
			return TEXT("the path names no field");
		}
		const UClass* Context = WidgetBlueprint->SkeletonGeneratedClass != nullptr
			? WidgetBlueprint->SkeletonGeneratedClass.Get()
			: WidgetBlueprint->GeneratedClass.Get();
		const TArray<UE::MVVM::FMVVMConstFieldVariant> Fields = Path.GetFields(Context);
		const TArrayView<const FMVVMBlueprintFieldPath> FieldPaths = Path.GetFieldPaths();
		for (int32 Index = 0; Index < FieldPaths.Num(); ++Index)
		{
			if (!Fields.IsValidIndex(Index) || Fields[Index].IsEmpty())
			{
				return FString::Printf(TEXT("field '%s' no longer exists"), *FieldPaths[Index].GetRawFieldName().ToString());
			}
		}
		return FString();
	}

	const FMVVMBlueprintPropertyPath* EffectiveSourcePath(
		const UWidgetBlueprint* WidgetBlueprint,
		const FMVVMBlueprintViewBinding& Binding)
	{
		const UMVVMBlueprintViewConversionFunction* Conversion = Binding.Conversion.GetConversionFunction(true);
		if (Conversion == nullptr)
		{
			return &Binding.SourcePath;
		}
		for (const FMVVMBlueprintPin& Pin : Conversion->GetPins())
		{
			if (Pin.UsedPathAsValue() && Pin.GetPath().GetSource(WidgetBlueprint) == EMVVMBlueprintFieldPathSource::ViewModel)
			{
				return &Pin.GetPath();
			}
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> DescribeBinding(
		const UWidgetBlueprint* WidgetBlueprint,
		const UMVVMBlueprintView* View,
		const FMVVMBlueprintViewBinding& Binding)
	{
		const FMVVMBlueprintPropertyPath* SourcePath = EffectiveSourcePath(WidgetBlueprint, Binding);
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetStringField(TEXT("binding_id"), Binding.BindingId.ToString(EGuidFormats::DigitsWithHyphens));
		Json->SetStringField(TEXT("mode"), BindingModeName(Binding.BindingType));
		Json->SetBoolField(TEXT("enabled"), Binding.bEnabled);
		Json->SetBoolField(TEXT("compile"), Binding.bCompile);
		Json->SetObjectField(TEXT("source"), DescribePath(WidgetBlueprint, View, SourcePath != nullptr ? *SourcePath : FMVVMBlueprintPropertyPath()));
		Json->SetObjectField(TEXT("destination"), DescribePath(WidgetBlueprint, View, Binding.DestinationPath));

		TSharedPtr<FJsonObject> Conversion = MakeShared<FJsonObject>();
		Conversion->SetField(TEXT("source_to_destination"), ConversionName(WidgetBlueprint, Binding.Conversion.GetConversionFunction(true)));
		Conversion->SetField(TEXT("destination_to_source"), ConversionName(WidgetBlueprint, Binding.Conversion.GetConversionFunction(false)));
		Json->SetObjectField(TEXT("conversion"), Conversion);

		// A forward conversion replaces the source path with its argument pins; a reverse conversion replaces the
		// destination path. The surviving endpoint is checked directly, the replaced one through every bound pin.
		const UMVVMBlueprintViewConversionFunction* Forward = Binding.Conversion.GetConversionFunction(true);
		const UMVVMBlueprintViewConversionFunction* Reverse = Binding.Conversion.GetConversionFunction(false);
		FString Orphan;
		if (Forward == nullptr)
		{
			Orphan = PathOrphanReason(WidgetBlueprint, View, Binding.SourcePath);
		}
		if (Orphan.IsEmpty() && Reverse == nullptr)
		{
			Orphan = PathOrphanReason(WidgetBlueprint, View, Binding.DestinationPath);
		}
		for (const UMVVMBlueprintViewConversionFunction* Function : {Forward, Reverse})
		{
			if (!Orphan.IsEmpty() || Function == nullptr)
			{
				continue;
			}
			if (!Function->IsValid(WidgetBlueprint))
			{
				Orphan = TEXT("the conversion function no longer exists");
				break;
			}
			for (const FMVVMBlueprintPin& Pin : Function->GetPins())
			{
				if (Pin.GetStatus() == EMVVMBlueprintPinStatus::Orphaned)
				{
					Orphan = FString::Printf(TEXT("conversion argument '%s' no longer exists"), *Pin.GetId().ToString());
				}
				else if (Pin.UsedPathAsValue())
				{
					Orphan = PathOrphanReason(WidgetBlueprint, View, Pin.GetPath());
				}
				if (!Orphan.IsEmpty())
				{
					break;
				}
			}
		}
		if (Forward != nullptr && SourcePath == nullptr && Orphan.IsEmpty())
		{
			Orphan = TEXT("the conversion function has no viewmodel argument");
		}
		const TArray<FText> Errors = View->GetBindingMessages(Binding.BindingId, UE::MVVM::EBindingMessageType::Error);
		const TArray<FText> Warnings = View->GetBindingMessages(Binding.BindingId, UE::MVVM::EBindingMessageType::Warning);
		Json->SetArrayField(TEXT("errors"), TextsToJson(Errors));
		Json->SetArrayField(TEXT("warnings"), TextsToJson(Warnings));
		Json->SetStringField(TEXT("state"), !Orphan.IsEmpty() ? TEXT("orphaned") : (!Errors.IsEmpty() ? TEXT("error") : (!Warnings.IsEmpty() ? TEXT("warning") : TEXT("ok"))));
		if (!Orphan.IsEmpty())
		{
			Json->SetStringField(TEXT("orphan_reason"), Orphan);
		}
		return Json;
	}

	TSharedPtr<FJsonObject> DescribeEvent(
		const UWidgetBlueprint* WidgetBlueprint,
		const UMVVMBlueprintView* View,
		const UMVVMBlueprintViewEvent* Event,
		int32 Index)
	{
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetNumberField(TEXT("event_index"), Index);
		Json->SetBoolField(TEXT("enabled"), Event->bEnabled);
		Json->SetBoolField(TEXT("compile"), Event->bCompile);
		Json->SetObjectField(TEXT("event"), DescribePath(WidgetBlueprint, View, Event->GetEventPath()));
		Json->SetObjectField(TEXT("handler"), DescribePath(WidgetBlueprint, View, Event->GetDestinationPath()));
		FString Orphan = PathOrphanReason(WidgetBlueprint, View, Event->GetEventPath());
		if (Orphan.IsEmpty())
		{
			Orphan = PathOrphanReason(WidgetBlueprint, View, Event->GetDestinationPath());
		}
		const TArray<FText> Errors = Event->GetCompilationMessages(UMVVMBlueprintViewEvent::EMessageType::Error);
		const TArray<FText> Warnings = Event->GetCompilationMessages(UMVVMBlueprintViewEvent::EMessageType::Warning);
		Json->SetArrayField(TEXT("errors"), TextsToJson(Errors));
		Json->SetArrayField(TEXT("warnings"), TextsToJson(Warnings));
		Json->SetStringField(TEXT("state"), !Orphan.IsEmpty() ? TEXT("orphaned") : (!Errors.IsEmpty() ? TEXT("error") : (!Warnings.IsEmpty() ? TEXT("warning") : TEXT("ok"))));
		if (!Orphan.IsEmpty())
		{
			Json->SetStringField(TEXT("orphan_reason"), Orphan);
		}
		return Json;
	}

	TSharedPtr<FJsonObject> DescribeCondition(
		const UWidgetBlueprint* WidgetBlueprint,
		const UMVVMBlueprintView* View,
		const UMVVMBlueprintViewCondition* Condition,
		int32 Index)
	{
		TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetNumberField(TEXT("condition_index"), Index);
		Json->SetBoolField(TEXT("enabled"), Condition->bEnabled);
		Json->SetBoolField(TEXT("compile"), Condition->bCompile);
		Json->SetObjectField(TEXT("source"), DescribePath(WidgetBlueprint, View, Condition->GetConditionPath()));
		Json->SetObjectField(TEXT("destination"), DescribePath(WidgetBlueprint, View, Condition->GetDestinationPath()));
		Json->SetStringField(TEXT("op"), ConditionOperationName(Condition->GetOperation()));
		Json->SetNumberField(TEXT("value"), Condition->GetOperationValue());
		Json->SetNumberField(TEXT("max_value"), Condition->GetOperationMaxValue());
		FString Orphan = PathOrphanReason(WidgetBlueprint, View, Condition->GetConditionPath());
		if (Orphan.IsEmpty())
		{
			Orphan = PathOrphanReason(WidgetBlueprint, View, Condition->GetDestinationPath());
		}
		const TArray<FText> Errors = Condition->GetCompilationMessages(UMVVMBlueprintViewCondition::EMessageType::Error);
		const TArray<FText> Warnings = Condition->GetCompilationMessages(UMVVMBlueprintViewCondition::EMessageType::Warning);
		Json->SetArrayField(TEXT("errors"), TextsToJson(Errors));
		Json->SetArrayField(TEXT("warnings"), TextsToJson(Warnings));
		Json->SetStringField(TEXT("state"), !Orphan.IsEmpty() ? TEXT("orphaned") : (!Errors.IsEmpty() ? TEXT("error") : (!Warnings.IsEmpty() ? TEXT("warning") : TEXT("ok"))));
		if (!Orphan.IsEmpty())
		{
			Json->SetStringField(TEXT("orphan_reason"), Orphan);
		}
		return Json;
	}

	namespace
	{
		TArray<TSharedPtr<FJsonValue>> DescribeViewModels(const UMVVMBlueprintView* View)
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			for (const FMVVMBlueprintViewModelContext& Context : View->GetViewModels())
			{
				TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
				Json->SetStringField(TEXT("name"), Context.GetViewModelName().ToString());
				Json->SetStringField(TEXT("viewmodel_id"), Context.GetViewModelId().ToString(EGuidFormats::DigitsWithHyphens));
				Json->SetStringField(TEXT("class"), Context.GetViewModelClass() != nullptr ? Context.GetViewModelClass()->GetPathName() : FString());
				Json->SetStringField(TEXT("creation_type"), CreationTypeName(Context.CreationType));
				Values.Add(MakeShared<FJsonValueObject>(Json));
			}
			return Values;
		}

		TArray<TSharedPtr<FJsonValue>> DescribeExtensions(const UWidgetBlueprint* WidgetBlueprint, const UMVVMBlueprintView* View)
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			UMVVMWidgetBlueprintExtension_View* Extension = UMVVMWidgetBlueprintExtension_View::GetExtension<UMVVMWidgetBlueprintExtension_View>(WidgetBlueprint);
			if (Extension == nullptr)
			{
				return Values;
			}
			for (UMVVMBlueprintViewExtension* Item : Extension->GetAllBlueprintExtensions())
			{
				const UMVVMBlueprintViewExtension_ListViewBase* ListExtension = Cast<UMVVMBlueprintViewExtension_ListViewBase>(Item);
				if (ListExtension == nullptr)
				{
					continue;
				}
				TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
				FName WidgetName;
				Json->SetStringField(TEXT("kind"), TEXT("list_view"));
				Json->SetStringField(TEXT("widget"), GetRawName(ListExtension, TEXT("WidgetName"), WidgetName) ? WidgetName.ToString() : FString());
				const FGuid EntryId = ListExtension->GetEntryViewModelId();
				Json->SetStringField(TEXT("entry_viewmodel_id"), EntryId.IsValid() ? EntryId.ToString(EGuidFormats::DigitsWithHyphens) : FString());
				Values.Add(MakeShared<FJsonValueObject>(Json));
			}
			(void)View;
			return Values;
		}
	}

	FCortexCommandResult ListBindings(const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCommandResult Error;
		FString AssetPath;
		if (!RequireString(Params, TEXT("widget_blueprint"), AssetPath, Error))
		{
			return Error;
		}
		bool bCompile = false;
		if (!OptionalBool(Params, TEXT("compile"), bCompile, Error))
		{
			return Error;
		}

		UWidgetBlueprint* WidgetBlueprint = LoadWidgetBlueprint(AssetPath, Error);
		if (WidgetBlueprint == nullptr)
		{
			return Error;
		}
		UMVVMEditorSubsystem* Subsystem = GetEditorSubsystem(Error);
		if (Subsystem == nullptr)
		{
			return Error;
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("widget_blueprint"), WidgetBlueprint->GetPathName());
		if (bCompile)
		{
			Data->SetObjectField(TEXT("compile"), CompileAndReport(WidgetBlueprint));
		}

		const UMVVMBlueprintView* View = Subsystem->GetView(WidgetBlueprint);
		const bool bCompiled = WidgetBlueprint->Status == BS_UpToDate || WidgetBlueprint->Status == BS_UpToDateWithWarnings;
		Data->SetStringField(TEXT("blueprint_status"), BlueprintStatusName(static_cast<uint8>(WidgetBlueprint->Status)));
		Data->SetBoolField(TEXT("compiled"), bCompiled);
		Data->SetBoolField(TEXT("has_view"), View != nullptr);
		if (View == nullptr)
		{
			Data->SetArrayField(TEXT("viewmodels"), {});
			Data->SetArrayField(TEXT("bindings"), {});
			Data->SetArrayField(TEXT("events"), {});
			Data->SetArrayField(TEXT("conditions"), {});
			Data->SetArrayField(TEXT("extensions"), {});
			Data->SetNumberField(TEXT("orphaned_count"), 0);
			Data->SetNumberField(TEXT("error_count"), 0);
			Data->SetBoolField(TEXT("messages_current"), bCompiled);
			return FCortexCommandRouter::Success(Data);
		}

		int32 OrphanedCount = 0;
		int32 ErrorCount = 0;
		auto Tally = [&OrphanedCount, &ErrorCount](const TSharedPtr<FJsonObject>& Entry)
		{
			FString State;
			Entry->TryGetStringField(TEXT("state"), State);
			OrphanedCount += State == TEXT("orphaned") ? 1 : 0;
			ErrorCount += State == TEXT("error") ? 1 : 0;
		};

		TArray<TSharedPtr<FJsonValue>> Bindings;
		for (const FMVVMBlueprintViewBinding& Binding : View->GetBindings())
		{
			TSharedPtr<FJsonObject> Entry = DescribeBinding(WidgetBlueprint, View, Binding);
			Tally(Entry);
			Bindings.Add(MakeShared<FJsonValueObject>(Entry));
		}
		TArray<TSharedPtr<FJsonValue>> Events;
		int32 EventIndex = 0;
		for (const TObjectPtr<UMVVMBlueprintViewEvent>& Event : View->GetEvents())
		{
			TSharedPtr<FJsonObject> Entry = DescribeEvent(WidgetBlueprint, View, Event, EventIndex++);
			Tally(Entry);
			Events.Add(MakeShared<FJsonValueObject>(Entry));
		}
		TArray<TSharedPtr<FJsonValue>> Conditions;
		int32 ConditionIndex = 0;
		for (const TObjectPtr<UMVVMBlueprintViewCondition>& Condition : View->GetConditions())
		{
			TSharedPtr<FJsonObject> Entry = DescribeCondition(WidgetBlueprint, View, Condition, ConditionIndex++);
			Tally(Entry);
			Conditions.Add(MakeShared<FJsonValueObject>(Entry));
		}

		Data->SetArrayField(TEXT("viewmodels"), DescribeViewModels(View));
		Data->SetArrayField(TEXT("bindings"), Bindings);
		Data->SetArrayField(TEXT("events"), Events);
		Data->SetArrayField(TEXT("conditions"), Conditions);
		Data->SetArrayField(TEXT("extensions"), DescribeExtensions(WidgetBlueprint, View));
		Data->SetNumberField(TEXT("orphaned_count"), OrphanedCount);
		Data->SetNumberField(TEXT("error_count"), ErrorCount);
		Data->SetBoolField(TEXT("messages_current"), bCompiled);
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult Repair(const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCommandResult Error;
		FString AssetPath;
		if (!RequireString(Params, TEXT("widget_blueprint"), AssetPath, Error))
		{
			return Error;
		}
		FFinishOptions Options;
		if (!ReadFinishOptions(Params, Options, Error))
		{
			return Error;
		}
		Options.bCompile = true;

		UWidgetBlueprint* WidgetBlueprint = LoadWidgetBlueprint(AssetPath, Error);
		if (WidgetBlueprint == nullptr)
		{
			return Error;
		}
		UMVVMEditorSubsystem* Subsystem = GetEditorSubsystem(Error);
		if (Subsystem == nullptr)
		{
			return Error;
		}
		UMVVMBlueprintView* View = Subsystem->GetView(WidgetBlueprint);
		if (View == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::NoView,
				FString::Printf(TEXT("%s has no viewmodel view; nothing to repair"), *WidgetBlueprint->GetName()));
		}

		const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("Cortex: Repair MVVM bindings %s"), *WidgetBlueprint->GetName())));
		WidgetBlueprint->Modify();

		TArray<TSharedPtr<FJsonValue>> Orphaned;
		int32 Regenerated = 0;
		auto ReportOrphan = [&Orphaned](const TCHAR* Kind, const TSharedPtr<FJsonObject>& Entry)
		{
			TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
			Json->SetStringField(TEXT("kind"), Kind);
			FString Id;
			if (Entry->TryGetStringField(TEXT("binding_id"), Id))
			{
				Json->SetStringField(TEXT("binding_id"), Id);
			}
			double Index = 0.0;
			if (Entry->TryGetNumberField(TEXT("event_index"), Index) || Entry->TryGetNumberField(TEXT("condition_index"), Index))
			{
				Json->SetNumberField(TEXT("index"), Index);
			}
			FString Reason;
			Entry->TryGetStringField(TEXT("orphan_reason"), Reason);
			Json->SetStringField(TEXT("reason"), Reason);
			Json->SetObjectField(TEXT("binding"), Entry);
			Orphaned.Add(MakeShared<FJsonValueObject>(Json));
		};

		// Orphans are reported and left untouched: regenerating a wrapper from a path that no longer resolves
		// is what corrupts the blueprint.
		for (FMVVMBlueprintViewBinding& Binding : View->GetBindings())
		{
			const TSharedPtr<FJsonObject> Entry = DescribeBinding(WidgetBlueprint, View, Binding);
			FString State;
			Entry->TryGetStringField(TEXT("state"), State);
			if (State == TEXT("orphaned"))
			{
				ReportOrphan(TEXT("binding"), Entry);
				continue;
			}
			for (const bool bSourceToDestination : {true, false})
			{
				if (UMVVMBlueprintViewConversionFunction* Conversion = Binding.Conversion.GetConversionFunction(bSourceToDestination))
				{
					if (Conversion->NeedsWrapperGraph(WidgetBlueprint))
					{
						Conversion->RecreateWrapperGraph(WidgetBlueprint);
						++Regenerated;
					}
				}
			}
		}
		int32 EventIndex = 0;
		for (UMVVMBlueprintViewEvent* Event : View->GetEvents())
		{
			const TSharedPtr<FJsonObject> Entry = DescribeEvent(WidgetBlueprint, View, Event, EventIndex++);
			FString State;
			Entry->TryGetStringField(TEXT("state"), State);
			if (State == TEXT("orphaned"))
			{
				ReportOrphan(TEXT("event"), Entry);
				continue;
			}
			Event->RecreateWrapperGraph();
			++Regenerated;
		}
		int32 ConditionIndex = 0;
		for (UMVVMBlueprintViewCondition* Condition : View->GetConditions())
		{
			const TSharedPtr<FJsonObject> Entry = DescribeCondition(WidgetBlueprint, View, Condition, ConditionIndex++);
			FString State;
			Entry->TryGetStringField(TEXT("state"), State);
			if (State == TEXT("orphaned"))
			{
				ReportOrphan(TEXT("condition"), Entry);
				continue;
			}
			Condition->RecreateWrapperGraph();
			++Regenerated;
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("widget_blueprint"), WidgetBlueprint->GetPathName());
		Data->SetNumberField(TEXT("regenerated_wrapper_count"), Regenerated);
		Data->SetNumberField(TEXT("orphaned_count"), Orphaned.Num());
		Data->SetArrayField(TEXT("orphaned"), Orphaned);
		if (!FinishMutation(WidgetBlueprint, Options, Data, Error))
		{
			return Error;
		}
		return FCortexCommandRouter::Success(Data);
	}
}
