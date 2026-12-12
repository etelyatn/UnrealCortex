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

struct FCortexSequencerEventEndpoint
{
	/** Resolve an existing zero-parameter, zero-return, non-editor-only UFUNCTION on the bound class. */
	static bool TryResolveTargetFunction(
		UMovieScene* MovieScene,
		const FGuid& BindingId,
		const FString& FunctionName,
		UFunction*& OutFunction,
		FCortexCommandResult& OutError);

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
