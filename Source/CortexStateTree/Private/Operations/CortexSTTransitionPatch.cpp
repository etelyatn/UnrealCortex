#include "Operations/CortexSTTransitionPatch.h"

#include "CortexCommandRouter.h"
#include "CortexEngineCompat.h"
#include "CortexSerializer.h"
#include "CortexSTNodeTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "StateTreeEditorData.h"
#include "StateTreeState.h"
#include "StateTreeTypes.h"
#if !UE_VERSION_OLDER_THAN(5, 9, 0)
#include "StateTreeTransitionPayload.h"
#endif

namespace
{
// The editor clamps both delay numbers to this range (FStateTreeTransition metadata).
constexpr double MaxTransitionDelay = 25.0;

const TCHAR* const ListenerPath = TEXT("DelegateListener");

FCortexCommandResult TransitionNotAvailable(const TCHAR* Field, const TCHAR* Version)
{
	return FCortexCommandRouter::Error(
		CortexErrorCodes::NotAvailable,
		FString::Printf(TEXT("%s needs Unreal Engine %s or newer"), Field, Version));
}

FCortexCommandResult TransitionInvalidValue(const FString& Message, const TArray<FString>& AllowedValues)
{
	TArray<TSharedPtr<FJsonValue>> Values;
	for (const FString& Value : AllowedValues)
	{
		Values.Add(MakeShared<FJsonValueString>(Value));
	}
	TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
	Details->SetArrayField(TEXT("allowed_values"), Values);
	return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message, Details);
}

/** Absent leaves OutObject null; present must be an object holding only Allowed keys. */
bool ReadTransitionObject(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* Field,
	const TArray<FString>& Allowed,
	TSharedPtr<FJsonObject>& OutObject,
	FCortexCommandResult& OutError)
{
	OutObject.Reset();
	if (!Params->HasField(Field))
	{
		return true;
	}
	const TSharedPtr<FJsonObject>* Object = nullptr;
	if (!Params->TryGetObjectField(Field, Object))
	{
		OutError = CortexSTTransition::InvalidField(FString::Printf(TEXT("%s must be an object"), Field));
		return false;
	}
	for (const auto& Entry : (*Object)->Values)
	{
		const FString Key = CortexEngineCompat::JsonKeyToString(Entry.Key);
		if (!Allowed.Contains(Key))
		{
			OutError = CortexSTTransition::InvalidField(FString::Printf(TEXT("Unsupported %s field: %s"), Field, *Key), Allowed);
			return false;
		}
	}
	OutObject = *Object;
	return true;
}

bool ReadTransitionString(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, FString& OutValue, FCortexCommandResult& OutError)
{
	if (!Object->HasTypedField<EJson::String>(Field) || !Object->TryGetStringField(Field, OutValue))
	{
		OutError = CortexSTTransition::InvalidField(FString::Printf(TEXT("%s must be a string"), Field));
		return false;
	}
	return true;
}

/** Absent leaves InOutValue alone. */
bool ReadTransitionBool(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, bool& InOutValue, FCortexCommandResult& OutError)
{
	if (Object->HasField(Field)
		&& (!Object->HasTypedField<EJson::Boolean>(Field) || !Object->TryGetBoolField(Field, InOutValue)))
	{
		OutError = CortexSTTransition::InvalidField(FString::Printf(TEXT("%s must be a boolean"), Field));
		return false;
	}
	return true;
}

/** Selectable entries of the enum: everything but hidden ones and the deprecated NotSet. */
template<typename TEnum>
TArray<int32> TransitionEnumEntries()
{
	const UEnum* Enum = StaticEnum<TEnum>();
	TArray<int32> Entries;
	for (int32 Index = 0; Index < Enum->NumEnums() - 1; ++Index)
	{
		if (!Enum->HasMetaData(TEXT("Hidden"), Index) && Enum->GetNameStringByIndex(Index) != TEXT("NotSet"))
		{
			Entries.Add(Index);
		}
	}
	return Entries;
}

