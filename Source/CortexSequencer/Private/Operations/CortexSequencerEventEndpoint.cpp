#include "Operations/CortexSequencerEventEndpoint.h"

#include "Channels/MovieSceneEvent.h"
#include "CortexCommandRouter.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_Knot.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "LevelSequence.h"
#include "Misc/DefaultValueHelper.h"
#include "Operations/CortexSequencerMutation.h"
#include "UObject/StructOnScope.h"
#include "UObject/TextProperty.h"
#include "UObject/UnrealType.h"
#include "MovieScene.h"
#include "MovieSceneDirectorBlueprintUtils.h"
#include "MovieSceneEventUtils.h"
#include "MovieSceneSequenceEditor.h"
#include "ObjectTools.h"
#include "Operations/CortexSequencerTypes.h"
#include "Sections/MovieSceneEventTriggerSection.h"
#include "Tracks/MovieSceneEventTrack.h"
#include "UObject/UObjectGlobals.h"

namespace
{
FCortexCommandResult EndpointError(const FString& Message, const FString& Code)
{
	return FCortexCommandRouter::Error(Code, Message);
}

UK2Node_CallFunction* FindCallNodeAfter(UK2Node* EndpointNode)
{
	if (EndpointNode == nullptr)
	{
		return nullptr;
	}

	TArray<UEdGraphNode*> Queue;
	TSet<UEdGraphNode*> Visited;
	if (UEdGraphPin* ThenPin = EndpointNode->FindPin(UEdGraphSchema_K2::PN_Then, EGPD_Output))
	{
		for (UEdGraphPin* LinkedPin : ThenPin->LinkedTo)
		{
			if (LinkedPin && LinkedPin->GetOwningNode())
			{
				Queue.Add(LinkedPin->GetOwningNode());
			}
		}
	}

	while (Queue.Num() > 0)
	{
		UEdGraphNode* Node = Queue.Last();
		Queue.Pop();
		if (Node == nullptr || Visited.Contains(Node))
		{
			continue;
		}
		Visited.Add(Node);

		if (UK2Node_CallFunction* CallNode = Cast<UK2Node_CallFunction>(Node))
		{
			return CallNode;
		}

		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin == nullptr || Pin->Direction != EGPD_Output)
			{
				continue;
			}
			for (UEdGraphPin* LinkedPin : Pin->LinkedTo)
			{
				if (LinkedPin && LinkedPin->GetOwningNode())
				{
					Queue.Add(LinkedPin->GetOwningNode());
				}
			}
		}
	}
	return nullptr;
}

/** The call-node inputs this endpoint pin feeds, following reroute nodes. */
TArray<FName> FindCallArguments(const UEdGraphPin* Source, const UK2Node_CallFunction* CallNode)
{
	TArray<FName> Arguments;
	TArray<const UEdGraphPin*> Queue = {Source};
	TSet<const UEdGraphPin*> Visited;
	while (Queue.Num() > 0)
	{
		const UEdGraphPin* Pin = Queue.Pop();
		for (const UEdGraphPin* Linked : Pin->LinkedTo)
		{
			if (Linked == nullptr || Visited.Contains(Linked))
			{
				continue;
			}
			Visited.Add(Linked);
			if (Linked->GetOwningNode() == CallNode)
			{
				Arguments.Add(Linked->PinName);
			}
			if (const UK2Node_Knot* Knot = Cast<UK2Node_Knot>(Linked->GetOwningNode()))
			{
				Queue.Add(Knot->GetOutputPin());
			}
		}
	}
	return Arguments;
}

void RemoveNode(UK2Node* Node)
{
	if (Node == nullptr)
	{
		return;
	}
	if (UEdGraph* Graph = Node->GetGraph())
	{
		Graph->RemoveNode(Node, true, true);
	}
}

