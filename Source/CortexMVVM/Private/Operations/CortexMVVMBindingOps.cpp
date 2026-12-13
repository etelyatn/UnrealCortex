#include "Operations/CortexMVVMBindingOps.h"

#include "Bindings/MVVMBindingHelper.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/IUserObjectListEntry.h"
#include "Components/ListViewBase.h"
#include "CortexMVVMErrorCodes.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Extensions/MVVMViewBlueprintListViewBaseExtension.h"
#include "MVVMBlueprintFunctionReference.h"
#include "MVVMBlueprintView.h"
#include "MVVMBlueprintViewModelContext.h"
#include "MVVMBlueprintViewCondition.h"
#include "MVVMDeveloperProjectSettings.h"
#include "MVVMBlueprintViewEvent.h"
#include "MVVMEditorSubsystem.h"
#include "MVVMWidgetBlueprintExtension_View.h"
#include "Operations/CortexMVVMCommon.h"
#include "Operations/CortexMVVMReadOps.h"
#include "ScopedTransaction.h"
#include "Types/MVVMBindingMode.h"
#include "Types/MVVMConditionOperation.h"
#include "WidgetBlueprint.h"

namespace CortexMVVM
{
	namespace
	{
		bool ParseBindingMode(const FString& Text, EMVVMBindingMode& OutMode)
		{
			if (Text == TEXT("one_time"))
			{
				OutMode = EMVVMBindingMode::OneTimeToDestination;
			}
			else if (Text == TEXT("one_way"))
			{
				OutMode = EMVVMBindingMode::OneWayToDestination;
			}
			else if (Text == TEXT("two_way"))
			{
				OutMode = EMVVMBindingMode::TwoWay;
			}
			else
			{
				return false;
			}
			return true;
		}

		bool ParseConditionOperation(const FString& Text, EMVVMConditionOperation& OutOperation)
		{
			static const TPair<const TCHAR*, EMVVMConditionOperation> Names[] = {
				{TEXT("equal"), EMVVMConditionOperation::Equal},
				{TEXT("=="), EMVVMConditionOperation::Equal},
				{TEXT("not_equal"), EMVVMConditionOperation::NotEqual},
				{TEXT("!="), EMVVMConditionOperation::NotEqual},
				{TEXT("more_than"), EMVVMConditionOperation::MoreThan},
				{TEXT(">"), EMVVMConditionOperation::MoreThan},
				{TEXT("more_than_or_equal"), EMVVMConditionOperation::MoreThanOrEqual},
				{TEXT(">="), EMVVMConditionOperation::MoreThanOrEqual},
				{TEXT("less_than"), EMVVMConditionOperation::LessThan},
				{TEXT("<"), EMVVMConditionOperation::LessThan},
				{TEXT("less_than_or_equal"), EMVVMConditionOperation::LessThanOrEqual},
				{TEXT("<="), EMVVMConditionOperation::LessThanOrEqual},
				{TEXT("between_inclusive"), EMVVMConditionOperation::BetweenInclusive},
				{TEXT("between"), EMVVMConditionOperation::BetweenInclusive},
			};
			for (const TPair<const TCHAR*, EMVVMConditionOperation>& Name : Names)
			{
				if (Text == Name.Key)
				{
					OutOperation = Name.Value;
					return true;
				}
			}
			return false;
		}