/** Accepts the enum name (optionally qualified, any case) or the editor display name. */
template<typename TEnum>
bool ParseTransitionEnum(const FString& RawValue, const TCHAR* Field, TEnum& OutValue, FCortexCommandResult& OutError)
{
	const UEnum* Enum = StaticEnum<TEnum>();
	FString Name = RawValue;
	Name.RemoveFromStart(Enum->GetName() + TEXT("::"));
	TArray<FString> Allowed;
	for (const int32 Index : TransitionEnumEntries<TEnum>())
	{
		const FString EnumName = Enum->GetNameStringByIndex(Index);
		if (Name == EnumName || Name == Enum->GetDisplayNameTextByIndex(Index).ToString())
		{
			OutValue = static_cast<TEnum>(Enum->GetValueByIndex(Index));
			return true;
		}
		Allowed.Add(EnumName);
	}
	OutError = TransitionInvalidValue(FString::Printf(TEXT("Invalid %s value: %s"), Field, *RawValue), Allowed);
	return false;
}

/** GotoState -> "goto", NextSelectableState -> "next_selectable_state". */
FString TransitionKindName(const int32 EnumIndex)
{
	const FString Name = StaticEnum<EStateTreeTransitionType>()->GetNameStringByIndex(EnumIndex);
	if (Name == TEXT("GotoState"))
	{
		return TEXT("goto");
	}
	FString Kind;
	for (const TCHAR Character : Name)
	{
		if (FChar::IsUpper(Character) && !Kind.IsEmpty())
		{
			Kind.AppendChar(TEXT('_'));
		}
		Kind.AppendChar(FChar::ToLower(Character));
	}
	return Kind;
}

bool ParseTransitionKind(const FString& RawValue, EStateTreeTransitionType& OutType, FCortexCommandResult& OutError)
{
	const UEnum* Enum = StaticEnum<EStateTreeTransitionType>();
	TArray<FString> Allowed;
	for (const int32 Index : TransitionEnumEntries<EStateTreeTransitionType>())
	{
		const FString Kind = TransitionKindName(Index);
		if (RawValue == Kind || RawValue == Enum->GetNameStringByIndex(Index))
		{
			OutType = static_cast<EStateTreeTransitionType>(Enum->GetValueByIndex(Index));
			return true;
		}
		Allowed.Add(Kind);
	}
	OutError = TransitionInvalidValue(FString::Printf(TEXT("Invalid target kind: %s"), *RawValue), Allowed);
	return false;
}

bool ApplyTransitionTarget(
	const FCortexSTAssetContext& Context,
	const TSharedPtr<FJsonObject>& Params,
	FStateTreeTransition& Draft,
	FCortexCommandResult& OutError)
{
	const bool bLegacy = Params->HasField(TEXT("target_state_id")) || Params->HasField(TEXT("target_state_path"));
	TSharedPtr<FJsonObject> Target;
	if (!ReadTransitionObject(Params, TEXT("target"), { TEXT("kind"), TEXT("state_id"), TEXT("state_path") }, Target, OutError))
	{
		return false;
	}
	if (Target.IsValid() && bLegacy)
	{
		OutError = CortexSTTransition::InvalidField(TEXT("Specify target or target_state_id/target_state_path, not both"));
		return false;
	}
	if (!Target.IsValid() && !bLegacy)
	{
		return true;
	}

	EStateTreeTransitionType Type = EStateTreeTransitionType::GotoState;
	const TCHAR* IdField = TEXT("target_state_id");
	const TCHAR* PathField = TEXT("target_state_path");
	const TSharedPtr<FJsonObject>& Selector = Target.IsValid() ? Target : Params;
	if (Target.IsValid())
	{
		FString Kind;
		if (!ReadTransitionString(Target, TEXT("kind"), Kind, OutError) || !ParseTransitionKind(Kind, Type, OutError))
		{
			return false;
		}
		IdField = TEXT("state_id");
		PathField = TEXT("state_path");
		if (Type != EStateTreeTransitionType::GotoState && (Target->HasField(IdField) || Target->HasField(PathField)))
		{
			OutError = CortexSTTransition::InvalidField(FString::Printf(TEXT("Only a goto target takes a state, not %s"), *Kind));
			return false;
		}
	}

	if (Type != EStateTreeTransitionType::GotoState)
	{
		Draft.State = FStateTreeStateLink(Type);
		return true;
	}

	if (Target.IsValid() && !Target->HasField(IdField) && !Target->HasField(PathField))
	{
		OutError = CortexSTTransition::InvalidField(TEXT("A goto target needs state_id or state_path"));
		return false;
	}
	FCortexSTStateRef State;
	if (!CortexSTTransition::ResolveStateBySelector(Context, Selector, IdField, PathField, false, State, OutError))
	{
		return false;
	}
	Draft.State = State.State->GetLinkToState();
	Draft.State.LinkType = EStateTreeTransitionType::GotoState;
	return true;
}

