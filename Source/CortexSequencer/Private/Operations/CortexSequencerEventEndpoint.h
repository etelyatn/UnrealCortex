#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "CortexTypes.h"

class UBlueprint;
class UFunction;
class UMovieScene;
class UMovieSceneEventTrack;
class UMovieSceneEventTriggerSection;
class UMovieSceneSequence;
class UK2Node;
struct FMovieSceneEvent;

/** One authored argument of an event key, in the text form a K2 pin default takes. */
struct FCortexSequencerPayload
{
	FName Parameter;
	FString Value;
	FSoftObjectPath ObjectValue;
};

struct FCortexSequencerEventEndpoint
{
	/** No return value and no out parameter, so an event key can call it. */
	static bool IsCallableTarget(const UFunction* Function);

	/** Resolve an existing callable, non-editor-only UFUNCTION on the bound class. */
	static bool TryResolveTargetFunction(
		UMovieScene* MovieScene,
		const FGuid& BindingId,
		const FString& FunctionName,
		UFunction*& OutFunction,
		FCortexCommandResult& OutError);

	/**
	 * Read `payload` for every parameter of the function. The engine silently drops values a pin
	 * cannot hold, so each one is validated here, before any write.
	 */
	static bool TryReadPayload(
		const TSharedPtr<FJsonObject>& Params,
		const UFunction* Function,
		TArray<FCortexSequencerPayload>& OutPayload,
		FCortexCommandResult& OutError);

	/** Authored payload keyed by target parameter name. */
	static TMap<FString, FString> ReadPayload(const FMovieSceneEvent& Event);

	/** Read the target and generated director function names for one event key. */
	static void ReadEvent(
		const FMovieSceneEvent& Event,
		FString& OutFunction,
		FString& OutDirectorFunction,
		bool& bOutValid);

	/**
	 * Generate the director Blueprint call endpoint for an event key that is already present in
	 * the trigger section's channel, then compile the director Blueprint so OnPostCompile fills
	 * the key's Ptrs.
	 */
	static bool EnsureEndpoint(
		UMovieSceneSequence* Sequence,
		UMovieSceneEventTrack* Track,
		UMovieSceneEventTriggerSection* Section,
		FMovieSceneEvent* Event,
		UFunction* TargetFunction,
		const TArray<FCortexSequencerPayload>& Payload,
		FString& OutDirectorFunction,
		FCortexCommandResult& OutError);

	/** Remove the nodes this call created; used when endpoint creation or compilation fails. */
	static void RemoveEndpointArtifacts(
		UMovieSceneSequence* Sequence,
		UMovieSceneEventTriggerSection* Section,
		FMovieSceneEvent* Event,
		UK2Node* EndpointNode,
		UK2Node* CallNode,
		UBlueprint* DirectorBlueprint,
		bool bCreatedDirectorBlueprint);
};