/** Whether the compiler can import this text as the struct, using the same forms a pin accepts. */
bool IsValidStructText(UScriptStruct* Struct, const FString& Text)
{
	if (Struct == TBaseStructure<FVector>::Get() || Struct == TVariantStructure<FVector3f>::Get())
	{
		return FDefaultValueHelper::IsStringValidVector(Text);
	}
	if (Struct == TBaseStructure<FRotator>::Get())
	{
		return FDefaultValueHelper::IsStringValidRotator(Text);
	}
	if (Struct == TBaseStructure<FTransform>::Get())
	{
		FTransform Transform;
		return Transform.InitFromString(Text);
	}
	if (Struct == TBaseStructure<FLinearColor>::Get())
	{
		FLinearColor Color;
		return Color.InitFromString(Text);
	}

	struct FQuietOutput : public FOutputDevice
	{
		bool bFailed = false;
		virtual void Serialize(const TCHAR*, ELogVerbosity::Type, const FName&) override
		{
			bFailed = true;
		}
	} Errors;
	FStructOnScope Scratch(Struct);
	const TCHAR* End = Struct->ImportText(
		*Text, Scratch.GetStructMemory(), nullptr, PPF_None, &Errors, Struct->GetName());
	return End != nullptr && !Errors.bFailed && FString(End).TrimStartAndEnd().IsEmpty();
}

/** Convert one JSON argument to pin-default text, refusing anything the pin would not hold. */
bool TryConvertArgument(
	const FProperty* Property,
	const TSharedPtr<FJsonValue>& Json,
	FCortexSequencerPayload& OutValue,
	FCortexCommandResult& OutError)
{
	const FString Name = Property->GetName();
	auto Mismatch = [&OutError, &Name](const TCHAR* Expected)
	{
		OutError = EndpointError(
			FString::Printf(TEXT("payload.%s must be %s"), *Name, Expected), CortexErrorCodes::TypeMismatch);
		return false;
	};
	auto Invalid = [&OutError, &Name](const TCHAR* Reason)
	{
		OutError = EndpointError(
			FString::Printf(TEXT("payload.%s %s"), *Name, Reason), CortexErrorCodes::InvalidValue);
		return false;
	};

	if (Property->IsA<FBoolProperty>())
	{
		if (Json->Type != EJson::Boolean)
		{
			return Mismatch(TEXT("a boolean"));
		}
		OutValue.Value = Json->AsBool() ? TEXT("true") : TEXT("false");
		return true;
	}

	const UEnum* Enum = nullptr;
	if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
	{
		Enum = EnumProperty->GetEnum();
	}
	else if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
	{
		Enum = ByteProperty->Enum;
	}
	if (Enum != nullptr)
	{
		if (Json->Type != EJson::String)
		{
			return Mismatch(TEXT("an enum value name"));
		}
		if (Enum->GetIndexByNameString(Json->AsString()) == INDEX_NONE)
		{
			return Invalid(TEXT("is not a value of the parameter's enum"));
		}
		OutValue.Value = Json->AsString();
		return true;
	}

	if (const FNumericProperty* Numeric = CastField<FNumericProperty>(Property))
	{
		if (Json->Type != EJson::Number || !FMath::IsFinite(Json->AsNumber()))
		{
			return Mismatch(TEXT("a finite number"));
		}
		const double Number = Json->AsNumber();
		if (Numeric->IsFloatingPoint())
		{
			// Round-trip precision; SanitizeFloat keeps only six decimals.
			OutValue.Value = FString::Printf(TEXT("%.17g"), Number);
			return true;
		}
		// Doubles above 2^53 cannot name an integer exactly.
		constexpr double MaxExact = 9007199254740992.0;
		if (FMath::Frac(Number) != 0.0 || FMath::Abs(Number) > MaxExact)
		{
			return Invalid(TEXT("must be an integer"));
		}
		const int64 Integer = static_cast<int64>(Number);
		const bool bUnsigned = Property->IsA<FByteProperty>() || Property->IsA<FUInt16Property>()
			|| Property->IsA<FUInt32Property>() || Property->IsA<FUInt64Property>();
		if (bUnsigned ? (Integer < 0 || !Numeric->CanHoldValue(static_cast<uint64>(Integer))) : !Numeric->CanHoldValue(Integer))
		{
			return Invalid(TEXT("is out of range for the parameter"));
		}
		OutValue.Value = LexToString(Integer);
		return true;
	}

	if (Json->Type != EJson::String)
	{
		return Mismatch(TEXT("a string"));
	}
	const FString Text = Json->AsString();

	if (Property->IsA<FStrProperty>() || Property->IsA<FNameProperty>() || Property->IsA<FTextProperty>())
	{
		OutValue.Value = Text;
		return true;
	}

	if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
	{
		UObject* Object = nullptr;
		if (!FCortexSequencerMutation::LoadAsset(Text, Object, OutError))
		{
			return false;
		}
		UClass* MetaClass = nullptr;
		if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Property))
		{
			MetaClass = ClassProperty->MetaClass;
		}
		else if (const FSoftClassProperty* SoftClassProperty = CastField<FSoftClassProperty>(Property))
		{
			MetaClass = SoftClassProperty->MetaClass;
		}
		const bool bFits = MetaClass != nullptr
			? Object->IsA<UClass>() && CastChecked<UClass>(Object)->IsChildOf(MetaClass)
			: Object->IsA(ObjectProperty->PropertyClass);
		if (!bFits)
		{
			return Mismatch(TEXT("a path to an object of the parameter's class"));
		}
		OutValue.ObjectValue = FSoftObjectPath(Object);
		return true;
	}

	if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
	{
		if (Text.IsEmpty() || !IsValidStructText(StructProperty->Struct, Text))
		{
			return Invalid(TEXT("is not valid export text for the parameter's struct"));
		}
		OutValue.Value = Text;
		return true;
	}

	return Invalid(TEXT("has a parameter type that event payloads cannot carry"));
}
} // namespace