bool ApplyTransitionRequiredEvent(const TSharedPtr<FJsonObject>& Params, FStateTreeTransition& Draft, FCortexCommandResult& OutError)
{
	if (!Params->HasField(TEXT("required_event")))
	{
		return true;
	}
#if !CORTEXST_HAS_TRANSITION_DEPTH
	OutError = TransitionNotAvailable(TEXT("required_event"), TEXT("5.6"));
	return false;
#else
	TSharedPtr<FJsonObject> Event;
	if (!ReadTransitionObject(Params, TEXT("required_event"), { TEXT("payload_struct"), TEXT("consume_on_select") }, Event, OutError)
		|| !ReadTransitionBool(Event, TEXT("consume_on_select"), Draft.RequiredEvent.bConsumeEventOnSelect, OutError))
	{
		return false;
	}
	const TSharedPtr<FJsonValue> Payload = Event->TryGetField(TEXT("payload_struct"));
	if (!Payload.IsValid())
	{
		return true;
	}
	FString Path;
	if (!Payload->IsNull() && !ReadTransitionString(Event, TEXT("payload_struct"), Path, OutError))
	{
		return false;
	}
	const UScriptStruct* Struct = Path.IsEmpty() ? nullptr : CortexST::FindNodeStruct(Path);
	if (!Path.IsEmpty() && Struct == nullptr)
	{
		OutError = CortexSTTransition::InvalidField(FString::Printf(TEXT("Unknown payload_struct: %s"), *Path));
		return false;
	}
	Draft.RequiredEvent.PayloadStruct = Struct;
	return true;
#endif
}

bool ApplyTransitionDelay(const TSharedPtr<FJsonObject>& Params, FStateTreeTransition& Draft, FCortexCommandResult& OutError)
{
	TSharedPtr<FJsonObject> Delay;
	if (!ReadTransitionObject(Params, TEXT("delay"), { TEXT("enabled"), TEXT("duration"), TEXT("random_variance") }, Delay, OutError))
	{
		return false;
	}
	if (!Delay.IsValid())
	{
		return true;
	}
	bool bEnabled = true;
	if (!ReadTransitionBool(Delay, TEXT("enabled"), bEnabled, OutError))
	{
		return false;
	}
	Draft.bDelayTransition = bEnabled;
	const auto ReadSeconds = [&Delay, &OutError](const TCHAR* Field, float& InOutValue)
	{
		if (!Delay->HasField(Field))
		{
			return true;
		}
		double Seconds = 0.0;
		if (!Delay->HasTypedField<EJson::Number>(Field) || !Delay->TryGetNumberField(Field, Seconds)
			|| !(Seconds >= 0.0 && Seconds <= MaxTransitionDelay))
		{
			OutError = CortexSTTransition::InvalidField(
				FString::Printf(TEXT("delay.%s must be a number of seconds from 0 to %g"), Field, MaxTransitionDelay));
			return false;
		}
		InOutValue = static_cast<float>(Seconds);
		return true;
	};
	return ReadSeconds(TEXT("duration"), Draft.DelayDuration)
		&& ReadSeconds(TEXT("random_variance"), Draft.DelayRandomVariance);
}

bool ApplyTransitionReactivation(const TSharedPtr<FJsonObject>& Params, FStateTreeTransition& Draft, FCortexCommandResult& OutError)
{
	if (!Params->HasField(TEXT("reactivate_target_state")))
	{
		return true;
	}
#if UE_VERSION_OLDER_THAN(5, 8, 0)
	OutError = TransitionNotAvailable(TEXT("reactivate_target_state"), TEXT("5.8"));
	return false;
#else
	FString Raw;
	return ReadTransitionString(Params, TEXT("reactivate_target_state"), Raw, OutError)
		&& ParseTransitionEnum(Raw, TEXT("reactivate_target_state"), Draft.ReactivateTargetState, OutError);
#endif
}

