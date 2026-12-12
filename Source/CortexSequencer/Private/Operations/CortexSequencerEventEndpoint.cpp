#include "Operations/CortexSequencerEventEndpoint.h"

#include "Channels/MovieSceneEvent.h"
#include "CortexCommandRouter.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "LevelSequence.h"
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
} // namespace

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

	if (Function->NumParms != 0 || Function->GetReturnProperty() != nullptr)
	{
		OutError = EndpointError(
			FString::Printf(TEXT("Function '%s' must take no parameters and return no value"), *FunctionName),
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

	FMovieSceneEventUtils::BindEventSectionToBlueprint(Section, DirectorBlueprint);
	FMovieSceneEventUtils::SetEndpoint(Event, Section, EndpointNode, CallTargetPin);
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(DirectorBlueprint);

	FKismetEditorUtilities::CompileBlueprint(DirectorBlueprint);

	if (Event->Ptrs.Function == nullptr)
	{
		return FailAndCleanUp(TEXT("The director Blueprint compiled without generating the event entry point"));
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