bool FCortexSequencerEventEndpoint::IsCallableTarget(const UFunction* Function)
{
	if (Function == nullptr || Function->GetReturnProperty() != nullptr)
	{
		return false;
	}
	for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
	{
		// A const reference also carries CPF_OutParm but is an input.
		if (It->HasAnyPropertyFlags(CPF_OutParm) && !It->HasAnyPropertyFlags(CPF_ConstParm))
		{
			return false;
		}
		if (It->IsA<FArrayProperty>() || It->IsA<FSetProperty>() || It->IsA<FMapProperty>())
		{
			return false;
		}
	}
	return true;
}

bool FCortexSequencerEventEndpoint::TryReadPayload(
	const TSharedPtr<FJsonObject>& Params,
	const UFunction* Function,
	TArray<FCortexSequencerPayload>& OutPayload,
	FCortexCommandResult& OutError)
{
	TSharedPtr<FJsonObject> Payload;
	if (!FCortexSequencerJson::TryReadObject(Params, TEXT("payload"), false, Payload, OutError))
	{
		return false;
	}

	TSet<FString> Known;
	for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
	{
		const FString Name = It->GetName();
		Known.Add(Name);
		const TSharedPtr<FJsonValue> Json = Payload.IsValid() ? Payload->TryGetField(Name) : nullptr;
		if (!Json.IsValid())
		{
			OutError = EndpointError(
				FString::Printf(TEXT("payload.%s is required; every parameter must be supplied"), *Name),
				CortexErrorCodes::InvalidField);
			return false;
		}
		FCortexSequencerPayload Value;
		Value.Parameter = It->GetFName();
		if (!TryConvertArgument(*It, Json, Value, OutError))
		{
			return false;
		}
		OutPayload.Add(MoveTemp(Value));
	}

	if (Payload.IsValid())
	{
		for (const auto& Field : Payload->Values)
		{
			const FString Name(Field.Key);
			if (!Known.Contains(Name))
			{
				OutError = EndpointError(
					FString::Printf(TEXT("payload.%s is not a parameter of %s"), *Name, *Function->GetName()),
					CortexErrorCodes::InvalidField);
				return false;
			}
		}
	}
	return true;
}