bool ApplyTransitionPayloads(const TSharedPtr<FJsonObject>& Params, UObject* Outer, FStateTreeTransition& Draft, FCortexCommandResult& OutError)
{
	if (!Params->HasField(TEXT("payloads")))
	{
		return true;
	}
#if UE_VERSION_OLDER_THAN(5, 9, 0)
	OutError = TransitionNotAvailable(TEXT("payloads"), TEXT("5.9"));
	return false;
#else
	const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
	if (!Params->TryGetArrayField(TEXT("payloads"), Entries))
	{
		OutError = CortexSTTransition::InvalidField(TEXT("payloads must be an array of {struct, data?}"));
		return false;
	}
	TArray<FInstancedStruct> Payloads;
	for (const TSharedPtr<FJsonValue>& Value : *Entries)
	{
		TSharedPtr<FJsonObject> Wrapper = MakeShared<FJsonObject>();
		Wrapper->SetField(TEXT("payloads"), Value);
		TSharedPtr<FJsonObject> Entry;
		TSharedPtr<FJsonObject> Data;
		FString Path;
		if (!ReadTransitionObject(Wrapper, TEXT("payloads"), { TEXT("struct"), TEXT("data") }, Entry, OutError)
			|| !ReadTransitionString(Entry, TEXT("struct"), Path, OutError))
		{
			return false;
		}
		const UScriptStruct* Struct = CortexST::FindNodeStruct(Path);
		if (Struct == nullptr || Struct == FStateTreeTransitionPayloadBase::StaticStruct()
			|| !UE::StateTree::TransitionPayload::IsPayloadStruct(Struct))
		{
			OutError = CortexSTTransition::InvalidField(
				FString::Printf(TEXT("Not a transition payload struct (FStateTreeTransitionPayloadBase child): %s"), *Path));
			return false;
		}
		FInstancedStruct Payload;
		Payload.InitializeAs(Struct);
		if (Entry->HasField(TEXT("data")))
		{
			const TSharedPtr<FJsonObject>* DataObject = nullptr;
			TArray<FString> Warnings;
			if (!Entry->TryGetObjectField(TEXT("data"), DataObject)
				|| !FCortexSerializer::JsonToStruct(*DataObject, Struct, Payload.GetMutableMemory(), Outer, Warnings)
				|| !Warnings.IsEmpty())
			{
				OutError = CortexSTTransition::InvalidField(FString::Printf(TEXT("Invalid data for payload %s: %s"),
					*Path, Warnings.IsEmpty() ? TEXT("data must be an object") : *FString::Join(Warnings, TEXT("; "))));
				return false;
			}
		}
		// The compiler's two rules: payloads are shared by every instance, and one struct appears once unless it keeps both.
		for (TPropertyValueIterator<FProperty> It(Struct, Payload.GetMemory()); It; ++It)
		{
			if (It->Key->IsA<FObjectPropertyBase>() && It->Key->HasAnyPropertyFlags(CPF_InstancedReference))
			{
				OutError = CortexSTTransition::InvalidField(FString::Printf(
					TEXT("Payload %s has the instanced object property %s, which the compiler rejects"), *Path, *It->Key->GetName()));
				return false;
			}
		}
		const FInstancedStruct* Duplicate = UE::StateTree::TransitionPayload::FindExact(Payloads, Struct);
		if (Duplicate != nullptr && Duplicate->Get<const FStateTreeTransitionPayloadBase>().Resolve(
				Payload.Get<const FStateTreeTransitionPayloadBase>()) != EStateTreeTransitionPayloadResolution::KeepBoth)
		{
			OutError = CortexSTTransition::InvalidField(FString::Printf(TEXT("More than one payload of type %s"), *Path));
			return false;
		}
		Payloads.Add(MoveTemp(Payload));
	}
	Draft.Payloads = MoveTemp(Payloads);
	return true;
#endif
}