		/** "ClassName:FunctionName" or "/Script/Module.ClassName:FunctionName". */
		const UFunction* ResolveConversionFunction(const FString& Reference, FCortexCommandResult& OutError)
		{
			FString ClassText;
			FString FunctionText;
			if (!Reference.Split(TEXT(":"), &ClassText, &FunctionText) || ClassText.IsEmpty() || FunctionText.IsEmpty())
			{
				OutError = FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("conversion must be 'ClassName:FunctionName', got '%s'"), *Reference));
				return nullptr;
			}
			UClass* Class = ClassText.StartsWith(TEXT("/"))
				? FindObject<UClass>(nullptr, *ClassText)
				: FindFirstObject<UClass>(*ClassText, EFindFirstObjectOptions::NativeFirst);
			const UFunction* Function = Class != nullptr ? Class->FindFunctionByName(FName(*FunctionText)) : nullptr;
			if (Function == nullptr)
			{
				OutError = FCortexCommandRouter::Error(
					CortexMVVMErrorCodes::InvalidConversion,
					FString::Printf(TEXT("Conversion function not found: %s"), *Reference));
			}
			return Function;
		}

		TSharedPtr<FJsonObject> ErrorDetails(const TCHAR* Key, const TArray<FString>& Values)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			TArray<TSharedPtr<FJsonValue>> Array;
			for (const FString& Value : Values)
			{
				Array.Add(MakeShared<FJsonValueString>(Value));
			}
			Details->SetArrayField(Key, Array);
			return Details;
		}
	}

	FCortexCommandResult Attach(const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCommandResult Error;
		FString WidgetPath;
		FString ViewModelRef;
		if (!RequireString(Params, TEXT("widget_blueprint"), WidgetPath, Error)
			|| !RequireString(Params, TEXT("viewmodel"), ViewModelRef, Error))
		{
			return Error;
		}
		FString Name;
		bool bHasName = false;
		if (!OptionalString(Params, TEXT("name"), Name, bHasName, Error))
		{
			return Error;
		}
		FString CreationText;
		bool bHasCreation = false;
		FString GlobalIdentifier;
		bool bHasGlobalIdentifier = false;
		if (!OptionalString(Params, TEXT("creation_type"), CreationText, bHasCreation, Error)
			|| !OptionalString(Params, TEXT("global_identifier"), GlobalIdentifier, bHasGlobalIdentifier, Error))
		{
			return Error;
		}
		EMVVMBlueprintViewModelContextCreationType Creation = EMVVMBlueprintViewModelContextCreationType::Manual;
		if (bHasCreation)
		{
			if (CreationText == TEXT("manual"))
			{
				Creation = EMVVMBlueprintViewModelContextCreationType::Manual;
			}
			else if (CreationText == TEXT("create_instance"))
			{
				Creation = EMVVMBlueprintViewModelContextCreationType::CreateInstance;
			}
			else if (CreationText == TEXT("global"))
			{
				Creation = EMVVMBlueprintViewModelContextCreationType::GlobalViewModelCollection;
			}
			else
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("Unknown creation_type '%s'. Use manual, create_instance or global"), *CreationText));
			}
			if (Creation == EMVVMBlueprintViewModelContextCreationType::GlobalViewModelCollection && !bHasGlobalIdentifier)
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("creation_type global requires global_identifier"));
			}
		}
		FFinishOptions Options;
		if (!ReadFinishOptions(Params, Options, Error))
		{
			return Error;
		}

		UWidgetBlueprint* WidgetBlueprint = LoadWidgetBlueprint(WidgetPath, Error);
		UClass* ViewModelClass = WidgetBlueprint != nullptr ? ResolveViewModelClass(ViewModelRef, Error) : nullptr;
		UMVVMEditorSubsystem* Subsystem = ViewModelClass != nullptr ? GetEditorSubsystem(Error) : nullptr;
		if (Subsystem == nullptr)
		{
			return Error;
		}

		if (bHasName)
		{
			if (const UMVVMBlueprintView* Existing = Subsystem->GetView(WidgetBlueprint))
			{
				if (Existing->FindViewModel(FName(*Name)) != nullptr)
				{
					return FCortexCommandRouter::Error(
						CortexMVVMErrorCodes::ViewModelExists,
						FString::Printf(TEXT("A viewmodel named '%s' is already attached to %s"), *Name, *WidgetBlueprint->GetName()));
				}
			}
			// The engine's rename accepts names that collide with widgets or members; the viewmodel becomes a
			// member variable of the widget class, so check that before anything is attached.
			const FName NameValue(*Name);
			const UClass* Skeleton = WidgetBlueprint->SkeletonGeneratedClass;
			const bool bIdentifier = FName::IsValidXName(Name, INVALID_OBJECTNAME_CHARACTERS) && !Name.Contains(TEXT(" "))
				&& !FChar::IsDigit(Name[0]);
			const bool bTaken = (WidgetBlueprint->WidgetTree != nullptr && WidgetBlueprint->WidgetTree->FindWidget(NameValue) != nullptr)
				|| (Skeleton != nullptr && (Skeleton->FindPropertyByName(NameValue) != nullptr || Skeleton->FindFunctionByName(NameValue) != nullptr))
				|| FBlueprintEditorUtils::FindNewVariableIndex(WidgetBlueprint, NameValue) != INDEX_NONE;
			if (!bIdentifier || bTaken)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(
						TEXT("'%s' is not usable as a viewmodel name in %s: %s"),
						*Name, *WidgetBlueprint->GetName(),
						bIdentifier ? TEXT("a widget, variable or function already has that name") : TEXT("use letters, digits and underscores, not starting with a digit")));
			}
		}
		if (bHasCreation)
		{
			if (!UE::MVVM::GetAllowedContextCreationType(ViewModelClass).Contains(Creation))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("creation_type '%s' is not allowed for %s"), *CreationText, *ViewModelClass->GetName()));
			}
			if (Creation == EMVVMBlueprintViewModelContextCreationType::CreateInstance && ViewModelClass->HasAnyClassFlags(CLASS_Abstract))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("creation_type create_instance cannot instantiate the abstract class %s; attach a viewmodel Blueprint"), *ViewModelClass->GetName()));
			}
			if (Creation == EMVVMBlueprintViewModelContextCreationType::GlobalViewModelCollection && FName(*GlobalIdentifier).IsNone())
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("global_identifier must name a global viewmodel"));
			}
		}

		FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("Cortex: Attach viewmodel to %s"), *WidgetBlueprint->GetName())));
		WidgetBlueprint->Modify();
		UMVVMBlueprintView* View = Subsystem->RequestView(WidgetBlueprint);
		const FGuid ViewModelId = Subsystem->AddViewModel(WidgetBlueprint, ViewModelClass);
		FMVVMBlueprintViewModelContext* MutableContext = View != nullptr ? View->FindViewModel(ViewModelId) : nullptr;
		const FMVVMBlueprintViewModelContext* Context = MutableContext;
		if (Context == nullptr)
		{
			Transaction.Cancel();
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("The engine did not attach %s to %s"), *ViewModelClass->GetName(), *WidgetBlueprint->GetName()));
		}
		if (bHasCreation)
		{
			View->Modify();
			MutableContext->CreationType = Creation;
			if (Creation == EMVVMBlueprintViewModelContextCreationType::GlobalViewModelCollection)
			{
				MutableContext->GlobalViewModelIdentifier = FName(*GlobalIdentifier);
			}
		}
		if (bHasName && Context->GetViewModelName().ToString() != Name)
		{
			FText RenameError;
			if (!Subsystem->RenameViewModel(WidgetBlueprint, Context->GetViewModelName(), FName(*Name), RenameError))
			{
				Transaction.Cancel();
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("Cannot name the viewmodel '%s': %s"), *Name, *RenameError.ToString()));
			}
			Context = View->FindViewModel(ViewModelId);
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("widget_blueprint"), WidgetBlueprint->GetPathName());
		Data->SetStringField(TEXT("viewmodel_name"), Context->GetViewModelName().ToString());
		Data->SetStringField(TEXT("viewmodel_id"), ViewModelId.ToString(EGuidFormats::DigitsWithHyphens));
		Data->SetStringField(TEXT("viewmodel_class"), ViewModelClass->GetPathName());
		Data->SetStringField(TEXT("creation_type"), CreationTypeName(Context->CreationType));
		if (!FinishMutation(WidgetBlueprint, Options, Data, Error))
		{
			return Error;
		}
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult BindProperty(const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCommandResult Error;
		FString WidgetPath;
		FString WidgetName;
		FString WidgetProperty;
		FString ViewModelRef;
		FString ViewModelProperty;
		if (!RequireString(Params, TEXT("widget_blueprint"), WidgetPath, Error)
			|| !RequireString(Params, TEXT("widget"), WidgetName, Error)
			|| !RequireString(Params, TEXT("widget_property"), WidgetProperty, Error)
			|| !RequireString(Params, TEXT("viewmodel"), ViewModelRef, Error)
			|| !RequireString(Params, TEXT("vm_property"), ViewModelProperty, Error))
		{
			return Error;
		}
		FString ConversionRef;
		bool bHasConversion = false;
		FString ModeText;
		bool bHasMode = false;
		if (!OptionalString(Params, TEXT("conversion"), ConversionRef, bHasConversion, Error)
			|| !OptionalString(Params, TEXT("mode"), ModeText, bHasMode, Error))
		{
			return Error;
		}
		FFinishOptions Options;
		if (!ReadFinishOptions(Params, Options, Error))
		{
			return Error;
		}
		EMVVMBindingMode Mode = EMVVMBindingMode::OneWayToDestination;
		if (bHasMode && !ParseBindingMode(ModeText, Mode))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Unknown mode '%s'. Use one_time, one_way or two_way"), *ModeText));
		}

		UWidgetBlueprint* WidgetBlueprint = LoadWidgetBlueprint(WidgetPath, Error);
		UMVVMEditorSubsystem* Subsystem = WidgetBlueprint != nullptr ? GetEditorSubsystem(Error) : nullptr;
		if (Subsystem == nullptr)
		{
			return Error;
		}
		UMVVMBlueprintView* View = Subsystem->GetView(WidgetBlueprint);
		if (View == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::NoView,
				FString::Printf(TEXT("%s has no viewmodel attached; call mvvm.attach first"), *WidgetBlueprint->GetName()));
		}

		const FMVVMBlueprintViewModelContext* Context = FindViewModelContext(View, ViewModelRef, Error);
		if (Context == nullptr)
		{
			return Error;
		}
		UE::MVVM::FMVVMConstFieldVariant SourceField;
		if (!ResolveViewModelField(*Context, ViewModelProperty, false, SourceField, Error))
		{
			return Error;
		}
		UWidget* Widget = nullptr;
		UE::MVVM::FMVVMConstFieldVariant DestinationField;
		if (!ResolveWidgetField(WidgetBlueprint, WidgetName, WidgetProperty, EWidgetFieldKind::PropertyOrFunction, Widget, DestinationField, Error))
		{
			return Error;
		}

		if (!UE::MVVM::BindingHelper::IsValidForSourceBinding(SourceField))
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::InvalidBinding,
				FString::Printf(TEXT("'%s' cannot be a binding source: it must be a field-notify property or a getter function"), *ViewModelProperty));
		}
		if (!UE::MVVM::BindingHelper::IsValidForDestinationBinding(DestinationField))
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::InvalidBinding,
				FString::Printf(TEXT("'%s.%s' cannot be a binding destination: it must be a writable property or a one-argument function"), *WidgetName, *WidgetProperty));
		}
		if (Mode != EMVVMBindingMode::OneTimeToDestination && !IsFieldNotifyField(Context->GetViewModelClass(), SourceField.GetName()))
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::InvalidBinding,
				FString::Printf(
					TEXT("'%s' is not a Field Notify field of %s, so a %s binding would only run once; add it with add_property notify=true, or use mode one_time"),
					*ViewModelProperty, *Context->GetViewModelClass()->GetName(), ModeText.IsEmpty() ? TEXT("one_way") : *ModeText));
		}
		if (Mode == EMVVMBindingMode::TwoWay)
		{
			if (bHasConversion)
			{
				return FCortexCommandRouter::Error(
					CortexMVVMErrorCodes::InvalidBinding,
					TEXT("The engine does not support a conversion function on a two_way binding; use one_way with a conversion"));
			}
			if (!UE::MVVM::BindingHelper::IsValidForSourceBinding(DestinationField)
				|| !UE::MVVM::BindingHelper::IsValidForDestinationBinding(SourceField))
			{
				return FCortexCommandRouter::Error(
					CortexMVVMErrorCodes::InvalidBinding,
					FString::Printf(TEXT("two_way needs %s.%s readable and %s writable"), *WidgetName, *WidgetProperty, *ViewModelProperty));
			}
		}

		const FMVVMBlueprintPropertyPath SourcePath = MakeViewModelPath(WidgetBlueprint, *Context, SourceField);
		const FMVVMBlueprintPropertyPath DestinationPath = MakeWidgetPath(WidgetBlueprint, WidgetName, DestinationField);

		for (const FMVVMBlueprintViewBinding& Existing : View->GetBindings())
		{
			const FMVVMBlueprintPropertyPath* ExistingSource = EffectiveSourcePath(WidgetBlueprint, Existing);
			if (ExistingSource != nullptr && *ExistingSource == SourcePath && Existing.DestinationPath == DestinationPath)
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("binding_id"), Existing.BindingId.ToString(EGuidFormats::DigitsWithHyphens));
				return FCortexCommandRouter::Error(
					CortexMVVMErrorCodes::BindingExists,
					FString::Printf(TEXT("%s.%s is already bound from %s.%s"), *WidgetName, *WidgetProperty, *Context->GetViewModelName().ToString(), *ViewModelProperty),
					Details);
			}
		}

		const TValueOrError<const FProperty*, FText> SourceType = UE::MVVM::BindingHelper::TryGetPropertyTypeForSourceBinding(SourceField);
		const TValueOrError<const FProperty*, FText> DestinationType = UE::MVVM::BindingHelper::TryGetPropertyTypeForDestinationBinding(DestinationField);
		if (SourceType.HasError() || DestinationType.HasError())
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::InvalidBinding,
				SourceType.HasError() ? SourceType.GetError().ToString() : DestinationType.GetError().ToString());
		}

		const UFunction* Conversion = nullptr;
		if (bHasConversion)
		{
			Conversion = ResolveConversionFunction(ConversionRef, Error);
			if (Conversion == nullptr)
			{
				return Error;
			}
			if (!Subsystem->IsValidConversionFunction(WidgetBlueprint, Conversion, SourcePath, DestinationPath))
			{
				return FCortexCommandRouter::Error(
					CortexMVVMErrorCodes::InvalidConversion,
					FString::Printf(
						TEXT("%s cannot convert %s to %s"),
						*ConversionRef,
						*SourceType.GetValue()->GetCPPType(),
						*DestinationType.GetValue()->GetCPPType()));
			}
		}
		else if (!UE::MVVM::BindingHelper::ArePropertiesCompatible(SourceType.GetValue(), DestinationType.GetValue())
			|| (Mode == EMVVMBindingMode::TwoWay
				&& !UE::MVVM::BindingHelper::ArePropertiesCompatible(DestinationType.GetValue(), SourceType.GetValue())))
		{
			TArray<FString> Candidates;
			for (const UE::MVVM::FConversionFunctionValue& Candidate :
				Subsystem->GetConversionFunctions(WidgetBlueprint, SourceType.GetValue(), DestinationType.GetValue()))
			{
				if (Candidate.IsFunction())
				{
					Candidates.Add(FString::Printf(TEXT("%s:%s"), *Candidate.GetFunction()->GetOwnerClass()->GetName(), *Candidate.GetFunction()->GetName()));
				}
				if (Candidates.Num() >= 20)
				{
					break;
				}
			}
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::ConversionRequired,
				FString::Printf(
					TEXT("%s.%s (%s) is not compatible with %s.%s (%s); pass conversion as 'ClassName:FunctionName'"),
					*Context->GetViewModelName().ToString(),
					*ViewModelProperty,
					*SourceType.GetValue()->GetCPPType(),
					*WidgetName,
					*WidgetProperty,
					*DestinationType.GetValue()->GetCPPType()),
				ErrorDetails(TEXT("candidates"), Candidates));
		}

		FMVVMBlueprintPinId ConversionArgument;
		if (Conversion != nullptr)
		{
			// The source feeds the conversion function's first compatible argument, as the binding panel does.
			const TArray<FMVVMBlueprintPinId> Pins = Subsystem->GetConversionFunctionPins(
				WidgetBlueprint, UE::MVVM::FConversionFunctionValue(Conversion), SourceType.GetValue());
			if (Pins.IsEmpty())
			{
				return FCortexCommandRouter::Error(
					CortexMVVMErrorCodes::InvalidConversion,
					FString::Printf(TEXT("%s has no argument that accepts %s"), *ConversionRef, *SourceType.GetValue()->GetCPPType()));
			}
			ConversionArgument = Pins[0];
		}

		const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("Cortex: Bind %s.%s"), *WidgetName, *WidgetProperty)));
		WidgetBlueprint->Modify();
		FMVVMBlueprintViewBinding& Binding = Subsystem->AddBinding(WidgetBlueprint);
		Subsystem->SetSourcePathForBinding(WidgetBlueprint, Binding, SourcePath);
		Subsystem->SetDestinationPathForBinding(WidgetBlueprint, Binding, DestinationPath, false);
		Subsystem->SetBindingTypeForBinding(WidgetBlueprint, Binding, Mode);
		if (Conversion != nullptr)
		{
			Subsystem->SetSourceToDestinationConversionFunction(
				WidgetBlueprint, Binding, FMVVMBlueprintFunctionReference(WidgetBlueprint, Conversion));
			Subsystem->SetPathForConversionFunctionArgument(WidgetBlueprint, Binding, ConversionArgument, SourcePath, true);
		}
		const FGuid BindingId = Binding.BindingId;

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("widget_blueprint"), WidgetBlueprint->GetPathName());
		if (!FinishMutation(WidgetBlueprint, Options, Data, Error))
		{
			return Error;
		}
		if (const FMVVMBlueprintViewBinding* Created = View->GetBinding(BindingId))
		{
			Data->SetObjectField(TEXT("binding"), DescribeBinding(WidgetBlueprint, View, *Created));
		}
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult BindEvent(const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCommandResult Error;
		FString WidgetPath;
		FString WidgetName;
		FString EventName;
		FString ViewModelRef;
		FString Handler;
		if (!RequireString(Params, TEXT("widget_blueprint"), WidgetPath, Error)
			|| !RequireString(Params, TEXT("widget"), WidgetName, Error)
			|| !RequireString(Params, TEXT("event"), EventName, Error)
			|| !RequireString(Params, TEXT("viewmodel"), ViewModelRef, Error)
			|| !RequireString(Params, TEXT("handler"), Handler, Error))
		{
			return Error;
		}
		FFinishOptions Options;
		if (!ReadFinishOptions(Params, Options, Error))
		{
			return Error;
		}

		UWidgetBlueprint* WidgetBlueprint = LoadWidgetBlueprint(WidgetPath, Error);
		UMVVMEditorSubsystem* Subsystem = WidgetBlueprint != nullptr ? GetEditorSubsystem(Error) : nullptr;
		if (Subsystem == nullptr)
		{
			return Error;
		}
		UMVVMBlueprintView* View = Subsystem->GetView(WidgetBlueprint);
		if (View == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::NoView,
				FString::Printf(TEXT("%s has no viewmodel attached; call mvvm.attach first"), *WidgetBlueprint->GetName()));
		}
		const FMVVMBlueprintViewModelContext* Context = FindViewModelContext(View, ViewModelRef, Error);
		if (Context == nullptr)
		{
			return Error;
		}

		UWidget* Widget = nullptr;
		UE::MVVM::FMVVMConstFieldVariant EventField;
		UE::MVVM::FMVVMConstFieldVariant HandlerField;
		if (!ResolveWidgetField(WidgetBlueprint, WidgetName, EventName, EWidgetFieldKind::Delegate, Widget, EventField, Error)
			|| !ResolveViewModelField(*Context, Handler, true, HandlerField, Error))
		{
			return Error;
		}

		if (!UE::MVVM::BindingHelper::IsValidForEventBinding(HandlerField))
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::InvalidBinding,
				FString::Printf(TEXT("'%s' cannot handle a widget event: it must be a callable viewmodel function (not a pure getter)"), *Handler));
		}
		const FMVVMBlueprintPropertyPath EventPath = MakeWidgetPath(WidgetBlueprint, WidgetName, EventField);
		const FMVVMBlueprintPropertyPath HandlerPath = MakeViewModelPath(WidgetBlueprint, *Context, HandlerField);
		if (!UMVVMBlueprintViewEvent::Supports(WidgetBlueprint, EventPath))
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::InvalidBinding,
				FString::Printf(
					TEXT("Event bindings are not available for %s.%s (they are disabled in the MVVM project settings, or it is not a dynamic multicast delegate)"),
					*WidgetName, *EventName));
		}
		for (const UMVVMBlueprintViewEvent* Existing : View->GetEvents())
		{
			if (Existing != nullptr && Existing->GetEventPath() == EventPath && Existing->GetDestinationPath() == HandlerPath)
			{
				return FCortexCommandRouter::Error(
					CortexMVVMErrorCodes::BindingExists,
					FString::Printf(TEXT("%s.%s already calls %s.%s"), *WidgetName, *EventName, *Context->GetViewModelName().ToString(), *Handler));
			}
		}

		const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("Cortex: Bind event %s.%s"), *WidgetName, *EventName)));
		WidgetBlueprint->Modify();
		UMVVMBlueprintViewEvent* Event = Subsystem->AddEvent(WidgetBlueprint);
		Subsystem->SetEventPath(Event, EventPath, false);
		Subsystem->SetEventDestinationPath(Event, HandlerPath);

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("widget_blueprint"), WidgetBlueprint->GetPathName());
		if (!FinishMutation(WidgetBlueprint, Options, Data, Error))
		{
			return Error;
		}
		const int32 Index = View->GetEvents().IndexOfByKey(Event);
		Data->SetObjectField(TEXT("event"), DescribeEvent(WidgetBlueprint, View, Event, Index));
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult AddCondition(const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCommandResult Error;
		FString WidgetPath;
		FString ViewModelRef;
		FString ViewModelProperty;
		FString OperationText;
		FString WidgetName;
		FString WidgetProperty;
		if (!RequireString(Params, TEXT("widget_blueprint"), WidgetPath, Error)
			|| !RequireString(Params, TEXT("viewmodel"), ViewModelRef, Error)
			|| !RequireString(Params, TEXT("vm_property"), ViewModelProperty, Error)
			|| !RequireString(Params, TEXT("op"), OperationText, Error)
			|| !RequireString(Params, TEXT("widget"), WidgetName, Error)
			|| !RequireString(Params, TEXT("widget_property"), WidgetProperty, Error))
		{
			return Error;
		}
		double Value = 0.0;
		double MaxValue = 0.0;
		bool bHasValue = false;
		bool bHasMax = false;
		if (!OptionalNumber(Params, TEXT("value"), Value, bHasValue, Error)
			|| !OptionalNumber(Params, TEXT("max_value"), MaxValue, bHasMax, Error))
		{
			return Error;
		}
		FFinishOptions Options;
		if (!ReadFinishOptions(Params, Options, Error))
		{
			return Error;
		}
		EMVVMConditionOperation Operation = EMVVMConditionOperation::Equal;
		if (!ParseConditionOperation(OperationText, Operation))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Unknown op '%s'. Use equal, not_equal, more_than, more_than_or_equal, less_than, less_than_or_equal or between_inclusive"), *OperationText));
		}
		if (!bHasValue)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Missing required number param: value"));
		}
		if (Operation == EMVVMConditionOperation::BetweenInclusive && !bHasMax)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("between_inclusive requires max_value"));
		}

		UWidgetBlueprint* WidgetBlueprint = LoadWidgetBlueprint(WidgetPath, Error);
		UMVVMEditorSubsystem* Subsystem = WidgetBlueprint != nullptr ? GetEditorSubsystem(Error) : nullptr;
		if (Subsystem == nullptr)
		{
			return Error;
		}
		UMVVMBlueprintView* View = Subsystem->GetView(WidgetBlueprint);
		if (View == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::NoView,
				FString::Printf(TEXT("%s has no viewmodel attached; call mvvm.attach first"), *WidgetBlueprint->GetName()));
		}
		const FMVVMBlueprintViewModelContext* Context = FindViewModelContext(View, ViewModelRef, Error);
		if (Context == nullptr)
		{
			return Error;
		}
		UE::MVVM::FMVVMConstFieldVariant SourceField;
		UE::MVVM::FMVVMConstFieldVariant DestinationField;
		UWidget* Widget = nullptr;
		if (!ResolveViewModelField(*Context, ViewModelProperty, false, SourceField, Error)
			|| !ResolveWidgetField(WidgetBlueprint, WidgetName, WidgetProperty, EWidgetFieldKind::PropertyOrFunction, Widget, DestinationField, Error))
		{
			return Error;
		}
		if (!SourceField.IsProperty()
			|| (CastField<FNumericProperty>(SourceField.GetProperty()) == nullptr && CastField<FBoolProperty>(SourceField.GetProperty()) == nullptr))
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::InvalidBinding,
				FString::Printf(TEXT("A condition compares a numeric or bool viewmodel property; '%s' is neither"), *ViewModelProperty));
		}

		if (!GetDefault<UMVVMDeveloperProjectSettings>()->bAllowConditionBinding)
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::InvalidBinding,
				TEXT("Condition bindings are disabled in the MVVM project settings (Allow Condition Binding)"));
		}
		const FMVVMBlueprintPropertyPath ConditionSource = MakeViewModelPath(WidgetBlueprint, *Context, SourceField);
		const FMVVMBlueprintPropertyPath ConditionDestination = MakeWidgetPath(WidgetBlueprint, WidgetName, DestinationField);
		for (const UMVVMBlueprintViewCondition* Existing : View->GetConditions())
		{
			if (Existing != nullptr && Existing->GetConditionPath() == ConditionSource && Existing->GetDestinationPath() == ConditionDestination
				&& Existing->GetOperation() == Operation && Existing->GetOperationValue() == static_cast<float>(Value)
				&& (Operation != EMVVMConditionOperation::BetweenInclusive || Existing->GetOperationMaxValue() == static_cast<float>(MaxValue)))
			{
				return FCortexCommandRouter::Error(
					CortexMVVMErrorCodes::BindingExists,
					FString::Printf(TEXT("An identical condition on %s.%s already drives %s.%s"), *Context->GetViewModelName().ToString(), *ViewModelProperty, *WidgetName, *WidgetProperty));
			}
		}

		FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("Cortex: Add condition on %s"), *ViewModelProperty)));
		WidgetBlueprint->Modify();
		UMVVMBlueprintViewCondition* Condition = Subsystem->AddCondition(WidgetBlueprint);
		if (Condition == nullptr)
		{
			Transaction.Cancel();
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("The engine did not create the condition"));
		}
		Subsystem->SetConditionPath(Condition, ConditionSource, false);
		Subsystem->SetConditionDestinationPath(Condition, ConditionDestination);
		Subsystem->SetConditionOperation(Condition, Operation);
		Subsystem->SetConditionOperationValue(Condition, static_cast<float>(Value));
		if (bHasMax)
		{
			Subsystem->SetConditionOperationMaxValue(Condition, static_cast<float>(MaxValue));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("widget_blueprint"), WidgetBlueprint->GetPathName());
		if (!FinishMutation(WidgetBlueprint, Options, Data, Error))
		{
			return Error;
		}
		const int32 Index = View->GetConditions().IndexOfByKey(Condition);
		Data->SetObjectField(TEXT("condition"), DescribeCondition(WidgetBlueprint, View, Condition, Index));
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult AddListExtension(const TSharedPtr<FJsonObject>& Params)
	{
		FCortexCommandResult Error;
		FString WidgetPath;
		FString ListName;
		FString EntryPath;
		if (!RequireString(Params, TEXT("widget_blueprint"), WidgetPath, Error)
			|| !RequireString(Params, TEXT("list_widget"), ListName, Error)
			|| !RequireString(Params, TEXT("entry_widget"), EntryPath, Error))
		{
			return Error;
		}
		FString EntryViewModelRef;
		bool bHasEntryViewModel = false;
		if (!OptionalString(Params, TEXT("entry_viewmodel"), EntryViewModelRef, bHasEntryViewModel, Error))
		{
			return Error;
		}
		FFinishOptions Options;
		if (!ReadFinishOptions(Params, Options, Error))
		{
			return Error;
		}

		UWidgetBlueprint* WidgetBlueprint = LoadWidgetBlueprint(WidgetPath, Error);
		UWidgetBlueprint* EntryBlueprint = WidgetBlueprint != nullptr ? LoadWidgetBlueprint(EntryPath, Error) : nullptr;
		UMVVMEditorSubsystem* Subsystem = EntryBlueprint != nullptr ? GetEditorSubsystem(Error) : nullptr;
		if (Subsystem == nullptr)
		{
			return Error;
		}

		UListViewBase* List = WidgetBlueprint->WidgetTree != nullptr
			? Cast<UListViewBase>(WidgetBlueprint->WidgetTree->FindWidget(FName(*ListName)))
			: nullptr;
		if (List == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::WidgetNotFound,
				FString::Printf(TEXT("'%s' is not a list view widget in %s"), *ListName, *WidgetBlueprint->GetName()));
		}
		const UMVVMBlueprintView* EntryView = Subsystem->GetView(EntryBlueprint);
		if (EntryView == nullptr || EntryView->GetViewModels().IsEmpty())
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::NoView,
				FString::Printf(TEXT("Entry widget %s has no viewmodel; attach one with mvvm.attach first"), *EntryBlueprint->GetName()));
		}
		const FMVVMBlueprintViewModelContext* EntryContext = nullptr;
		if (bHasEntryViewModel)
		{
			EntryContext = FindViewModelContext(EntryView, EntryViewModelRef, Error);
			if (EntryContext == nullptr)
			{
				return Error;
			}
		}
		else if (EntryView->GetViewModels().Num() == 1)
		{
			EntryContext = &EntryView->GetViewModels()[0];
		}
		else
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Entry widget %s has several viewmodels; pass entry_viewmodel"), *EntryBlueprint->GetName()));
		}
		if (EntryBlueprint->GeneratedClass == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Entry widget %s has no generated class; compile it first"), *EntryBlueprint->GetName()));
		}
		if (EntryBlueprint->GeneratedClass->HasAnyClassFlags(CLASS_Abstract))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("Entry widget %s is abstract and cannot be created by a list"), *EntryBlueprint->GetName()));
		}
		if (EntryContext->CreationType != EMVVMBlueprintViewModelContextCreationType::Manual)
		{
			return FCortexCommandRouter::Error(
				CortexMVVMErrorCodes::InvalidBinding,
				FString::Printf(
					TEXT("The list sets each entry's viewmodel at runtime, so '%s' in %s must be attached with creation_type manual (it is %s)"),
					*EntryContext->GetViewModelName().ToString(), *EntryBlueprint->GetName(), *CreationTypeName(EntryContext->CreationType)));
		}

		const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("Cortex: Add list extension on %s"), *ListName)));
		WidgetBlueprint->Modify();
		List->Modify();

		// The list creates entries through IUserObjectListEntry; without it the list widget refuses to compile.
		bool bEntryInterfaceAdded = false;
		if (!EntryBlueprint->GeneratedClass->ImplementsInterface(UUserObjectListEntry::StaticClass()))
		{
			EntryBlueprint->Modify();
			FBlueprintEditorUtils::ImplementNewInterface(
				EntryBlueprint, FTopLevelAssetPath(UUserObjectListEntry::StaticClass()->GetPathName()));
			FKismetEditorUtilities::CompileBlueprint(EntryBlueprint, EBlueprintCompileOptions::SkipSave);
			bEntryInterfaceAdded = true;
		}
		if (FClassProperty* EntryClassProperty = CastField<FClassProperty>(List->GetClass()->FindPropertyByName(TEXT("EntryWidgetClass"))))
		{
			EntryClassProperty->SetObjectPropertyValue_InContainer(List, EntryBlueprint->GeneratedClass);
		}
		else
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("List widget %s has no EntryWidgetClass property"), *List->GetClass()->GetName()));
		}

		Subsystem->RequestView(WidgetBlueprint);
		UMVVMWidgetBlueprintExtension_View* Extension = UMVVMWidgetBlueprintExtension_View::GetExtension<UMVVMWidgetBlueprintExtension_View>(WidgetBlueprint);
		if (Extension == nullptr)
		{
			return FCortexCommandRouter::Error(CortexMVVMErrorCodes::NoView, TEXT("The MVVM extension of the widget blueprint is unavailable"));
		}
		UMVVMBlueprintViewExtension_ListViewBase* ListExtension = nullptr;
		for (UMVVMBlueprintViewExtension* Existing : Extension->GetBlueprintExtensionsForWidget(List->GetFName()))
		{
			ListExtension = Cast<UMVVMBlueprintViewExtension_ListViewBase>(Existing);
			if (ListExtension != nullptr)
			{
				break;
			}
		}
		if (ListExtension == nullptr)
		{
			ListExtension = Cast<UMVVMBlueprintViewExtension_ListViewBase>(
				Extension->CreateBlueprintWidgetExtension(UMVVMBlueprintViewExtension_ListViewBase::StaticClass(), List->GetFName()));
		}
		FNameProperty* NameProperty = ListExtension != nullptr
			? CastField<FNameProperty>(ListExtension->GetClass()->FindPropertyByName(TEXT("WidgetName")))
			: nullptr;
		FStructProperty* IdProperty = ListExtension != nullptr
			? CastField<FStructProperty>(ListExtension->GetClass()->FindPropertyByName(TEXT("EntryViewModelId")))
			: nullptr;
		if (NameProperty == nullptr || IdProperty == nullptr || IdProperty->Struct != TBaseStructure<FGuid>::Get())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				TEXT("The list view extension layout is not what this engine version is known to use"));
		}
		ListExtension->Modify();
		NameProperty->SetPropertyValue_InContainer(ListExtension, List->GetFName());
		*IdProperty->ContainerPtrToValuePtr<FGuid>(ListExtension) = EntryContext->GetViewModelId();

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("widget_blueprint"), WidgetBlueprint->GetPathName());
		Data->SetStringField(TEXT("list_widget"), ListName);
		Data->SetStringField(TEXT("entry_widget"), EntryBlueprint->GeneratedClass->GetPathName());
		Data->SetStringField(TEXT("entry_viewmodel"), EntryContext->GetViewModelName().ToString());
		Data->SetBoolField(TEXT("entry_interface_added"), bEntryInterfaceAdded);
		Data->SetStringField(
			TEXT("next_step"),
			TEXT("Bind an array of viewmodels to the list's SetListItems with mvvm.bind_property (widget_property SetListItems); without it the compiler warns that no items binding exists"));
		if (!FinishMutation(WidgetBlueprint, Options, Data, Error))
		{
			return Error;
		}
		if (bEntryInterfaceAdded && Options.bSave && !SaveBlueprint(EntryBlueprint, Error))
		{
			return Error;
		}
		return FCortexCommandRouter::Success(Data);
	}
}