TMap<FString, FString> FCortexSequencerEventEndpoint::ReadPayload(const FMovieSceneEvent& Event)
{
	TMap<FString, FString> Result;
#if WITH_EDITORONLY_DATA
	UK2Node* EndpointNode = Cast<UK2Node>(Event.WeakEndpoint.Get());
	const UK2Node_CallFunction* CallNode = FindCallNodeAfter(EndpointNode);
	TArray<TPair<FString, FString>> Unwired;
	for (const TPair<FName, FMovieSceneEventPayloadVariable>& Entry : Event.PayloadVariables)
	{
		const FString Value =
			Entry.Value.ObjectValue.IsValid() ? Entry.Value.ObjectValue.ToString() : Entry.Value.Value;
		// The pin name differs from the parameter name when it collided with the bound-object pin.
		const UEdGraphPin* Pin = EndpointNode != nullptr ? EndpointNode->FindPin(Entry.Key, EGPD_Output) : nullptr;
		const TArray<FName> Arguments = Pin != nullptr ? FindCallArguments(Pin, CallNode) : TArray<FName>();
		for (const FName& Argument : Arguments)
		{
			Result.Add(Argument.ToString(), Value);
		}
		if (Arguments.Num() == 0)
		{
			Unwired.Emplace(Entry.Key.ToString(), Value);
		}
	}
	// A pin that feeds no call input keeps its own name, without hiding a parameter's value.
	for (const TPair<FString, FString>& Entry : Unwired)
	{
		FString Key = Entry.Key;
		while (Result.Contains(Key))
		{
			Key += TEXT(" (unwired)");
		}
		Result.Add(Key, Entry.Value);
	}
#endif
	return Result;
}

bool FCortexSequencerEventEndpoint::TryResolveTargetFunction(
	UMovieScene* MovieScene,
	const FGuid& BindingId,
	const FString& FunctionName,
	UFunction*& OutFunction,
	FCortexCommandResult& OutError)
{
	OutFunction = nullptr;

	UClass* BoundClass = FCortexSequencerBinding::ResolveClass(MovieScene, BindingId);
	if (BoundClass == nullptr)
	{
		OutError = EndpointError(
			TEXT("The binding has no resolvable class; cannot resolve an event function"),
			CortexErrorCodes::InvalidOperation);
		return false;
	}

	UFunction* Function = BoundClass->FindFunctionByName(FName(*FunctionName));
	if (Function == nullptr)
	{
		OutError = EndpointError(
			FString::Printf(TEXT("Function '%s' was not found on binding class %s"), *FunctionName, *BoundClass->GetPathName()),
			CortexSequencerErrorCodes::EventFunctionNotFound);
		return false;
	}

	if (!IsCallableTarget(Function))
	{
		OutError = EndpointError(
			FString::Printf(
				TEXT("Function '%s' must have no return value, out parameters or container parameters"), *FunctionName),
			CortexErrorCodes::InvalidValue);
		return false;
	}

	if (IsEditorOnlyObject(Function) || Function->HasAnyFunctionFlags(FUNC_EditorOnly))
	{
		OutError = EndpointError(
			FString::Printf(
				TEXT("Function '%s' is editor-only and cannot be called from a runtime level-sequence director Blueprint"),
				*FunctionName),
			CortexErrorCodes::InvalidValue);
		return false;
	}

	OutFunction = Function;
	return true;
}

void FCortexSequencerEventEndpoint::ReadEvent(
	const FMovieSceneEvent& Event,
	FString& OutFunction,
	FString& OutDirectorFunction,
	bool& bOutValid)
{
	OutFunction.Empty();
	OutDirectorFunction.Empty();
	bOutValid = Event.Ptrs.Function != nullptr;

	if (Event.Ptrs.Function != nullptr)
	{
		OutDirectorFunction = Event.Ptrs.Function->GetPathName();
	}

	UK2Node* EndpointNode = Cast<UK2Node>(Event.WeakEndpoint.Get());
	if (EndpointNode == nullptr)
	{
		return;
	}

	if (UK2Node_CallFunction* CallNode = FindCallNodeAfter(EndpointNode))
	{
		if (UFunction* Target = CallNode->GetTargetFunction())
		{
			OutFunction = Target->GetName();
		}
		else
		{
			OutFunction = CallNode->FunctionReference.GetMemberName().ToString();
		}
	}
}