/** Rules between fields, checked only for the fields this call touches so an already broken transition stays editable. */
bool CheckTransitionResult(
	const TSharedPtr<FJsonObject>& Params,
	const bool bHasStoredListener,
	FStateTreeTransition& Draft,
	FCortexCommandResult& OutError)
{
	const auto Refuse = [&OutError](const TCHAR* Message)
	{
		OutError = CortexSTTransition::InvalidField(Message);
		return false;
	};
	const bool bTrigger = Params->HasField(TEXT("trigger"));
	const bool bTarget = Params->HasField(TEXT("target"));
	const bool bCompletion = EnumHasAnyFlags(Draft.Trigger, EStateTreeTransitionTrigger::OnStateCompleted);

	if (bCompletion && Draft.bDelayTransition)
	{
		if (Params->HasField(TEXT("delay")))
		{
			return Refuse(TEXT("Completion transitions cannot be delayed: use trigger OnTick, OnEvent or OnDelegate"));
		}
		if (bTrigger)
		{
			// The editor clears the delay when a transition becomes a completion one.
			Draft.bDelayTransition = false;
		}
	}
	if (bCompletion && (bTrigger || bTarget) && Draft.State.LinkType == EStateTreeTransitionType::None)
	{
		return Refuse(TEXT("A completion transition needs a target other than none"));
	}

#if CORTEXST_HAS_TRANSITION_DEPTH
	const bool bEvent = Draft.Trigger == EStateTreeTransitionTrigger::OnEvent;
	if (Params->HasField(TEXT("required_event")) && !bEvent)
	{
		return Refuse(TEXT("required_event applies to trigger OnEvent only"));
	}
	if (bEvent && (bTrigger || Params->HasField(TEXT("event_tag")) || Params->HasField(TEXT("required_event")))
		&& !Draft.RequiredEvent.IsValid())
	{
		return Refuse(TEXT("An OnEvent transition needs event_tag or required_event.payload_struct"));
	}
#endif

	const bool bDelegateTrigger = Draft.Trigger == EStateTreeTransitionTrigger::OnDelegate;
	if (Params->HasField(TEXT("delegate")) && !bDelegateTrigger)
	{
		return Refuse(TEXT("delegate applies to trigger OnDelegate only"));
	}
	if (bDelegateTrigger && bTrigger && !bHasStoredListener && !Params->HasField(TEXT("delegate")))
	{
#if CORTEXST_HAS_NODE_BINDINGS
		return Refuse(TEXT("An OnDelegate transition needs a listener: pass delegate {kind: node, node_id, property_path}"));
#else
		OutError = TransitionNotAvailable(TEXT("OnDelegate transitions"), TEXT("5.8"));
		return false;
#endif
	}
	return true;
}

int32 FindListenerBinding(const UStateTreeEditorData& EditorData, const FGuid& TransitionId)
{
#if CORTEXST_HAS_NODE_BINDINGS
	const TConstArrayView<FStateTreePropertyPathBinding> Bindings = EditorData.EditorBindings.GetBindings();
	for (int32 Index = 0; Index < Bindings.Num(); ++Index)
	{
		const FPropertyBindingPath& Target = Bindings[Index].GetTargetPath();
		if (Target.GetStructID() == TransitionId && Target.NumSegments() == 1
			&& Target.GetSegment(0).GetName() == FName(ListenerPath))
		{
			return Index;
		}
	}
#endif
	return INDEX_NONE;
}
}

namespace CortexSTTransition
{
const TArray<FString>& PatchFields()
{
	static const TArray<FString> Fields = {
		TEXT("trigger"),
		TEXT("event_tag"),
		TEXT("priority"),
		TEXT("enabled"),
		TEXT("target"),
		TEXT("target_state_id"),
		TEXT("target_state_path"),
		TEXT("required_event"),
		TEXT("delay"),
		TEXT("delegate"),
		TEXT("reactivate_target_state"),
		TEXT("payloads"),
	};
	return Fields;
}

FCortexCommandResult InvalidField(const FString& Message, const TArray<FString>& AllowedFields)
{
	TSharedPtr<FJsonObject> Details;
	if (!AllowedFields.IsEmpty())
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FString& Field : AllowedFields)
		{
			Values.Add(MakeShared<FJsonValueString>(Field));
		}
		Details = MakeShared<FJsonObject>();
		Details->SetArrayField(TEXT("allowed_fields"), Values);
	}
	return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message, Details);
}