bool FCortexSequencerEventEndpoint::EnsureEndpoint(
	UMovieSceneSequence* Sequence,
	UMovieSceneEventTrack* Track,
	UMovieSceneEventTriggerSection* Section,
	FMovieSceneEvent* Event,
	UFunction* TargetFunction,
	const TArray<FCortexSequencerPayload>& Payload,
	FString& OutDirectorFunction,
	FCortexCommandResult& OutError)
{
	OutDirectorFunction.Empty();

	if (Sequence == nullptr || Track == nullptr || Section == nullptr || Event == nullptr || TargetFunction == nullptr)
	{
		OutError = EndpointError(TEXT("Cannot create an event endpoint from null inputs"), CortexErrorCodes::InvalidOperation);
		return false;
	}

	FMovieSceneSequenceEditor* SequenceEditor = FMovieSceneSequenceEditor::Find(Sequence);
	if (SequenceEditor == nullptr || !SequenceEditor->SupportsEvents(Sequence) || !SequenceEditor->SupportsDirectorBlueprint(Sequence))
	{
		OutError = EndpointError(
			TEXT("This sequence type has no director Blueprint editor; the LevelSequenceEditor plugin must be enabled"),
			CortexSequencerErrorCodes::EventEndpointCompileFailed);
		return false;
	}

	UBlueprint* ExistingDirectorBlueprint = SequenceEditor->FindDirectorBlueprint(Sequence);
	const bool bCreatedDirectorBlueprint = ExistingDirectorBlueprint == nullptr;
	UBlueprint* DirectorBlueprint = SequenceEditor->GetOrCreateDirectorBlueprint(Sequence);
	if (DirectorBlueprint == nullptr)
	{
		OutError = EndpointError(
			TEXT("Failed to create the sequence director Blueprint"),
			CortexSequencerErrorCodes::EventEndpointCompileFailed);
		return false;
	}

	FMovieSceneDirectorBlueprintEndpointDefinition Definition = FMovieSceneEventUtils::GenerateEventDefinition(Track);
	if (Definition.PossibleCallTargetClass == nullptr)
	{
		OutError = EndpointError(
			TEXT("The event track's binding has no call-target class; cannot generate an event endpoint"),
			CortexSequencerErrorCodes::EventEndpointCompileFailed);
		return false;
	}

	UK2Node_CustomEvent* EndpointNode = FMovieSceneDirectorBlueprintUtils::CreateEventEndpoint(DirectorBlueprint, Definition);
	if (EndpointNode == nullptr)
	{
		OutError = EndpointError(
			TEXT("Failed to create the director Blueprint event endpoint"),
			CortexSequencerErrorCodes::EventEndpointCompileFailed);
		return false;
	}

	UEdGraph* Graph = EndpointNode->GetGraph();
	UK2Node_CallFunction* CallNode = nullptr;
	auto FailAndCleanUp = [&](const FString& Message) -> bool
	{
		RemoveEndpointArtifacts(
			Sequence,
			Section,
			Event,
			EndpointNode,
			CallNode,
			DirectorBlueprint,
			bCreatedDirectorBlueprint);
		OutError = EndpointError(Message, CortexSequencerErrorCodes::EventEndpointCompileFailed);
		return false;
	};

	CallNode = NewObject<UK2Node_CallFunction>(Graph);
	CallNode->SetFromFunction(TargetFunction);
	CallNode->CreateNewGuid();
	CallNode->PostPlacedNewNode();
	CallNode->AllocateDefaultPins();
	Graph->AddNode(CallNode, false, false);

	UEdGraphPin* EndpointThenPin = EndpointNode->FindPin(UEdGraphSchema_K2::PN_Then, EGPD_Output);
	UEdGraphPin* CallExecutePin = CallNode->FindPin(UEdGraphSchema_K2::PN_Execute, EGPD_Input);
	if (EndpointThenPin == nullptr || CallExecutePin == nullptr)
	{
		return FailAndCleanUp(TEXT("Failed to create the event endpoint exec link"));
	}

	const UEdGraphSchema_K2* Schema = Cast<UEdGraphSchema_K2>(Graph->GetSchema());
	if (Schema == nullptr
		|| !Schema->TryCreateConnection(EndpointThenPin, CallExecutePin))
	{
		return FailAndCleanUp(TEXT("Failed to connect the event endpoint to the target function call"));
	}

	UEdGraphPin* CallTargetPin = FMovieSceneDirectorBlueprintUtils::FindCallTargetPin(EndpointNode, Definition.PossibleCallTargetClass);
	UEdGraphPin* SelfPin = CallNode->FindPin(UEdGraphSchema_K2::PN_Self, EGPD_Input);
	if (CallTargetPin == nullptr || SelfPin == nullptr
		|| !Schema->TryCreateConnection(CallTargetPin, SelfPin))
	{
		return FailAndCleanUp(TEXT("Failed to bind the event endpoint's object to the target function call"));
	}

	// Payload values are baked by the compiler into the call of this custom event, matched by pin name.
	TMap<FName, FMovieSceneEventPayloadVariable> PayloadVariables;
	for (const FCortexSequencerPayload& Argument : Payload)
	{
		UEdGraphPin* CallPin = CallNode->FindPin(Argument.Parameter, EGPD_Input);
		if (CallPin == nullptr)
		{
			return FailAndCleanUp(TEXT("The target function call has no pin for a payload parameter"));
		}
		FEdGraphPinType PinType = CallPin->PinType;
		PinType.bIsReference = false;
		PinType.bIsConst = false;
		UEdGraphPin* EndpointPin = EndpointNode->CreateUserDefinedPin(Argument.Parameter, PinType, EGPD_Output);
		if (EndpointPin == nullptr || !Schema->TryCreateConnection(EndpointPin, CallPin))
		{
			return FailAndCleanUp(TEXT("Failed to wire a payload parameter into the target function call"));
		}
		FMovieSceneEventPayloadVariable& Variable = PayloadVariables.Add(EndpointPin->PinName);
		Variable.Value = Argument.Value;
		Variable.ObjectValue = Argument.ObjectValue;
	}

	FMovieSceneEventUtils::BindEventSectionToBlueprint(Section, DirectorBlueprint);
	FMovieSceneEventUtils::SetEndpoint(Event, Section, EndpointNode, CallTargetPin);
	Event->PayloadVariables = PayloadVariables;
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(DirectorBlueprint);

	FKismetEditorUtilities::CompileBlueprint(DirectorBlueprint);

	if (Event->Ptrs.Function == nullptr || DirectorBlueprint->Status == BS_Error)
	{
		return FailAndCleanUp(TEXT("The director Blueprint did not compile the event entry point"));
	}
	if (Event->PayloadVariables.Num() != PayloadVariables.Num())
	{
		return FailAndCleanUp(TEXT("The compiler dropped a payload value"));
	}

	OutDirectorFunction = Event->Ptrs.Function->GetPathName();
	return true;
}