bool ResolveStateBySelector(
	const FCortexSTAssetContext& Context,
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* IdField,
	const TCHAR* PathField,
	const bool bDefaultToRoot,
	FCortexSTStateRef& OutState,
	FCortexCommandResult& OutError)
{
	FString StateId;
	FString StatePath;
	const bool bHasStateId = Params.IsValid() && Params->TryGetStringField(IdField, StateId) && !StateId.IsEmpty();
	const bool bHasStatePath = Params.IsValid() && Params->TryGetStringField(PathField, StatePath) && !StatePath.IsEmpty();

	if (bHasStateId && bHasStatePath)
	{
		OutError = InvalidField(
			FString::Printf(TEXT("Specify exactly one of %s or %s"), IdField, PathField),
			{ FString(IdField), FString(PathField) });
		return false;
	}

	TArray<FCortexSTStateRef> States;
	CortexST::CollectAllStates(Context, States);
	if (!bHasStateId && !bHasStatePath)
	{
		if (bDefaultToRoot && States.Num() > 0)
		{
			OutState = States[0];
			return true;
		}

		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::StateTreeStateNotFound,
			FString::Printf(TEXT("StateTree state not found in asset: %s"), *Context.AssetPath));
		return false;
	}

	if (bHasStateId)
	{
		for (const FCortexSTStateRef& StateRef : States)
		{
			if (StateRef.Id == StateId)
			{
				OutState = StateRef;
				return true;
			}
		}

		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::StateTreeStateNotFound,
			FString::Printf(TEXT("StateTree state not found: %s"), *StateId));
		return false;
	}

	TArray<FCortexSTStateRef> Matches;
	for (const FCortexSTStateRef& StateRef : States)
	{
		if (StateRef.Path == StatePath)
		{
			Matches.Add(StateRef);
		}
	}

	if (Matches.Num() == 1)
	{
		OutState = Matches[0];
		return true;
	}

	if (Matches.Num() > 1)
	{
		TArray<TSharedPtr<FJsonValue>> MatchingIds;
		MatchingIds.Reserve(Matches.Num());
		for (const FCortexSTStateRef& Match : Matches)
		{
			MatchingIds.Add(MakeShared<FJsonValueString>(Match.Id));
		}

		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetArrayField(TEXT("matching_state_ids"), MatchingIds);
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AmbiguousStatePath,
			FString::Printf(TEXT("State path resolves to multiple states: %s"), *StatePath),
			Details);
		return false;
	}

	OutError = FCortexCommandRouter::Error(
		CortexErrorCodes::StateTreeStateNotFound,
		FString::Printf(TEXT("StateTree state path not found: %s"), *StatePath));
	return false;
}

bool Apply(
	const FCortexSTAssetContext& Context,
	const TSharedPtr<FJsonObject>& Params,
	const bool bHasStoredListener,
	FStateTreeTransition& Draft,
	FCortexCommandResult& OutError)
{
	FString Raw;
	if (Params->HasField(TEXT("trigger"))
		&& (!ReadTransitionString(Params, TEXT("trigger"), Raw, OutError)
			|| !ParseTransitionEnum(Raw, TEXT("trigger"), Draft.Trigger, OutError)))
	{
		return false;
	}
	if (Params->HasField(TEXT("priority"))
		&& (!ReadTransitionString(Params, TEXT("priority"), Raw, OutError)
			|| !ParseTransitionEnum(Raw, TEXT("priority"), Draft.Priority, OutError)))
	{
		return false;
	}
	bool bEnabled = Draft.bTransitionEnabled;
	if (!ReadTransitionBool(Params, TEXT("enabled"), bEnabled, OutError))
	{
		return false;
	}
	Draft.bTransitionEnabled = bEnabled;

	if (Params->HasField(TEXT("event_tag")))
	{
		FGameplayTag EventTag;
		if (!ReadTransitionString(Params, TEXT("event_tag"), Raw, OutError)
			|| !CortexST::ValidateGameplayTagString(Raw, EventTag, OutError))
		{
			return false;
		}
		CortexSTCompat::SetTransitionEventTag(Draft, EventTag);
	}

	if (Params->HasField(TEXT("delegate")) && !Params->HasTypedField<EJson::Object>(TEXT("delegate")))
	{
		OutError = InvalidField(TEXT("delegate must be a binding source object"));
		return false;
	}

	return ApplyTransitionTarget(Context, Params, Draft, OutError)
		&& ApplyTransitionRequiredEvent(Params, Draft, OutError)
		&& ApplyTransitionDelay(Params, Draft, OutError)
		&& ApplyTransitionReactivation(Params, Draft, OutError)
		&& ApplyTransitionPayloads(Params, Context.EditorData, Draft, OutError)
		&& CheckTransitionResult(Params, bHasStoredListener, Draft, OutError);
}

bool HasStoredListener(const UStateTreeEditorData& EditorData, const FGuid& TransitionId)
{
	return FindListenerBinding(EditorData, TransitionId) != INDEX_NONE;
}

void AppendReadback(const UStateTreeEditorData* EditorData, const FStateTreeTransition& Transition, FJsonObject& Out)
{
	TSharedPtr<FJsonObject> Target = MakeShared<FJsonObject>();
	const UEnum* TypeEnum = StaticEnum<EStateTreeTransitionType>();
	Target->SetStringField(TEXT("kind"), TransitionKindName(TypeEnum->GetIndexByValue(static_cast<int64>(Transition.State.LinkType))));
	if (Transition.State.LinkType == EStateTreeTransitionType::GotoState)
	{
		const UStateTreeState* State = EditorData != nullptr ? EditorData->GetStateByID(Transition.State.ID) : nullptr;
		Target->SetStringField(TEXT("state_id"), Transition.State.ID.ToString(EGuidFormats::DigitsWithHyphens));
		Target->SetStringField(TEXT("state_path"), State != nullptr ? CortexSTCompat::GetStatePath(State) : FString());
	}
	Out.SetObjectField(TEXT("target"), Target);

	TSharedPtr<FJsonObject> Delay = MakeShared<FJsonObject>();
	Delay->SetBoolField(TEXT("enabled"), Transition.bDelayTransition);
	Delay->SetNumberField(TEXT("duration"), Transition.DelayDuration);
	Delay->SetNumberField(TEXT("random_variance"), Transition.DelayRandomVariance);
	Out.SetObjectField(TEXT("delay"), Delay);

#if CORTEXST_HAS_TRANSITION_DEPTH
	TSharedPtr<FJsonObject> Event = MakeShared<FJsonObject>();
	Event->SetStringField(TEXT("tag"), Transition.RequiredEvent.Tag.ToString());
	Event->SetStringField(TEXT("payload_struct"),
		Transition.RequiredEvent.PayloadStruct != nullptr ? Transition.RequiredEvent.PayloadStruct->GetPathName() : FString());
	Event->SetBoolField(TEXT("consume_on_select"), Transition.RequiredEvent.bConsumeEventOnSelect);
	Out.SetObjectField(TEXT("required_event"), Event);
#endif

	Out.SetField(TEXT("delegate"), MakeShared<FJsonValueNull>());
#if CORTEXST_HAS_NODE_BINDINGS
	const int32 BindingIndex = EditorData != nullptr ? FindListenerBinding(*EditorData, Transition.ID) : INDEX_NONE;
	CortexSTCompat::FBindingInfo Info;
	if (BindingIndex != INDEX_NONE && CortexSTCompat::ReadEditorBinding(*EditorData, BindingIndex, Info))
	{
		TSharedPtr<FJsonObject> Listener = MakeShared<FJsonObject>();
		Listener->SetStringField(TEXT("binding_id"), FString::Printf(TEXT("%s:%s"),
			*Info.Target.StructID.ToString(EGuidFormats::DigitsWithHyphens), *Info.Target.Path));
		Listener->SetStringField(TEXT("source_struct_id"), Info.Source.StructID.ToString(EGuidFormats::DigitsWithHyphens));
		Listener->SetStringField(TEXT("source_path"), Info.Source.Path);
		if (Info.bCompletion)
		{
			Listener->SetStringField(TEXT("completion"), Info.CompletionCondition);
		}
		Out.SetObjectField(TEXT("delegate"), Listener);
	}
#endif

#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	Out.SetStringField(TEXT("reactivate_target_state"),
		StaticEnum<EStateTreeTransitionChangeTypeRules>()->GetNameStringByValue(static_cast<int64>(Transition.ReactivateTargetState)));
#endif

#if !UE_VERSION_OLDER_THAN(5, 9, 0)
	TArray<TSharedPtr<FJsonValue>> Payloads;
	for (const FInstancedStruct& Payload : Transition.Payloads)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		if (const UScriptStruct* Struct = Payload.GetScriptStruct())
		{
			Entry->SetStringField(TEXT("struct"), Struct->GetPathName());
			Entry->SetObjectField(TEXT("data"), FCortexSerializer::StructToJson(Struct, Payload.GetMemory()));
		}
		Payloads.Add(MakeShared<FJsonValueObject>(Entry));
	}
	Out.SetArrayField(TEXT("payloads"), Payloads);
#endif
}
}