void FCortexSequencerEventEndpoint::RemoveEndpointArtifacts(
	UMovieSceneSequence* Sequence,
	UMovieSceneEventTriggerSection* Section,
	FMovieSceneEvent* Event,
	UK2Node* EndpointNode,
	UK2Node* CallNode,
	UBlueprint* DirectorBlueprint,
	bool bCreatedDirectorBlueprint)
{
	if (Event != nullptr && Section != nullptr)
	{
		FMovieSceneEventUtils::SetEndpoint(Event, Section, nullptr, nullptr);
	}

	RemoveNode(CallNode);
	RemoveNode(EndpointNode);
	if (Event != nullptr)
	{
		Event->PayloadVariables.Reset();
	}
	// Leave a director shared with other events compiled without the removed nodes.
	if (!bCreatedDirectorBlueprint && DirectorBlueprint != nullptr)
	{
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(DirectorBlueprint);
		FKismetEditorUtilities::CompileBlueprint(DirectorBlueprint);
	}

	if (bCreatedDirectorBlueprint && DirectorBlueprint != nullptr)
	{
		if (ULevelSequence* LevelSequence = Cast<ULevelSequence>(Sequence))
		{
			LevelSequence->SetDirectorBlueprint(nullptr);
		}
		TArray<UObject*> ObjectsToDelete;
		ObjectsToDelete.Add(DirectorBlueprint);
		ObjectTools::ForceDeleteObjects(ObjectsToDelete, false);
	}
}
